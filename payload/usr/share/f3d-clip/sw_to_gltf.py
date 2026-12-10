#!/usr/bin/env python3
"""Export a FreeCAD document produced by FreeCADOpenSW to glTF 2.0.

f3d's FCStd reader only understands a flat list of shapes, so assemblies built
out of App::Part / App::Link trees (what FreeCADOpenSW creates) come out empty.
This helper walks the same tree FreeCAD displays, tessellates solids, keeps
display meshes, bakes every global placement into the vertices and writes one
glTF node per part so f3d still shows a per-part scene hierarchy.

Run inside FreeCAD:  freecadcmd -c "exec(open('sw_to_gltf.py').read())"
Paths come from SWVIEW_GLTF_SRC / SWVIEW_GLTF_DST (argv[1], argv[2] work as
well when the file is executed by a Python interpreter that has FreeCAD).
"""
import json
import os
from pathlib import Path
import struct
import sys

import FreeCAD as App


def paths():
    src = os.environ.get("SWVIEW_GLTF_SRC")
    dst = os.environ.get("SWVIEW_GLTF_DST")
    if src and dst:
        return src, dst
    return sys.argv[1], sys.argv[2]


def swizzle(x, y, z):
    """FreeCAD is Z-up, glTF is Y-up; f3d converts glTF back to Z-up."""
    return x, z, -y


def transform_points(placement, points):
    m = placement.toMatrix()
    out = []
    for p in points:
        out.append(swizzle(
            m.A11 * p.x + m.A12 * p.y + m.A13 * p.z + m.A14,
            m.A21 * p.x + m.A22 * p.y + m.A23 * p.z + m.A24,
            m.A31 * p.x + m.A32 * p.y + m.A33 * p.z + m.A34,
        ))
    return out


def triangulate(facets, index_fn):
    idx = []
    for f in facets:
        pi = index_fn(f)
        if len(pi) == 3:
            idx.extend(pi)
        elif len(pi) > 3:  # fan-triangulate polygons
            for k in range(1, len(pi) - 1):
                idx.extend((pi[0], pi[k], pi[k + 1]))
    return idx


class Piece:
    def __init__(self, name, points, idx, material=None):
        self.name = name
        self.points = points  # FreeCAD Vectors in world coordinates
        self.idx = idx
        self.material = material


def collect(obj, placement, stack, out, catalog=None, record=None, ordinal=None, body_count=None):
    """Append Part objects for everything visible below obj."""
    if obj is None or obj.Name in stack:
        return
    stack = stack | {obj.Name}
    if catalog is not None:
        record = catalog.for_object(obj, record)

    type_id = obj.TypeId
    if type_id == "App::Link":
        linked = obj.getLinkedObject()
        if linked is not None:
            before = len(out)
            collect(linked, placement.multiply(obj.Placement), stack, out,
                    catalog, record, ordinal, body_count)
            added = out[before:]
            label = obj.Label or obj.Name
            if added and label:
                if len(added) == 1:
                    added[0].name = label
                else:
                    for piece in added:
                        piece.name = label + " / " + piece.name
        return

    if type_id in ("App::Part", "App::DocumentObjectGroup", "App::LinkGroup"):
        child_placement = placement.multiply(obj.Placement)
        children = getattr(obj, "Group", []) or []
        bodies = [child for child in children if child.TypeId == "PartDesign::Body"]
        for child in children:
            if getattr(child, "Visibility", True):
                # Direct conversion preserves source body order. A STEP import
                # may reorder bodies, so only a uniform style is safe there.
                ordered = getattr(obj, "GeometrySource", "") == "Direct Parasolid to OCCT"
                index = bodies.index(child) if child in bodies and ordered else None
                collect(child, child_placement, stack, out, catalog, record, index, len(bodies))
        return

    if type_id == "PartDesign::Body":
        shape = getattr(obj, "Shape", None)
        if shape is not None and not shape.isNull():
            material = catalog.for_piece(record, ordinal, body_count) if catalog else None
            add_shape(obj.Label or obj.Name, shape, placement.multiply(obj.Placement), out, material)
        return

    if type_id in ("Part::Feature", "Part::FeaturePython", "Part::Compound"):
        shape = getattr(obj, "Shape", None)
        if shape is not None and not shape.isNull():
            material = catalog.for_piece(record, ordinal, body_count) if catalog else None
            add_shape(obj.Label or obj.Name, shape, placement.multiply(obj.Placement), out, material)
        return

    if hasattr(obj, "Mesh"):
        mesh = obj.Mesh
        if mesh and mesh.CountFacets > 0:
            material = catalog.for_piece(record) if catalog else None
            out.append(Piece(obj.Label or obj.Name, transform_points(
                placement.multiply(obj.Placement), mesh.Points),
                triangulate(mesh.Facets, lambda f: f.PointIndices), material))


def add_shape(name, shape, placement, out, material=None):
    bb = shape.BoundBox
    diag = (bb.XLength ** 2 + bb.YLength ** 2 + bb.ZLength ** 2) ** 0.5
    deflection = min(1.0, max(0.05, diag * 0.008))
    try:
        verts, facets = shape.tessellate(deflection)
    except Exception as error:
        raise RuntimeError("Could not tessellate " + name) from error
    idx = triangulate(facets, lambda f: f)
    if not idx:
        return
    out.append(Piece(name, transform_points(placement, verts), idx, material))


def main():
    src, dst = paths()
    doc = App.openDocument(src)
    catalog = None
    source = os.environ.get("SWVIEW_SW_SOURCE")
    if source:
        sys.path.insert(0, os.environ["FREECAD_OPENSW_ADDON"])
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from sw_appearance import AppearanceCatalog, write_report
        catalog = AppearanceCatalog(source)

    parts = []
    origin = App.Placement()  # identity
    bodies = [obj for obj in doc.RootObjects if obj.TypeId == "PartDesign::Body"]
    for obj in doc.RootObjects:
        if getattr(obj, "Visibility", True):
            collect(obj, origin, set(), parts, catalog, catalog.main if catalog else None,
                    bodies.index(obj) if obj in bodies and getattr(obj, "GeometrySource", "")
                    == "Direct Parasolid to OCCT" else None, len(bodies))

    parts = [p for p in parts if p.points and p.idx]
    if not parts:
        sys.stderr.write("sw_to_gltf: no geometry in %s\n" % src)
        return 1

    bin_parts, views, accessors, meshes, nodes = [], [], [], [], []
    materials, material_ids = [], {}
    offset = 0
    total = 0

    def add_view(data):
        nonlocal offset
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data)})
        bin_parts.append(data)
        offset += len(data)
        return len(views) - 1

    for part in parts:
        pts = part.points
        idx = part.idx
        pos = b"".join(struct.pack("<3f", p[0], p[1], p[2]) for p in pts)
        ib = struct.pack("<%dI" % len(idx), *idx)
        pv = add_view(pos)
        iv = add_view(ib)
        accessors.append({
            "bufferView": pv, "componentType": 5126, "count": len(pts), "type": "VEC3",
            "min": [min(p[0] for p in pts), min(p[1] for p in pts), min(p[2] for p in pts)],
            "max": [max(p[0] for p in pts), max(p[1] for p in pts), max(p[2] for p in pts)],
        })
        pa = len(accessors) - 1
        accessors.append({"bufferView": iv, "componentType": 5125, "count": len(idx), "type": "SCALAR"})
        ia = len(accessors) - 1
        primitive = {"attributes": {"POSITION": pa}, "indices": ia}
        if part.material is not None:
            key = json.dumps(part.material, sort_keys=True)
            if key not in material_ids:
                material_ids[key] = len(materials)
                materials.append(part.material)
            primitive["material"] = material_ids[key]
        meshes.append({"name": part.name, "primitives": [primitive]})
        nodes.append({"name": part.name, "mesh": len(meshes) - 1})
        total += len(idx)

    blob = b"".join(bin_parts)
    root = os.path.splitext(os.path.basename(dst))[0] + ".bin"
    gltf = {
        "asset": {"version": "2.0", "generator": "sw_to_gltf (f3d-clip)"},
        "scene": 0, "scenes": [{"nodes": list(range(len(nodes)))}],
        "nodes": nodes, "meshes": meshes, "accessors": accessors,
        "bufferViews": views, "buffers": [{"byteLength": len(blob), "uri": root}],
    }
    if materials:
        gltf["materials"] = materials
    if catalog:
        gltf["asset"]["extras"] = {"appearance_report": Path(dst).with_suffix(".appearance.json").name}
    target = Path(dst)
    binary = target.with_name(root)
    binary_pending = binary.with_suffix(binary.suffix + ".pending")
    binary_pending.write_bytes(blob)
    binary_pending.replace(binary)
    json_pending = target.with_suffix(target.suffix + ".pending")
    json_pending.write_text(json.dumps(gltf, ensure_ascii=False), encoding="utf-8")
    json_pending.replace(target)
    if catalog:
        write_report(catalog, target.with_suffix(".appearance.json"))
        sys.stderr.write("sw_appearance: " + json.dumps(dict(catalog.stats)) + "\n")
    sys.stderr.write("sw_to_gltf: %d parts, %d triangles, %.1f MB\n"
                     % (len(nodes), total // 3, len(blob) / 1e6))
    return 0


if __name__ == "__main__":
    try:
        code = main()
    except Exception:  # noqa: BLE001 - report and exit non-zero
        import traceback
        traceback.print_exc()
        code = 1
    os._exit(code)
