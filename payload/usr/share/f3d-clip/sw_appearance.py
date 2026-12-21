"""Read source SolidWorks appearances through the embedded OpenSW modules.

Raw source values and display approximations are kept separately. No palette is
invented for missing source colors. This module never changes document geometry.
"""

from collections import Counter, defaultdict
from concurrent.futures import ProcessPoolExecutor
import json
import math
import os
from pathlib import Path
import re
from xml.etree import ElementTree as ET

def tag(element):
    return element.tag.rsplit("}", 1)[-1]


def finite(value):
    number = float(value)
    if not math.isfinite(number):
        raise ValueError("Non-finite source appearance value")
    return number


def srgb_to_linear(value):
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def visual_state_references(data):
    """Read literal shader/image references; their object bindings stay unknown."""
    from sw_convert import read_string

    strings = []
    for match in re.finditer(b"\xff\xfe\xff", data):
        record = read_string(data, match.start())
        if record is not None:
            strings.append(record[0])
    extensions = (".p2m", ".jpg", ".jpeg", ".png", ".bmp", ".tif", ".tiff", ".dds", ".hdr", ".exr")
    return {"asset_references": sorted({s for s in strings if s.casefold().endswith(extensions)}),
            "binding": "unresolved: file-level references, not assigned to objects"}


def material_tree(data, configuration):
    """Keep physical, optical and shader metadata from MATERIALTREE verbatim."""
    text = data.decode("utf-16") if data[:2] in (b"\xff\xfe", b"\xfe\xff") else data.decode("utf-8-sig")
    root = ET.fromstring(re.sub(r"^\s*<\?xml[^>]*\?>", "", text))
    configurations = [e for e in root.iter() if tag(e) == "configuration"]
    selected = [e for e in configurations if e.get("name", "").casefold() == configuration.casefold()]
    if not selected and not configuration and len(configurations) == 1:
        selected = configurations
    if len(selected) != 1:
        return None
    reference = selected[0].get("material", "")
    materials = [e for e in root.iter() if tag(e) == "material"
                 and (e.get("name", "") + "|" + e.get("matid", "")) == reference]
    if len(materials) != 1:
        return None
    material = materials[0]
    swatch = next((e for e in material if tag(e) == "swatchcolor"), None)
    optical = next((e for e in material.iter() if tag(e) == "Optical"), None)
    shaders = next((e for e in material if tag(e) == "shaders"), None)
    physical = next((e for e in material if tag(e) == "physicalproperties"), None)
    return {
        "configuration": selected[0].get("name"),
        "name": material.get("name"), "id": material.get("matid"),
        "swatch_srgb_hex": swatch.get("RGB") if swatch is not None else None,
        "optical": dict(optical.attrib) if optical is not None else {},
        "shaders": [{"type": tag(e), **e.attrib} for e in shaders] if shaders is not None else [],
        "physical": {tag(e): dict(e.attrib) for e in physical} if physical is not None else {},
        "source_xml": ET.tostring(material, encoding="unicode"),
    }


def extract_part(path, configuration=""):
    from opensw_vendor.sldprt.container import open_container
    from opensw_vendor.sldprt.load import load_model
    from sw_convert import FEATURES, saved_configuration

    path = Path(path)
    result = {"source": str(path), "configuration": configuration, "bodies": [],
              "material": None, "errors": []}
    try:
        container = open_container(path, lambda n: n in (
            FEATURES, "swXmlContents/MATERIALTREE", "ThirdPtyStore/VisualStates"))
        configuration = configuration or saved_configuration(container.get(FEATURES))
        result["configuration"] = configuration
        blob = container.get("swXmlContents/MATERIALTREE")
        if blob is not None:
            result["material"] = material_tree(bytes(blob.data), configuration)
        visual = container.get("ThirdPtyStore/VisualStates")
        if visual is not None:
            result["visual_state_references"] = visual_state_references(bytes(visual.data))
    except Exception as error:
        result["errors"].append("Material metadata: " + str(error))
    try:
        model = load_model(path, configuration=configuration)
        colors = model.colours()
        transparency = {}
        for attribute in model.attributes_named("SDL/TYSA_TRANSLUCENCY"):
            values = model.attribute_reals(attribute)
            if values:
                value = finite(values[0])
                if 0 <= value <= 1:
                    transparency[attribute.values.get("owner")] = value
        for body in model.bodies:
            faces = [f for shell in model.shells_of(body) for f in model.faces_of(shell)]
            color = colors.get(body.index)
            result["bodies"].append({
                "node": body.index, "rgb_srgb": list(color) if color is not None else None,
                "transparency": transparency.get(body.index),
                "face_overrides": [{"node": face.index, "rgb_srgb": list(colors[face.index])
                                    if face.index in colors else None,
                                    "transparency": transparency.get(face.index)}
                                   for face in faces if face.index in colors or face.index in transparency],
            })
    except Exception as error:
        result["errors"].append("Parasolid appearance: " + str(error))
    return result


def pbr_material(record, body):
    """Map supported legacy values to a display material, retaining provenance."""
    rgb = body["rgb_srgb"]
    if len(rgb) != 3 or any(not math.isfinite(x) or not 0 <= x <= 1 for x in rgb):
        return None
    source_material = record.get("material") or {}
    optical = source_material.get("optical", {})
    transparency = body.get("transparency")
    alpha_origin = "Parasolid SDL/TYSA_TRANSLUCENCY"
    if transparency is None:
        transparency = finite(optical.get("Transparency", "0"))
        alpha_origin = "MATERIALTREE optical" if "Transparency" in optical else "viewer default opaque"
    transparency = min(1.0, max(0.0, transparency))
    shaders = source_material.get("shaders", [])
    metal_shader = any("/metal/" in s.get("path", "").replace("\\", "/").casefold() for s in shaders)
    # Legacy shininess and a shader classification are not native PBR values.
    # Keep the mapping explicit instead of presenting them as original PBR data.
    roughness = min(1.0, max(0.04, 1.0 - finite(optical["Shininess"]))) if "Shininess" in optical else 0.45
    pbr = {"baseColorFactor": [*(srgb_to_linear(x) for x in rgb), 1.0 - transparency],
           "metallicFactor": 1.0 if metal_shader else 0.0, "roughnessFactor": roughness}
    result = {
        "name": source_material.get("name") or Path(record["source"]).stem,
        "pbrMetallicRoughness": pbr,
        "extras": {"solidworks": {
            "source": record["source"], "configuration": record["configuration"],
            "body_node": body.get("node"), "rgb_srgb": rgb,
            "transparency": transparency, "transparency_origin": alpha_origin,
            "material": record.get("material"),
            "unbound_visual_state_references": record.get("visual_state_references"),
            "display_mapping": {
                "base_color": "source Parasolid RGB, sRGB decoded to glTF linear",
                "metallic": "approximation from MATERIALTREE shader path /metal/; otherwise dielectric fallback",
                "roughness": "approximation 1 - source optical Shininess" if "Shininess" in optical else "viewer fallback 0.45",
                "textures": "not bound: source references retained; UV mapping not recovered",
            },
        }},
    }
    if transparency > 0:
        result["alphaMode"] = "BLEND"
    return result


class AppearanceCatalog:
    def __init__(self, source, occurrences=None):
        self.source = Path(source).resolve()
        self.records = {}
        self.by_occurrence = {}
        self.files = defaultdict(list)
        self.stats = Counter()
        self.issues = []
        self.main = None
        self.assets = defaultdict(list)
        self.root_visual_state = None
        assembly = self.source.suffix.casefold() == ".sldasm"
        for path in self.source.parent.rglob("*"):
            suffix = path.suffix.casefold()
            if assembly and suffix == ".sldprt" and path.is_file():
                self.files[path.name.casefold()].append(path)
            elif suffix in (
                ".jpg", ".jpeg", ".png", ".bmp", ".tif", ".tiff", ".dds", ".hdr", ".exr", ".p2m") and path.is_file():
                self.assets[path.name.casefold()].append(str(path))
        if self.source.suffix.casefold() == ".sldprt":
            self.main = self.record(self.source, "")
        else:
            from opensw_vendor.sldprt.container import open_container
            from sw_convert import named_leaves, read_occurrences

            blob = open_container(self.source, lambda n: n == "ThirdPtyStore/VisualStates").get("ThirdPtyStore/VisualStates")
            if blob is not None:
                self.root_visual_state = visual_state_references(bytes(blob.data))
            occ = occurrences if occurrences is not None else read_occurrences(self.source)
            for name, (node, _) in named_leaves(occ):
                self.by_occurrence[name] = node

    def for_occurrence(self, name, node=None):
        node = node if node is not None else self.by_occurrence.get(name)
        if node is None:
            return None
        candidates = self.files[node.filename.casefold()]
        if len(candidates) != 1:
            self.issues.append({"occurrence": name, "reason": "missing or ambiguous source part", "filename": node.filename})
            return None
        if node.cache_source is not None:
            return None
        return self.record(candidates[0], node.configuration)

    def record(self, path, configuration):
        key = str(path), configuration.casefold()
        if key not in self.records:
            if not self.records or len(self.records) % 10 == 0:
                print(f"sw_appearance：读取原始外观 {len(self.records) + 1}： {Path(path).name}", flush=True)
            self.records[key] = extract_part(path, configuration)
        return self.records[key]

    def prefetch(self, progress=None, overlap=None):
        """Extract referenced appearances as a context manager.

        With overlap enabled (the default unless SWVIEW_OVERLAP=0), workers start
        on the calling thread before the body and results are collected in task
        order when the body exits normally. Errors from the body close the pool
        and propagate without running the serial appearance fallback.
        """
        if overlap is None:
            overlap = os.environ.get("SWVIEW_OVERLAP", "1") != "0"
        return _Prefetch(self, progress, overlap)

    def prefetch_all(self, progress=None):
        """Extract all unique referenced part appearances in parallel across CPU cores."""
        with self.prefetch(progress, overlap=False):
            pass

    def for_object(self, obj, inherited):
        name = getattr(obj, "SolidWorksOccurrence", "")
        if not name:
            return inherited
        node = self.by_occurrence.get(name)
        if node is None:
            # A group can carry occurrence provenance without naming a leaf.
            return inherited if obj.TypeId != "App::Link" else None
        candidates = self.files[node.filename.casefold()]
        if len(candidates) != 1:
            self.issues.append({"occurrence": name, "reason": "missing or ambiguous source part", "filename": node.filename})
            return None
        if node.cache_source is not None:
            self.issues.append({"occurrence": name, "reason": "cached assembly mesh has no verified source-part binding"})
            return None
        return self.record(candidates[0], node.configuration)

    def for_piece(self, record, ordinal=None, body_count=None):
        self.stats["pieces"] += 1
        if record is None:
            self.stats["missing_source_binding"] += 1
            return None
        bodies = record["bodies"]
        body = None
        if ordinal is not None and len(bodies) == body_count:
            body = bodies[ordinal]
        elif bodies and all(b.get("rgb_srgb") is not None for b in bodies):
            styles = {(tuple(b["rgb_srgb"]), b["transparency"]) for b in bodies}
            if len(styles) == 1:
                body = dict(bodies[0], node=None)
        if body is None or body.get("rgb_srgb") is None:
            self.stats["missing_or_nonuniform_body_color"] += 1
            return None
        if any(b["face_overrides"] for b in bodies):
            self.stats["pieces_with_unmapped_face_overrides"] += 1
        material = pbr_material(record, body)
        self.stats["colored_pieces" if material else "invalid_source_color"] += 1
        return material

    def report(self):
        references = set((self.root_visual_state or {}).get("asset_references", []))
        for record in self.records.values():
            references.update(record.get("visual_state_references", {}).get("asset_references", []))
            references.update(s["path"] for s in (record.get("material") or {}).get("shaders", []) if "path" in s)
        assets = [{"reference": reference,
                   "local_candidates": self.assets[reference.replace("\\", "/").rsplit("/", 1)[-1].casefold()],
                   "applied": False, "binding": "UV and object binding not recovered"}
                  for reference in sorted(references)]
        return {"source": str(self.source), "statistics": dict(self.stats),
                "parts": list(self.records.values()), "issues": self.issues,
                "root_visual_state_references": self.root_visual_state,
                "asset_references": assets,
                "limits": ["Assembly occurrence appearance overrides are not decoded.",
                           "Face overrides are extracted into this report, but not assigned to display triangles.",
                           "PBR metallic and roughness are display approximations; original optical values are retained.",
                           "Texture references are retained; texture images and UV bindings are not recovered."]}


def _extract_part_worker(args):
    path_str, configuration = args
    return (path_str, configuration.casefold()), extract_part(path_str, configuration)


class _Prefetch:
    def __init__(self, catalog, progress, overlap):
        self.catalog = catalog
        self.progress = progress
        self.overlap = overlap
        self.tasks = {}
        self.start_count = len(catalog.records)
        self.pool = None
        self.results = None
        self.done = False

    def notify(self):
        if self.progress:
            self.progress("读取零件外观", len(self.catalog.records) - self.start_count,
                          len(self.tasks))

    def _serial(self):
        self.done = True
        for path_str, cfg in self.tasks.values():
            self.catalog.record(path_str, cfg)
            self.notify()

    def _close_pool(self):
        pool, self.pool = self.pool, None
        self.results = None
        if pool is not None:
            pool.shutdown(wait=True, cancel_futures=True)

    def _collect(self):
        if self.done:
            return
        if self.pool is None:
            self.done = True
            return
        try:
            results = iter(self.results)
            while True:
                try:
                    key, record = next(results)
                except StopIteration:
                    break
                except Exception:
                    self._close_pool()
                    self._serial()
                    return
                self.catalog.records[key] = record
                self.notify()
        except BaseException:
            self._close_pool()
            self.done = True
            raise
        self.done = True
        self._close_pool()

    def __enter__(self):
        tasks = {}
        for node in self.catalog.by_occurrence.values():
            if node.cache_source is not None:
                continue
            candidates = self.catalog.files[node.filename.casefold()]
            if len(candidates) != 1:
                continue
            key = (str(candidates[0]), node.configuration.casefold())
            if key not in self.catalog.records and key not in tasks:
                tasks[key] = (str(candidates[0]), node.configuration)
        self.tasks = tasks
        if not tasks:
            self.done = True
            return self
        self.notify()
        workers = max(1, min(8, os.cpu_count() or 4, len(tasks)))
        if workers <= 1 or len(tasks) < 8:
            self._serial()
            return self
        print(f"sw_appearance：正在并行读取 {len(tasks)} 个零件的原始外观（{workers} 进程）…", flush=True)
        try:
            self.pool = ProcessPoolExecutor(max_workers=workers)
            self.results = self.pool.map(_extract_part_worker, tasks.values(), chunksize=4)
        except Exception:
            self._close_pool()
            self._serial()
            return self
        except BaseException:
            self._close_pool()
            self.done = True
            raise
        if not self.overlap:
            self._collect()
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        try:
            if exc_type is None:
                self._collect()
        finally:
            self._close_pool()
            self.done = True
        return False


def write_materials_tsv(catalog, destination):
    """Write a compact part_stem -> material_name, density sidecar for viewer property cards."""
    rows = {}
    for record in catalog.records.values():
        mat = record.get("material") or {}
        mat_name = (mat.get("name") or "").strip().replace("\t", " ").replace("\n", " ")
        density = ""
        physical = mat.get("physical") or {}
        for k, v in physical.items():
            if k.upper() == "DENS" or k.casefold() == "density":
                val = v.get("value") if isinstance(v, dict) else str(v)
                if val:
                    density = f"{val} kg/m³"
                    break
        if mat_name or density:
            stem = Path(record["source"]).stem.replace("\t", " ")
            rows[stem] = (mat_name, density)
    target = Path(destination)
    lines = [f"{stem}\t{name}\t{dens}\n" for stem, (name, dens) in sorted(rows.items())]
    target.write_text("".join(lines), encoding="utf-8")


def write_report(catalog, destination):
    target = Path(destination)
    pending = target.with_suffix(target.suffix + ".pending")
    pending.write_text(json.dumps(catalog.report(), ensure_ascii=False, indent=2), encoding="utf-8")
    pending.replace(target)
