#!/usr/bin/env python3
"""Convert SolidWorks .SLDPRT/.SLDASM directly to glTF 2.0 without FreeCAD.

Supports three modes:
  - mesh (Mode A): fast embedded display-mesh extraction + verified poses + appearances
  - brep (Mode B): OpenSW Parasolid->STEP + f3d-step-tess (OCCT) exact B-Rep tessellation
  - auto (default): Mode A first, with automatic Mode B fallback for parts without display meshes
"""

import argparse
from array import array
from collections import defaultdict
from dataclasses import dataclass
import json
import math
from operator import index as _index
import os
from pathlib import Path, PureWindowsPath
import re
import struct
import subprocess
import sys
import tempfile
from urllib.parse import quote
from xml.etree import ElementTree

from opensw_vendor.display_mesh import TABLE_SIGNATURE, iter_tables, read_table
from opensw_vendor.sldprt.assembly import NS, _matrice
from opensw_vendor.sldprt.container import ContainerError, open_container
from opensw_vendor.sldprt.load import load_model
from opensw_vendor.sldprt.step import write_step

DIRECTORY = "FaceTessellations/Directory"
PREFIX = "FaceTessellations/"
DISPLAY = "Contents/DisplayLists"
FEATURES = "swXmlContents/Features"
TREE = "swXmlContents/COMPINSTANCETREE"
STRING_MARKER = b"\xff\xfe\xff"
CHUNK_NAME = re.compile(r"\d{3}-\d{3}-\d{3}")


# ---------------------------------------------------------------------------
# Pure-Python 4x4 rigid transform helpers (row-major 4x4 tuples)
# ---------------------------------------------------------------------------

MAT_IDENTITY = (
    (1.0, 0.0, 0.0, 0.0),
    (0.0, 1.0, 0.0, 0.0),
    (0.0, 0.0, 1.0, 0.0),
    (0.0, 0.0, 0.0, 1.0),
)

# Swizzle Z-up (SolidWorks) -> Y-up (glTF): (x, y, z) -> (x, z, -y), det = +1
MAT_SWIZZLE = (
    (1.0, 0.0, 0.0, 0.0),
    (0.0, 0.0, 1.0, 0.0),
    (0.0, -1.0, 0.0, 0.0),
    (0.0, 0.0, 0.0, 1.0),
)

MAT_SWIZZLE_INV = (
    (1.0, 0.0, 0.0, 0.0),
    (0.0, 0.0, -1.0, 0.0),
    (0.0, 1.0, 0.0, 0.0),
    (0.0, 0.0, 0.0, 1.0),
)


def mat_from_sw(m):
    """Convert SolidWorks 12/13-element column-major transform (meters) to 4x4 row-major (mm)."""
    return (
        (m[0], m[3], m[6], 1000.0 * m[9]),
        (m[1], m[4], m[7], 1000.0 * m[10]),
        (m[2], m[5], m[8], 1000.0 * m[11]),
        (0.0, 0.0, 0.0, 1.0),
    )


def mat_to_sw(m):
    """Convert 4x4 row-major (mm) back to SolidWorks 13-element tuple (meters)."""
    return (
        m[0][0], m[1][0], m[2][0],
        m[0][1], m[1][1], m[2][1],
        m[0][2], m[1][2], m[2][2],
        m[0][3] / 1000.0, m[1][3] / 1000.0, m[2][3] / 1000.0,
        1.0,
    )


def mat_mul(a, b):
    return tuple(
        tuple(sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4))
        for r in range(4)
    )


def mat_inv_rigid(m):
    r00, r01, r02, tx = m[0]
    r10, r11, r12, ty = m[1]
    r20, r21, r22, tz = m[2]
    itx = -(r00 * tx + r10 * ty + r20 * tz)
    ity = -(r01 * tx + r11 * ty + r21 * tz)
    itz = -(r02 * tx + r12 * ty + r22 * tz)
    return (
        (r00, r10, r20, itx),
        (r01, r11, r21, ity),
        (r02, r12, r22, itz),
        (0.0, 0.0, 0.0, 1.0),
    )


def mat_to_gltf_col_major(m_sw):
    """Convert SolidWorks Z-up mm 4x4 matrix to glTF Y-up mm column-major 16-float list."""
    g = mat_mul(MAT_SWIZZLE, mat_mul(m_sw, MAT_SWIZZLE_INV))
    return [
        g[0][0], g[1][0], g[2][0], 0.0,
        g[0][1], g[1][1], g[2][1], 0.0,
        g[0][2], g[1][2], g[2][2], 0.0,
        g[0][3], g[1][3], g[2][3], 1.0,
    ]


# ---------------------------------------------------------------------------
# SolidWorks container & display-mesh stream readers (pure Python)
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class Entry:
    name: str
    key: bytes
    alias: bytes
    chunk: str
    index: int


@dataclass(frozen=True)
class Occurrence:
    name: str
    transform: tuple
    children: tuple = ()
    filename: str = ""
    configuration: str = ""
    cache_source: Path | None = None
    cache_occurrence: str = ""

    @property
    def part_key(self):
        return self.filename.casefold(), self.configuration.casefold()


def read_string(data, offset):
    if not data.startswith(STRING_MARKER, offset) or offset + 4 > len(data):
        return None
    size = data[offset + 3]
    start = offset + 4
    for sentinel, fmt in ((0xFF, "<H"), (0xFFFF, "<I")):
        if size != sentinel:
            break
        width = struct.calcsize(fmt)
        if start + width > len(data):
            return None
        size = struct.unpack_from(fmt, data, start)[0]
        start += width
    end = start + 2 * size
    if end > len(data):
        return None
    try:
        return data[start:end].decode("utf-16-le"), end
    except UnicodeError:
        return None


def rigid_transform(matrix):
    rows = [matrix[i:i + 3] for i in range(0, 9, 3)]
    for i, a in enumerate(rows):
        for j, b in enumerate(rows):
            if not math.isclose(sum(x * y for x, y in zip(a, b)), float(i == j), abs_tol=1e-6):
                return False
    a, b, c = rows
    det = (
        a[0] * (b[1] * c[2] - b[2] * c[1])
        - a[1] * (b[0] * c[2] - b[2] * c[0])
        + a[2] * (b[0] * c[1] - b[1] * c[0])
    )
    return math.isclose(det, 1.0, abs_tol=1e-6) and all(math.isfinite(v) for v in matrix[9:12])


def display_records(data, root_name):
    identity = (1, 0, 0, 0, 1, 0, 0, 0, 1)
    for match in re.finditer(STRING_MARKER, data):
        record = read_string(data, match.start())
        if record is None:
            continue
        text, end = record
        segments = [segment.rsplit("@", 1) for segment in text.split("/")]
        if not all(len(segment) == 2 for segment in segments) or segments[0][1] != root_name:
            continue
        flag = data[end] if end < len(data) else None
        if flag == 1 and end + 105 <= len(data):
            matrix = struct.unpack_from("<13d", data, end + 1)
            end += 105
        elif flag == 0 and end + 33 <= len(data):
            matrix = (*identity, *struct.unpack_from("<4d", data, end + 1))
            end += 33
        else:
            continue
        if matrix[12] == 1 and rigid_transform(matrix):
            yield "/".join(name for name, _ in segments), match.start(), end, matrix


def bounded_tables(data, start, end):
    while (at := data.find(TABLE_SIGNATURE, start, end)) >= 0:
        table = read_table(data, at)
        if table is not None and table.end <= end:
            yield table
            start = table.end
        else:
            start = at + 1


def directory_entries(data):
    if len(data) < 12 or struct.unpack_from("<I", data)[0] != 2:
        raise ValueError("Unsupported assembly mesh directory version.")
    declared = struct.unpack_from("<I", data, 8)[0]
    entries = []
    for match in re.finditer(re.escape(STRING_MARKER), data[12:]):
        name_record = read_string(data, 12 + match.start())
        if name_record is None:
            continue
        name, end = name_record
        segments = name.split("/")
        if any("@" not in segment for segment in segments):
            continue
        fields = end + 12
        for offset in range(fields + 16, fields + 33, 8):
            chunk_record = read_string(data, offset)
            if chunk_record is None:
                continue
            chunk, chunk_end = chunk_record
            if chunk_end + 4 > len(data) or (chunk and not CHUNK_NAME.fullmatch(chunk)):
                continue
            index = struct.unpack_from("<I", data, chunk_end)[0]
            if bool(chunk) == (index == 0xFFFFFFFF):
                continue
            path = "/".join(segment.rsplit("@", 1)[0] for segment in segments)
            entries.append(
                Entry(path, data[fields + 8:fields + 16], data[fields:fields + 8], chunk, index)
            )
            break
    if len(entries) > declared:
        raise ValueError("Assembly mesh directory has more records than declared.")
    return entries


def chunk_tables(data, entries):
    records = []
    for entry in entries:
        marker = struct.pack("<I", entry.index) + entry.key
        offset = data.find(marker)
        if offset < 0 or offset + 16 > len(data) or data.find(marker, offset + 1) >= 0:
            continue
        count = struct.unpack_from("<I", data, offset + 12)[0]
        records.append((offset, count, entry))

    records.sort(key=lambda row: row[0])
    for index, (start, count, entry) in enumerate(records):
        end = records[index + 1][0] if index + 1 < len(records) else len(data)
        tables = []
        pos = start + 16
        while len(tables) < count:
            at = data.find(TABLE_SIGNATURE, pos, end)
            if at < 0:
                break
            table = read_table(data, at)
            if table is None or table.end > end:
                pos = at + 1
                continue
            tables.append(table)
            pos = table.end
        if tables and len(tables) == count:
            yield entry, tables


def _tables_to_indexed_mesh_python(data, tables):
    """Pure-Python reference: display_mesh triangle strips -> glTF mesh arrays."""
    verts = []
    indices = []
    with memoryview(data) as view:
        for table in tables:
            offset, count = table.descriptors[1]
            base = len(verts) // 3
            raw_verts = struct.iter_unpack("<3f", view[offset:offset + 12 * count])
            if not count:
                continue
            # Convert SW meters Z-up -> glTF mm Y-up: (x, y, z) -> (1000*x, 1000*z, -1000*y)
            for x, y, z in raw_verts:
                if not (math.isfinite(x) and math.isfinite(y) and math.isfinite(z)):
                    return None
                verts.extend((1000.0 * x, 1000.0 * z, -1000.0 * y))
            cursor = 0
            for length in table.lengths:
                if length < 3 or cursor + length > count:
                    cursor += max(0, length)
                    continue
                for k in range(length - 2):
                    i0 = base + cursor + k
                    i1 = base + cursor + k + 1
                    i2 = base + cursor + k + 2
                    if k % 2:
                        indices.extend((i0, i2, i1))
                    else:
                        indices.extend((i0, i1, i2))
                cursor += length
    if not indices:
        return None
    # Retain double precision for accessor bounds without keeping millions of Python objects.
    return array("d", verts), array("I", indices)


_NATIVE_MESH_ABI = 1
_NATIVE_MESH_FALLBACK = object()
_NATIVE_MESH_STATE = None


def _native_mesh_library_path():
    """Resolve the optional helper only from fixed trusted application directories."""
    if os.environ.get("SWVIEW_NATIVE_MESH", "1") == "0":
        return None
    if sys.byteorder != "little":
        return None
    if array("d").itemsize != 8 or array("I").itemsize != 4:
        return None
    try:
        script_dir = Path(__file__).resolve().parent
    except OSError:
        return None
    candidates = []
    if os.name == "nt":
        if len(script_dir.parents) < 2:
            return None
        root = script_dir.parents[1]
        candidates.append((root / "bin" / "f3d_sw_mesh.dll", root))
    elif sys.platform.startswith("linux"):
        if len(script_dir.parents) < 3:
            return None
        root = script_dir.parents[2]
        candidates.append((root / "opt" / "f3d-clip" / "bin" / "libf3d_sw_mesh.so", root))
        candidates.append((root / "usr" / "bin" / "libf3d_sw_mesh.so", root))
    else:
        return None
    for candidate, trusted_root in candidates:
        try:
            if not candidate.is_file():
                continue
            resolved = candidate.resolve(strict=True)
            base = trusted_root.resolve(strict=True)
            resolved.relative_to(base)
        except (OSError, ValueError):
            continue
        return resolved
    return None


def _load_native_mesh_library():
    path = _native_mesh_library_path()
    if path is None:
        return False
    try:
        import ctypes

        class Table(ctypes.Structure):
            _fields_ = [
                ("offset", ctypes.c_uint64),
                ("vertex_count", ctypes.c_uint64),
                ("lengths_offset", ctypes.c_uint64),
                ("length_count", ctypes.c_uint64),
            ]

        lib = ctypes.CDLL(str(path))
        lib.f3d_sw_mesh_abi_version.argtypes = []
        lib.f3d_sw_mesh_abi_version.restype = ctypes.c_uint32
        if lib.f3d_sw_mesh_abi_version() != _NATIVE_MESH_ABI:
            return False
        lib.f3d_sw_mesh_measure.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(Table), ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_int64), ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64),
        ]
        lib.f3d_sw_mesh_measure.restype = ctypes.c_int32
        lib.f3d_sw_mesh_fill.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(Table), ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_int64), ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_double), ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32), ctypes.c_size_t,
        ]
        lib.f3d_sw_mesh_fill.restype = ctypes.c_int32
    except (ImportError, OSError, AttributeError, TypeError, ValueError):
        return False
    return lib, Table


def _native_mesh_runtime():
    global _NATIVE_MESH_STATE
    if os.environ.get("SWVIEW_NATIVE_MESH", "1") == "0":
        return None
    if _NATIVE_MESH_STATE is None:
        loaded = _load_native_mesh_library()
        _NATIVE_MESH_STATE = loaded if loaded else False
    return _NATIVE_MESH_STATE or None


def native_mesh_enabled():
    """True when the installed native helper was loaded and is eligible for use."""
    return _native_mesh_runtime() is not None


def _tables_to_indexed_mesh_native(runtime, data, tables):
    try:
        import ctypes
    except ImportError:
        return _NATIVE_MESH_FALLBACK

    lib, table_type = runtime
    if not isinstance(data, (bytes, bytearray, memoryview)):
        return _NATIVE_MESH_FALLBACK
    if not isinstance(data, bytes):
        try:
            data = bytes(data)
        except Exception:
            return _NATIVE_MESH_FALLBACK
    try:
        table_list = list(tables)
        table_array = (table_type * len(table_list))()
        lengths = array("q")
        for position, table in enumerate(table_list):
            offset, vertex_count = table.descriptors[1]
            offset = _index(offset)
            vertex_count = _index(vertex_count)
            if not (0 <= offset <= 0xFFFFFFFFFFFFFFFF):
                return _NATIVE_MESH_FALLBACK
            if not (0 <= vertex_count <= 0xFFFFFFFFFFFFFFFF):
                return _NATIVE_MESH_FALLBACK
            lengths_start = len(lengths)
            for length in table.lengths:
                length = _index(length)
                if not (-0x8000000000000000 <= length <= 0x7FFFFFFFFFFFFFFF):
                    return _NATIVE_MESH_FALLBACK
                lengths.append(length)
            item = table_array[position]
            item.offset = offset
            item.vertex_count = vertex_count
            item.lengths_offset = lengths_start
            item.length_count = len(lengths) - lengths_start
    except Exception:
        return _NATIVE_MESH_FALLBACK

    data_length = len(data)
    data_buffer = ctypes.c_char_p(data)
    data_pointer = ctypes.cast(data_buffer, ctypes.c_void_p)
    tables_pointer = table_array if table_list else None
    lengths_pointer = None
    if lengths:
        lengths_pointer = ctypes.cast(
            ctypes.c_void_p(lengths.buffer_info()[0]), ctypes.POINTER(ctypes.c_int64))
    try:
        needed_vertices = ctypes.c_uint64()
        needed_indices = ctypes.c_uint64()
        status = lib.f3d_sw_mesh_measure(
            data_pointer, data_length, tables_pointer, len(table_list),
            lengths_pointer, len(lengths),
            ctypes.byref(needed_vertices), ctypes.byref(needed_indices))
        if status != 0:
            return _NATIVE_MESH_FALLBACK
        if needed_indices.value == 0:
            return None
        count_vertices = needed_vertices.value
        count_indices = needed_indices.value
        if count_vertices > sys.maxsize or count_indices > sys.maxsize:
            return _NATIVE_MESH_FALLBACK
        vertices = array("d", [0.0]) * count_vertices
        indices = array("I", [0]) * count_indices
        vertices_pointer = ctypes.cast(
            ctypes.c_void_p(vertices.buffer_info()[0]), ctypes.POINTER(ctypes.c_double))
        indices_pointer = ctypes.cast(
            ctypes.c_void_p(indices.buffer_info()[0]), ctypes.POINTER(ctypes.c_uint32))
        status = lib.f3d_sw_mesh_fill(
            data_pointer, data_length, tables_pointer, len(table_list),
            lengths_pointer, len(lengths),
            vertices_pointer, count_vertices, indices_pointer, count_indices)
    except (OSError, ValueError, OverflowError, MemoryError):
        return _NATIVE_MESH_FALLBACK
    if status == 2:
        return None
    if status != 0:
        return _NATIVE_MESH_FALLBACK
    return vertices, indices


def tables_to_indexed_mesh(data, tables):
    """Convert display_mesh triangle strips to compact (vertices_gltf_flat, indices) arrays."""
    runtime = _native_mesh_runtime()
    if runtime is not None:
        if not isinstance(tables, (list, tuple)):
            tables = list(tables)
        result = _tables_to_indexed_mesh_native(runtime, data, tables)
        if result is not _NATIVE_MESH_FALLBACK:
            return result
    return _tables_to_indexed_mesh_python(data, tables)


def read_chunk(source, name):
    return open_container(source, lambda stream: stream == name).get(name)


def saved_configuration(metadata):
    if metadata is None:
        return ""
    configs = [
        node for node in ElementTree.fromstring(metadata.data).iter()
        if node.tag.rsplit("}", 1)[-1] == "swConfiguration"
    ]
    recent = [node for node in configs if node.get("swMostRecentConfiguration") == "YES"]
    selected = configs if len(configs) == 1 else recent
    return (selected[0].get("swName") or "") if len(selected) == 1 else ""


def part_display_mesh(source, configuration=None):
    container = open_container(source, lambda stream: stream in (DISPLAY, FEATURES))
    if configuration is not None and configuration:
        saved = saved_configuration(container.get(FEATURES))
        if saved and saved.casefold() != configuration.casefold():
            return None
    blob = container.get(DISPLAY)
    if blob is None:
        return None
    return tables_to_indexed_mesh(blob.data, list(iter_tables(blob.data)))


# ---------------------------------------------------------------------------
# Assembly occurrence hierarchy & verified display poses (pure Python)
# ---------------------------------------------------------------------------

def read_cached_tree(source):
    container = open_container(source, lambda name: name in (DISPLAY, DIRECTORY))
    display = container.get(DISPLAY)
    directory = container.get(DIRECTORY)
    if display is None or directory is None:
        return ()
    poses = {}
    for name, _, _, matrix in display_records(display.data, source.stem):
        match = poses.setdefault(name, matrix)
        if any(abs(a - b) > 1e-9 for a, b in zip(match, matrix)):
            return ()
    if not poses:
        return ()
    entries = directory_entries(directory.data)
    stored_keys = {entry.key for entry in entries if entry.chunk}
    mesh_paths = {entry.name for entry in entries if entry.chunk or entry.alias in stored_keys}
    if not mesh_paths:
        return ()
    children_by_parent = defaultdict(set)
    for path in sorted(mesh_paths):
        parent = ""
        for name in path.split("/"):
            child = f"{parent}/{name}" if parent else name
            children_by_parent[parent].add(child)
            parent = child

    def build(parent_path="", parent_pose=MAT_IDENTITY):
        for path in sorted(children_by_parent[parent_path]):
            if path not in poses:
                continue
            absolute = mat_from_sw(poses[path])
            local = mat_mul(mat_inv_rigid(parent_pose), absolute)
            transform = mat_to_sw(local)
            name = path.rsplit("/", 1)[-1]
            if path in mesh_paths and not children_by_parent[path]:
                yield Occurrence(
                    name, transform, filename=name, cache_source=source, cache_occurrence=path
                )
            else:
                yield Occurrence(name, transform, tuple(build(path, absolute)))

    return tuple(build())


def read_occurrences(source, *, recovered=None):
    root_file = Path(source).resolve()
    recovered = {} if recovered is None else recovered
    index = None
    trees = {}
    cached_trees = {}

    def load_tree(path):
        if path not in trees:
            blob = open_container(path, lambda name: name == TREE).get(TREE)
            if blob is None:
                raise ValueError(f"{path.name}: no readable component tree.")
            tree = ElementTree.fromstring(blob.data)
            files = {entry.get("id"): entry for entry in tree.iter(NS + "swFile")}
            models = {entry.get("id"): entry for entry in tree.iter(NS + "swModel")}
            configs = tree.find(NS + "swConfigurationList")
            if configs is None:
                raise ValueError(f"{path.name}: no saved root configuration list.")
            saved = configs.findall(NS + "swConfiguration")
            active = [e for e in saved if e.get("swMostRecentConfiguration") == "YES"]
            if len(saved) == 1:
                active = saved
            trees[path] = files, models, saved, active
        return trees[path]

    def find_external(windows_path):
        nonlocal index
        if index is None:
            index = defaultdict(list)
            for candidate in root_file.parent.rglob("*"):
                if candidate.suffix.casefold() == ".sldasm" and candidate.is_file():
                    index[candidate.name.casefold()].append(candidate)
        candidates = index[windows_path.name.casefold()]
        if len(candidates) == 1:
            return candidates[0].resolve()
        saved_parts = tuple(part.casefold() for part in windows_path.parts)
        for width in range(len(saved_parts), 1, -1):
            matches = [
                c for c in candidates
                if tuple(p.casefold() for p in c.parts[-width:]) == saved_parts[-width:]
            ]
            if len(matches) == 1:
                return matches[0].resolve()
        return None

    def selected(path, wanted=None):
        _, _, saved, active = load_tree(path)
        choices = active if wanted is None else [
            e for e in saved if (e.get("swName") or "").casefold() == wanted.casefold()
        ]
        if len(choices) != 1:
            return None, False
        return choices[0].get("swModelRef"), choices == active

    def walk(path, model_id, ancestors, prefix=""):
        files, models, _, _ = load_tree(path)
        identity = path, model_id
        if identity in ancestors or model_id not in models:
            return
        ancestors = ancestors | {identity}
        for entry in models[model_id].findall(NS + "swReference"):
            if entry.get("swHidden") == "YES" or entry.get("swSuppressed") == "YES":
                continue
            name = f"{entry.get('swName')}-{entry.get('swReferenceNumber')}"
            raw_transform = entry.get("swTransform")
            if not raw_transform:
                continue
            transform = _matrice(raw_transform)
            if not rigid_transform(transform) or not math.isclose(transform[12], 1, abs_tol=1e-7):
                continue
            reference = entry.get("swModelRef")
            child = models.get(reference)
            file = files.get(child.get("swFileRef")) if child is not None else None
            if file is None:
                continue
            windows_path = PureWindowsPath(file.get("swPath", ""))
            configuration = entry.get("swConfigurationName") or ""
            kind = file.get("swDocType")
            if kind == "ASSEMBLY":
                child_path = prefix + name
                child_source = path
                is_active = True
                if child.find(NS + "swReference") is None:
                    ext = find_external(windows_path)
                    if ext is None:
                        continue
                    child_source = ext
                    reference, is_active = selected(child_source, configuration)
                    if reference is None:
                        continue
                    recovered[child_path] = child_source, is_active
                children = tuple(walk(child_source, reference, ancestors, child_path + "/"))
                if not children and child_path in recovered and is_active:
                    if child_source not in cached_trees:
                        cached_trees[child_source] = read_cached_tree(child_source)
                    children = cached_trees[child_source]
                if children:
                    yield Occurrence(
                        name, transform, children,
                        filename=windows_path.name, configuration=configuration,
                    )
                else:
                    recovered.pop(child_path, None)
            elif kind == "PART":
                if windows_path.name:
                    yield Occurrence(
                        name, transform, filename=windows_path.name, configuration=configuration
                    )

    root_ref, _ = selected(root_file)
    if root_ref is None:
        return read_cached_tree(root_file)
    result = tuple(walk(root_file, root_ref, frozenset()))
    if not result:
        return read_cached_tree(root_file)
    return result


# ---------------------------------------------------------------------------
# Structured assembly bill of materials (sw.bom.json)
# ---------------------------------------------------------------------------

BOM_SCHEMA = 1

_BOM_STATUS_RANK = {
    "ok": 0,
    "material_unknown": 1,
    "geometry_missing": 2,
    "identity_unverified": 3,
    "reference_missing": 4,
    "ambiguous_reference": 5,
}


def _bom_density(material):
    if not isinstance(material, dict):
        return None
    physical = material.get("physical")
    if not isinstance(physical, dict):
        return None
    for key, entry in physical.items():
        if not isinstance(key, str) or not (
                key.upper() == "DENS" or key.casefold() == "density"):
            continue
        value = entry.get("value") if isinstance(entry, dict) else entry
        number = None
        if isinstance(value, bool):
            number = None
        elif isinstance(value, (int, float)):
            number = float(value)
        elif isinstance(value, str):
            try:
                number = float(value.strip())
            except ValueError:
                number = None
        if number is not None and math.isfinite(number) and number > 0:
            return number
    return None


def _bom_material(catalog, path, configuration):
    """Read an already extracted appearance record without touching catalog.issues."""
    if catalog is None:
        return None, None
    records = getattr(catalog, "records", None)
    if not isinstance(records, dict):
        return None, None
    record = records.get((str(path), configuration.casefold()))
    if not isinstance(record, dict):
        return None, None
    material = record.get("material")
    if not isinstance(material, dict):
        return None, None
    name = material.get("name")
    if not isinstance(name, str) or not name.strip():
        name = None
    return name, _bom_density(material)


def build_bom(source_name, occurrences, leaf_mesh_key, part_files, catalog=None):
    """Build schema 1 BOM data from the parsed occurrence tree.

    Uses only existing parsed occurrences, matched part file lists, extracted
    geometry path keys and appearance records. It never scans files or extracts
    material metadata again, and writes no absolute paths.
    """
    leaf_mesh_key = {} if leaf_mesh_key is None else leaf_mesh_key
    part_files = {} if part_files is None else part_files
    rows = []
    flat = {}

    def classify(node, path):
        has_geometry = path in leaf_mesh_key
        # Cached subassembly meshes lose the verified filename/configuration
        # binding. Empty references have no identity either; both stay isolated.
        if node.cache_source is not None or not node.filename:
            return "identity_unverified", None, None, None, has_geometry
        candidates = part_files.get(node.filename.casefold(), [])
        if len(candidates) > 1:
            return "ambiguous_reference", None, None, None, has_geometry
        if not candidates:
            identity = ("missing", node.filename.casefold(), node.configuration.casefold())
            return "reference_missing", identity, None, None, has_geometry
        candidate = Path(candidates[0])
        identity = ("part", candidate.name.casefold(), node.configuration.casefold())
        material, density = _bom_material(catalog, candidate, node.configuration)
        if not has_geometry:
            status = "geometry_missing"
        elif material is None:
            status = "material_unknown"
        else:
            status = "ok"
        return status, identity, material, density, has_geometry

    def visit(nodes, depth, prefix=""):
        for node in nodes:
            path = f"{prefix}{node.name}"
            if node.children:
                rows.append({
                    "depth": depth,
                    "name": node.name,
                    "path": path,
                    "filename": node.filename,
                    "configuration": node.configuration,
                    "kind": "assembly",
                    "quantity": 1,
                    "missing_geometry": 0,
                    "material": None,
                    "density": None,
                    "status": "ok",
                })
                visit(node.children, depth + 1, path + "/")
                continue
            status, identity, material, density, has_geometry = classify(node, path)
            missing = 0 if has_geometry else 1
            rows.append({
                "depth": depth,
                "name": node.name,
                "path": path,
                "filename": node.filename,
                "configuration": node.configuration,
                "kind": "part",
                "quantity": 1,
                "missing_geometry": missing,
                "material": material,
                "density": density,
                "status": status,
            })
            key = identity if identity is not None else ("instance", len(rows))
            if key not in flat:
                isolated = identity is None
                flat[key] = {
                    "name": node.name if isolated else "",
                    "path": path if isolated else "",
                    "filename": node.filename,
                    "configuration": node.configuration,
                    "kind": "part",
                    "quantity": 0,
                    "missing_geometry": 0,
                    "material": None,
                    "density": None,
                    "status": status,
                }
            group = flat[key]
            group["quantity"] += 1
            group["missing_geometry"] += missing
            if group["material"] is None and material is not None:
                group["material"] = material
            if group["density"] is None and density is not None:
                group["density"] = density
            if _BOM_STATUS_RANK[status] > _BOM_STATUS_RANK[group["status"]]:
                group["status"] = status

    visit(occurrences, 0)
    return {
        "schema": BOM_SCHEMA,
        "source": source_name,
        "rows": rows,
        "flat": list(flat.values()),
    }


def write_bom(target, data):
    target = Path(target)
    pending = None
    try:
        text = json.dumps(data, ensure_ascii=False, indent=2) + "\n"
        with tempfile.NamedTemporaryFile(
            "w", encoding="utf-8", delete=False, dir=target.parent,
            prefix=target.name + ".", suffix=".tmp",
        ) as handle:
            pending = Path(handle.name)
            handle.write(text)
        os.replace(pending, target)
        pending = None
    except BaseException:
        if pending is not None:
            try:
                pending.unlink()
            except OSError:
                pass
        raise


def emit_assembly_bom(source, target, occurrences, leaf_mesh_key, part_files, catalog=None):
    try:
        data = build_bom(source.name, occurrences, leaf_mesh_key, part_files, catalog)
        write_bom(Path(target).with_suffix(".bom.json"), data)
    except Exception as error:
        sys.stderr.write(f"sw_convert：BOM 生成失败：{error}\n")


def named_leaves(occurrences, prefix=""):
    for node in occurrences:
        path = prefix + node.name
        if node.children:
            yield from named_leaves(node.children, path + "/")
        else:
            yield path, (node, path)


def indexed_occurrences(occurrences, prefix=""):
    for node in occurrences:
        path = prefix + node.name
        yield path, node
        yield from indexed_occurrences(node.children, path + "/")


def resolve_global_poses(source, occurrences, recovered):
    """Compute verified global 4x4 mm transforms using DisplayLists with XML fallback."""
    all_nodes = list(indexed_occurrences(occurrences))
    expected_paths = {path for path, _ in all_nodes}

    # First compute composed XML transforms as fallback baseline
    xml_poses = {}

    def compose(nodes, parent_mat, prefix=""):
        for node in nodes:
            path = prefix + node.name
            mat = mat_mul(parent_mat, mat_from_sw(node.transform))
            xml_poses[path] = mat
            if node.children:
                compose(node.children, mat, path + "/")

    compose(occurrences, MAT_IDENTITY)

    # Now overlay verified global placements from DisplayLists
    display_poses = {}
    blob = read_chunk(source, DISPLAY)
    if blob is not None:
        conflict = set()
        for path, _, _, values in display_records(blob.data, source.stem):
            if path not in expected_paths:
                continue
            if path in display_poses:
                if any(abs(a - b) > 1e-9 for a, b in zip(display_poses[path], values)):
                    conflict.add(path)
            else:
                display_poses[path] = values
        for c in conflict:
            display_poses.pop(c, None)

    absolute = {path: mat_from_sw(m) for path, m in display_poses.items()}

    # Recover subassembly DisplayLists poses
    for name, (external, is_active) in (recovered or {}).items():
        if not is_active or name not in absolute:
            continue
        prefix = name + "/"
        missing = {p[len(prefix):] for p in expected_paths - absolute.keys() if p.startswith(prefix)}
        if not missing:
            continue
        ext_blob = read_chunk(external, DISPLAY)
        if ext_blob is None:
            continue
        for path, _, _, values in display_records(ext_blob.data, external.stem):
            if path in missing and (prefix + path) not in absolute:
                absolute[prefix + path] = mat_mul(absolute[name], mat_from_sw(values))

    # Fill any remaining with XML pose
    for path in expected_paths:
        if path not in absolute:
            absolute[path] = xml_poses[path]
    return absolute


# ---------------------------------------------------------------------------
# Mode A (Display Mesh) & Mode B (OpenSW -> STEP -> OCCT f3d-step-tess)
# ---------------------------------------------------------------------------

def extract_container_meshes(container_source, wanted_paths, progress=None):
    """Extract display meshes from a single SLDASM container's FaceTessellations or DisplayLists.

    Returns (path_to_mesh_id, unique_meshes) where unique_meshes[id] = (verts_flat, indices).
    """
    path_to_mid = {}
    unique_meshes = []

    if not wanted_paths:
        return path_to_mid, unique_meshes
    directory = read_chunk(container_source, DIRECTORY)
    if directory is not None:
        entries = directory_entries(directory.data)
        by_name = defaultdict(list)
        by_key = {}
        for entry in entries:
            by_name[entry.name].append(entry)
            if entry.chunk:
                by_key[entry.key] = entry

        entry_to_paths = defaultdict(list)
        for path in wanted_paths:
            matches = by_name.get(path)
            if not matches:
                continue
            entry = matches[0]
            stored = entry if entry.chunk else by_key.get(entry.alias)
            if stored is not None:
                entry_to_paths[stored].append(path)

        chunks = defaultdict(list)
        for stored in entry_to_paths:
            if stored.chunk:
                chunks[stored.chunk].append(stored)

        # Decode bounded batches so large containers need fewer full-file scans.
        names = list(chunks)
        batch = None
        for index, chunk_name in enumerate(names):
            if index % 8 == 0:
                wanted = {PREFIX + name for name in names[index:index + 8]}
                batch = open_container(container_source, wanted.__contains__)
            if progress:
                progress("解码显示网格", index, len(names))
            blob = batch.get(PREFIX + chunk_name)
            if blob is None:
                continue
            for entry, tables in chunk_tables(blob.data, chunks[chunk_name]):
                mesh = tables_to_indexed_mesh(blob.data, tables)
                if mesh is None:
                    continue
                mid = len(unique_meshes)
                unique_meshes.append(mesh)
                for path in entry_to_paths[entry]:
                    path_to_mid[path] = mid
        if progress and names:
            progress("解码显示网格", len(names), len(names))
        return path_to_mid, unique_meshes

    # Legacy pre-chunked DisplayLists fallback
    blob = read_chunk(container_source, DISPLAY)
    if blob is None:
        return path_to_mid, unique_meshes
    data = blob.data
    records = list(display_records(data, container_source.stem))
    wanted_set = set(wanted_paths)
    for (name, _, start, _), (_, limit, _, _) in zip(
        records, records[1:] + [(None, len(data), None, None)]
    ):
        if name not in wanted_set or name in path_to_mid:
            continue
        tables = list(bounded_tables(data, start, limit))
        if not tables:
            continue
        mesh = tables_to_indexed_mesh(data, tables)
        if mesh is not None:
            mid = len(unique_meshes)
            unique_meshes.append(mesh)
            path_to_mid[name] = mid
    return path_to_mid, unique_meshes


_TESS_CIRCLE_MAGIC = b"F3DOCCT\0"
_TESS_CIRCLE_VERSION = 1
_TESS_CIRCLE_BYTES = 9 * 8
_TESS_BREP_MAGIC = b"F3DBREP\0"
_TESS_BREP_VERSION = 1
_TESS_BREP_SUFFIX = ".brep"
_TESS_BREP_MAX_BODY_BYTES = 16 * 1024 * 1024
_TESS_BREP_MAX_TOTAL_BYTES = 64 * 1024 * 1024


def _tess_brep_path(bin_path):
    return Path(bin_path).with_suffix(_TESS_BREP_SUFFIX)


def _read_tess_breps(brep_path, num_bodies):
    """Parse the sidecar ASCII BREP stream produced beside f3d-step-tess output.

    Returns one entry per body: raw BREP bytes in original OCCT Z-up mm, or None
    when the sidecar is missing/corrupt, a body failed to serialize, or the body
    exceeds the per-body limit.
    """
    result = [None] * num_bodies
    try:
        raw = Path(brep_path).read_bytes()
    except OSError:
        return result
    if len(raw) < 16 or raw[:8] != _TESS_BREP_MAGIC:
        return result
    version, body_count = struct.unpack_from("<II", raw, 8)
    if version != _TESS_BREP_VERSION or body_count != num_bodies:
        return result
    offset = 16
    for index in range(num_bodies):
        if offset + 4 > len(raw):
            return [None] * num_bodies
        (size,) = struct.unpack_from("<I", raw, offset)
        offset += 4
        if size > len(raw) - offset:
            return [None] * num_bodies
        data = raw[offset:offset + size]
        offset += size
        if data and len(data) <= _TESS_BREP_MAX_BODY_BYTES:
            result[index] = data
    if offset != len(raw):
        return [None] * num_bodies
    return result


def _read_tess_circles(raw, offset, num_bodies):
    """Parse the optional per-body full-circle extension appended by f3d-step-tess."""
    if offset >= len(raw):
        return None
    if len(raw) - offset < 16 or raw[offset:offset + 8] != _TESS_CIRCLE_MAGIC:
        return None
    version, body_count = struct.unpack_from("<II", raw, offset + 8)
    offset += 16
    if version != _TESS_CIRCLE_VERSION or body_count != num_bodies:
        return None
    if body_count > (len(raw) - offset) // 4:
        return None
    counts = struct.unpack_from(f"<{body_count}I", raw, offset) if body_count else ()
    offset += body_count * 4
    remaining = len(raw) - offset
    if remaining % _TESS_CIRCLE_BYTES or sum(counts) != remaining // _TESS_CIRCLE_BYTES:
        return None
    result = []
    for count in counts:
        rows = []
        for _ in range(count):
            values = struct.unpack_from("<9d", raw, offset)
            offset += _TESS_CIRCLE_BYTES
            if not all(math.isfinite(value) for value in values):
                return None
            row = []
            for i in (0, 3, 6):
                # OCCT Z-up mm -> glTF Y-up mm: (x, y, z) -> (x, z, -y)
                row.extend((values[i], values[i + 2], -values[i + 1]))
            rows.append(row)
        result.append(rows)
    return result


def read_tess_bin(bin_path, brep_path=None, *, include_brep=False):
    """Read binary output of f3d-step-tess -> list of per-body tuples.

    Without brep_path/include_brep each item is (verts_gltf_flat, indices, circles).
    With BREP requested each item additionally carries raw OCCT Z-up mm ASCII BREP
    bytes (or None): (verts_gltf_flat, indices, circles, brep_or_None).
    circles is a list of 9-double rows (centre, two radius endpoints) in glTF Y-up mm,
    or None when the body has no valid circle metadata.
    """
    if include_brep and brep_path is None:
        brep_path = _tess_brep_path(bin_path)
    raw = Path(bin_path).read_bytes()
    if len(raw) < 4:
        return []
    offset = 0
    (num_bodies,) = struct.unpack_from("<I", raw, offset)
    offset += 4
    parsed = []
    for _ in range(num_bodies):
        if offset + 8 > len(raw):
            raise ValueError("truncated f3d-step-tess output")
        n_verts, n_idx = struct.unpack_from("<II", raw, offset)
        offset += 8
        vert_bytes = n_verts * 12
        idx_bytes = n_idx * 4
        if offset + vert_bytes + idx_bytes > len(raw):
            raise ValueError("truncated f3d-step-tess output")
        raw_verts = struct.unpack_from(f"<{n_verts * 3}f", raw, offset)
        offset += vert_bytes
        indices = list(struct.unpack_from(f"<{n_idx}I", raw, offset))
        offset += idx_bytes
        # Swizzle OCCT Z-up mm -> glTF Y-up mm: (x, y, z) -> (x, z, -y)
        verts = []
        for i in range(0, len(raw_verts), 3):
            verts.extend((raw_verts[i], raw_verts[i + 2], -raw_verts[i + 1]))
        parsed.append((verts, indices))
    circles_by_body = None
    try:
        circles_by_body = _read_tess_circles(raw, offset, num_bodies)
    except Exception:
        # Corrupt optional metadata must never invalidate the mesh.
        circles_by_body = None
    breps_by_body = None
    if brep_path is not None:
        breps_by_body = _read_tess_breps(brep_path, num_bodies)
    bodies = []
    for index, (verts, indices) in enumerate(parsed):
        if indices:
            circles = None
            if circles_by_body is not None:
                circles = circles_by_body[index] or None
            if breps_by_body is None:
                bodies.append((verts, indices, circles))
            else:
                bodies.append((verts, indices, circles, breps_by_body[index]))
    return bodies


def tessellate_parts_brep(part_requests, tess_bin, lin_defl=0.1, ang_defl=0.5, progress=None):
    """Convert SolidWorks parts via pure-Python OpenSW->STEP + OCCT f3d-step-tess.

    part_requests: list of (key, Path, configuration)
    Returns dict: key -> list of per-body tuples
    (verts_gltf_flat, indices, circles_or_None, brep_bytes_or_None).
    BREP bytes are attached only for complete conversions: LocalBodies snapshots,
    partial STEP exports and failed conversions leave the BREP slot None.
    """
    if not part_requests:
        return {}
    if not tess_bin or not Path(tess_bin).is_file():
        raise RuntimeError(f"f3d-step-tess not found: {tess_bin}")

    results = {}
    with tempfile.TemporaryDirectory(prefix="sw_brep_") as td:
        tmp = Path(td)
        manifest_lines = []
        jobs = []
        for idx, (key, part_path, config) in enumerate(part_requests):
            if progress:
                progress("转换零件实体", idx, len(part_requests))
            step_path = tmp / f"p{idx}.step"
            out_bin = tmp / f"p{idx}.bin"
            try:
                model = load_model(part_path, configuration=config or None)
                is_local_body = bool(getattr(model, "from_local_body", False))
                if is_local_body:
                    sys.stderr.write(
                        f"sw_convert：{part_path.name} 使用 LocalBodies 特征快照，"
                        "请对照原始 CAD 确认最终几何。\n")
                report = write_step(model, step_path)
                partial_export = bool(report.skipped_bodies or report.refusals())
                if partial_export:
                    sys.stderr.write(f"sw_convert：{part_path.name} STEP 导出警告：{report}\n")
            except Exception as err:
                sys.stderr.write(f"sw_convert：B-Rep 解析跳过 {part_path.name}：{err}\n")
                continue
            manifest_lines.append(f"{step_path}\t{out_bin}")
            jobs.append((key, out_bin, not is_local_body and not partial_export))

        if not jobs:
            return results

        if progress:
            progress("转换零件实体", len(part_requests), len(part_requests))
            progress(f"OCCT 三角化（{len(jobs)} 个零件）")
        manifest = tmp / "manifest.tsv"
        manifest.write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
        proc = subprocess.run(
            [str(tess_bin), "--batch", str(manifest), str(lin_defl), str(ang_defl), "--brep"],
            capture_output=True, text=True, check=False,
        )
        if proc.stderr.strip():
            sys.stderr.write(proc.stderr)

        for key, out_bin, allow_brep in jobs:
            if out_bin.is_file():
                if allow_brep:
                    brep_path = _tess_brep_path(out_bin)
                    bodies = read_tess_bin(out_bin, brep_path=brep_path)
                else:
                    bodies = read_tess_bin(out_bin)
                if bodies:
                    results[key] = bodies
    return results


# ---------------------------------------------------------------------------
# glTF 2.0 writer with mesh instancing & hierarchical scene tree
# ---------------------------------------------------------------------------

class GltfBuilder:
    def __init__(self):
        self.blob = bytearray()
        self.views = []
        self.accessors = []
        self.meshes = []
        self.materials = []
        self.material_index = {}
        self.nodes = []
        self.total_triangles = 0
        self._brep_views = {}
        self._brep_total = 0

    def _pad4(self):
        rem = len(self.blob) & 3
        if rem:
            self.blob.extend(b"\0" * (4 - rem))

    def _append_array(self, kind, values):
        packed = values if isinstance(values, array) and values.typecode == kind else array(kind, values)
        if sys.byteorder == "little" and packed.itemsize == 4:
            self.blob.extend(memoryview(packed).cast("B"))
        else:
            self.blob.extend(struct.pack(f"<{len(values)}{kind}", *values))

    def _add_brep_view(self, data):
        if not isinstance(data, (bytes, bytearray, memoryview)):
            return None
        if not data or len(data) > _TESS_BREP_MAX_BODY_BYTES:
            return None
        raw = bytes(data)
        existing = self._brep_views.get(raw)
        if existing is not None:
            return existing
        if self._brep_total + len(raw) > _TESS_BREP_MAX_TOTAL_BYTES:
            return None
        self._pad4()
        offset = len(self.blob)
        self.blob.extend(raw)
        view = len(self.views)
        self.views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(raw)})
        self._brep_views[raw] = view
        self._brep_total += len(raw)
        return view

    def _material_id(self, material):
        if material is None:
            return None
        key = json.dumps(material, sort_keys=True)
        if key not in self.material_index:
            self.material_index[key] = len(self.materials)
            self.materials.append(material)
        return self.material_index[key]

    def add_mesh(self, primitives):
        """primitives: list of (verts_flat, indices, material_dict_or_None[, circles[, brep]]) -> mesh index."""
        gltf_prims = []
        for primitive in primitives:
            verts, indices, material = primitive[0], primitive[1], primitive[2]
            circles = primitive[3] if len(primitive) > 3 else None
            brep = primitive[4] if len(primitive) > 4 else None
            if not verts or not indices:
                continue
            n_verts = len(verts) // 3
            xs = verts[0::3]
            ys = verts[1::3]
            zs = verts[2::3]
            lo = [min(xs), min(ys), min(zs)]
            hi = [max(xs), max(ys), max(zs)]

            self._pad4()
            v_off = len(self.blob)
            self._append_array("f", verts)
            v_len = len(self.blob) - v_off
            v_view = len(self.views)
            self.views.append({"buffer": 0, "byteOffset": v_off, "byteLength": v_len, "target": 34962})
            v_acc = len(self.accessors)
            self.accessors.append({
                "bufferView": v_view, "componentType": 5126,
                "count": n_verts, "type": "VEC3", "min": lo, "max": hi,
            })

            self._pad4()
            i_off = len(self.blob)
            self._append_array("I", indices)
            i_len = len(self.blob) - i_off
            i_view = len(self.views)
            self.views.append({"buffer": 0, "byteOffset": i_off, "byteLength": i_len, "target": 34963})
            i_acc = len(self.accessors)
            self.accessors.append({
                "bufferView": i_view, "componentType": 5125,
                "count": len(indices), "type": "SCALAR",
            })

            prim = {"attributes": {"POSITION": v_acc}, "indices": i_acc}
            extras = {}
            if circles:
                rows = []
                for row in circles:
                    if len(row) != 9:
                        continue
                    values = [float(value) for value in row]
                    if all(math.isfinite(value) for value in values):
                        rows.append(values)
                if rows:
                    extras["f3dOcctCirclesV1"] = rows
            brep_view = self._add_brep_view(brep)
            if brep_view is not None:
                extras["f3dOcctBrepV1"] = brep_view
            if extras:
                prim["extras"] = extras
            mat_id = self._material_id(material)
            if mat_id is not None:
                prim["material"] = mat_id
            gltf_prims.append(prim)
            self.total_triangles += len(indices) // 3

        if not gltf_prims:
            return None
        mesh_id = len(self.meshes)
        self.meshes.append({"primitives": gltf_prims})
        return mesh_id

    def add_node(self, name, mesh_id=None, matrix=None, children=None):
        node = {"name": name}
        if mesh_id is not None:
            node["mesh"] = mesh_id
        if matrix is not None:
            node["matrix"] = matrix
        if children:
            node["children"] = list(children)
        nid = len(self.nodes)
        self.nodes.append(node)
        return nid

    def write(self, target_gltf, root_nodes):
        target = Path(target_gltf)
        bin_path = target.with_suffix(".bin")
        bin_path.write_bytes(self.blob)
        doc = {
            "asset": {"version": "2.0", "generator": "f3d-clip sw_convert (native OpenSW)"},
            "scene": 0,
            "scenes": [{"nodes": list(root_nodes)}],
            "nodes": self.nodes,
            "meshes": self.meshes,
            "buffers": [{"uri": quote(bin_path.name), "byteLength": len(self.blob)}],
            "bufferViews": self.views,
            "accessors": self.accessors,
        }
        if self.materials:
            doc["materials"] = self.materials
        target.write_text(json.dumps(doc), encoding="utf-8")


# ---------------------------------------------------------------------------
# Top-level single-part and assembly conversion pipelines
# ---------------------------------------------------------------------------

def index_part_files(root_dir):
    files = defaultdict(list)
    for path in Path(root_dir).rglob("*"):
        if path.is_file() and path.suffix.casefold() == ".sldprt":
            files[path.name.casefold()].append(path)
    return files


def convert_part(source, target, *, mode, use_appearance, tess_bin):
    source = Path(source).resolve()
    catalog = None
    record = None
    if use_appearance:
        import sw_appearance
        catalog = sw_appearance.AppearanceCatalog(source)
        record = catalog.main

    bodies = None
    used_mode = mode
    if mode in ("auto", "mesh"):
        mesh = part_display_mesh(source)
        if mesh is not None:
            bodies = [mesh]
            used_mode = "mesh"
    if bodies is None and mode in ("auto", "brep"):
        res = tessellate_parts_brep([("main", source, "")], tess_bin)
        bodies = res.get("main")
        used_mode = "brep"

    if not bodies:
        raise RuntimeError(f"无法提取零件几何（模式={mode}）：{source.name}")

    builder = GltfBuilder()
    prims = []
    for idx, body in enumerate(bodies):
        verts, indices = body[0], body[1]
        circles = body[2] if len(body) > 2 else None
        brep = body[3] if len(body) > 3 else None
        mat = None
        if catalog is not None and record is not None:
            mat = catalog.for_piece(record, idx if used_mode == "brep" else None, len(bodies))
        prims.append((verts, indices, mat, circles, brep))
    mesh_id = builder.add_mesh(prims)
    root_id = builder.add_node(source.stem, mesh_id=mesh_id)
    builder.write(target, [root_id])

    if catalog is not None:
        import sw_appearance
        sw_appearance.write_report(catalog, Path(target).with_suffix(".appearance.json"))
        sw_appearance.write_materials_tsv(catalog, Path(target).with_suffix(".materials.tsv"))

    sys.stderr.write(
        f"sw_convert：模式={used_mode}，1 个零件，{builder.total_triangles:,} 个三角面，"
        f"{len(builder.blob) / 1e6:.1f} MB\n"
    )


def convert_assembly(source, target, *, mode, use_appearance, tess_bin):
    from sw_progress import AssemblyProgress
    progress = AssemblyProgress()
    try:
        _convert_assembly(source, target, mode, use_appearance, tess_bin, progress)
    finally:
        progress.close()


def _convert_assembly(source, target, mode, use_appearance, tess_bin, progress):
    progress("读取装配层级与位姿")
    source = Path(source).resolve()
    recovered = {}
    occurrences = read_occurrences(source, recovered=recovered)
    if not occurrences:
        raise RuntimeError(f"装配体中未找到可见组件：{source.name}")

    global_poses = resolve_global_poses(source, occurrences, recovered)
    leaf_list = list(named_leaves(occurrences))

    catalog = None
    if use_appearance:
        import sw_appearance
        progress("索引引用文件与材料")
        catalog = sw_appearance.AppearanceCatalog(source, occurrences=occurrences)
    part_files = catalog.files if catalog is not None else index_part_files(source.parent)

    # Map each leaf path -> list of (verts, indices) bodies and whether body order is B-Rep exact
    leaf_mesh_key = {}       # leaf_path -> shared_key
    shared_geometries = {}   # shared_key -> (list_of_(verts, indices), is_brep_ordered)
    missing_leaves = []

    def extract_mesh_leaves(candidates, *, prefetch_root):
        # 1) Root container FaceTessellations / DisplayLists
        root_wanted = [
            path for path, node in candidates
            if node.cache_source is None and path not in leaf_mesh_key
        ]
        if prefetch_root and catalog is not None:
            # Start appearance workers before decoding the root display mesh and
            # collect their results in task order once the mesh is extracted.
            with catalog.prefetch(progress):
                root_map, root_meshes = (
                    extract_container_meshes(source, root_wanted, progress)
                    if root_wanted else ({}, {})
                )
        elif root_wanted:
            try:
                root_map, root_meshes = extract_container_meshes(source, root_wanted, progress)
            except (ContainerError, ValueError, OSError, ElementTree.ParseError, struct.error) as exc:
                import sys
                print(f"警告: 读取根容器网格失败 {source}: {exc}", file=sys.stderr)
                root_map, root_meshes = {}, {}
        else:
            root_map, root_meshes = {}, {}
        for path, mid in root_map.items():
            key = ("root_mesh", mid)
            shared_geometries[key] = ([root_meshes[mid]], False)
            leaf_mesh_key[path] = key

        # 2) Cached subassembly containers
        by_cache_src = defaultdict(list)
        for path, node in candidates:
            if node.cache_source is not None and path not in leaf_mesh_key:
                by_cache_src[node.cache_source].append((path, node.cache_occurrence))
        for index, (cache_src, items) in enumerate(by_cache_src.items()):
            progress("读取子装配网格", index, len(by_cache_src))
            try:
                c_map, c_meshes = extract_container_meshes(cache_src, [occ for _, occ in items])
            except (ContainerError, ValueError, OSError, ElementTree.ParseError, struct.error) as exc:
                import sys
                print(f"警告: 读取子装配网格失败 {cache_src}: {exc}", file=sys.stderr)
                c_map, c_meshes = {}, {}
            for path, occ in items:
                if occ in c_map:
                    mid = c_map[occ]
                    key = ("cache_mesh", str(cache_src), mid)
                    shared_geometries[key] = ([c_meshes[mid]], False)
                    leaf_mesh_key[path] = key
        if by_cache_src:
            progress("读取子装配网格", len(by_cache_src), len(by_cache_src))

        # 3) Referenced .SLDPRT DisplayLists for remaining leaves
        unresolved = [(path, node) for path, node in candidates if path not in leaf_mesh_key]
        part_mesh_cache = {}
        for index, (path, node) in enumerate(unresolved):
            progress("读取引用零件", index, len(unresolved))
            pkey = node.part_key
            if pkey not in part_mesh_cache:
                cands = part_files.get(pkey[0], [])
                mesh = None
                if len(cands) == 1:
                    try:
                        mesh = part_display_mesh(cands[0], node.configuration)
                    except (ContainerError, ValueError, OSError, ElementTree.ParseError, struct.error) as exc:
                        import sys
                        print(f"警告: 读取引用零件失败 {cands[0]}: {exc}", file=sys.stderr)
                        mesh = None
                part_mesh_cache[pkey] = mesh
            mesh = part_mesh_cache[pkey]
            if mesh is not None:
                key = ("part_mesh", pkey)
                shared_geometries[key] = ([mesh], False)
                leaf_mesh_key[path] = key
        if unresolved:
            progress("读取引用零件", len(unresolved), len(unresolved))

    if mode in ("auto", "mesh"):
        extract_mesh_leaves(
            [(path, node) for path, (node, _) in leaf_list],
            prefetch_root=True,
        )
        missing_leaves = [
            (path, node) for path, (node, _) in leaf_list
            if path not in leaf_mesh_key
        ]
    else:
        if catalog is not None:
            catalog.prefetch_all(progress)
        extract_mesh_leaves(
            [(path, node) for path, (node, _) in leaf_list],
            prefetch_root=False,
        )
        missing_leaves = [(path, node) for path, (node, _) in leaf_list]

    # Mode B (or Mode A fallback for parts lacking display meshes)
    mismatch_count = 0
    if missing_leaves and mode in ("auto", "brep"):
        unique_brep = {}
        for _, node in missing_leaves:
            if node.part_key in unique_brep or node.cache_source is not None:
                continue
            cands = part_files.get(node.part_key[0], [])
            if len(cands) == 1:
                unique_brep[node.part_key] = (node.part_key, cands[0], node.configuration)
        if unique_brep:
            sys.stderr.write(
                f"sw_convert：正在用 OCCT 对 {len(unique_brep)} 个零件执行 B-Rep 三角化…\n"
            )
            brep_results = tessellate_parts_brep(list(unique_brep.values()), tess_bin, progress=progress)
            bounds_cache = {}

            def bounds_for(key, bodies):
                if key not in bounds_cache:
                    import math
                    lo = [math.inf, math.inf, math.inf]
                    hi = [-math.inf, -math.inf, -math.inf]
                    valid = True
                    for body in bodies:
                        verts = body[0]
                        if len(verts) % 3:
                            valid = False
                            break
                        for i in range(0, len(verts), 3):
                            for axis in range(3):
                                value = verts[i + axis]
                                if not isinstance(value, (int, float)) or not math.isfinite(value):
                                    valid = False
                                    break
                                if value < lo[axis]:
                                    lo[axis] = value
                                if value > hi[axis]:
                                    hi[axis] = value
                            if not valid:
                                break
                        if not valid:
                            break
                    bounds_cache[key] = (
                        tuple(lo) + tuple(hi)
                        if valid and lo[0] != math.inf else None
                    )
                return bounds_cache[key]

            for path, node in missing_leaves:
                bodies = brep_results.get(node.part_key)
                if bodies:
                    brep_key = ("brep", node.part_key)
                    display_key = leaf_mesh_key.get(path)
                    if mode == "brep" and display_key is not None:
                        display_bounds = bounds_for(
                            display_key, shared_geometries[display_key][0])
                        brep_bounds = bounds_for(brep_key, bodies)
                        if (display_bounds is None or brep_bounds is None or
                                any(abs(a - b) > 1.0
                                    for a, b in zip(display_bounds, brep_bounds))):
                            mismatch_count += 1
                            continue
                    shared_geometries[brep_key] = (bodies, True)
                    leaf_mesh_key[path] = brep_key

    brep_count = sum(
        1 for path, _ in leaf_list
        if path in leaf_mesh_key and shared_geometries[leaf_mesh_key[path]][1]
    )
    if mode == "brep":
        fallback_count = sum(
            1 for path, _ in leaf_list
            if path in leaf_mesh_key and not shared_geometries[leaf_mesh_key[path]][1]
        )
        if mismatch_count:
            sys.stderr.write(
                f"sw_convert：警告：{mismatch_count} 个实例的 B-Rep 外形边界"
                f"与原显示网格偏差超过 1.0mm 或非有限，已保留显示网格\n"
            )
        if fallback_count:
            sys.stderr.write(
                f"sw_convert：警告：{fallback_count} 个实例未使用 B-Rep，已回退显示网格\n"
            )

    if not leaf_mesh_key:
        raise RuntimeError(f"未能从装配体提取任何显示几何（模式={mode}）：{source.name}")

    # Build glTF with shared instanced meshes + hierarchical assembly nodes
    builder = GltfBuilder()
    gltf_mesh_cache = {}  # (geom_key, appearance_key) -> gltf_mesh_id

    def get_gltf_mesh(path, node):
        geom_key = leaf_mesh_key.get(path)
        if geom_key is None:
            return None
        bodies, is_brep = shared_geometries[geom_key]
        record = None
        if catalog is not None:
            record = catalog.for_occurrence(path, node)
        # Cache by (geom_key, record_source, record_config) so identical parts share one glTF mesh!
        rec_key = (record["source"], record["configuration"]) if record else None
        cache_key = (geom_key, rec_key)
        if cache_key not in gltf_mesh_cache:
            prims = []
            for idx, body in enumerate(bodies):
                verts, indices = body[0], body[1]
                circles = body[2] if len(body) > 2 else None
                brep = body[3] if len(body) > 3 else None
                mat = None
                if catalog is not None and record is not None:
                    mat = catalog.for_piece(record, idx if is_brep else None, len(bodies))
                prims.append((verts, indices, mat, circles, brep))
            gltf_mesh_cache[cache_key] = builder.add_mesh(prims)
        return gltf_mesh_cache[cache_key]

    instance_count = 0

    def build_nodes(nodes, parent_global, prefix=""):
        nonlocal instance_count
        ids = []
        for node in nodes:
            path = prefix + node.name
            node_global = global_poses[path]
            local_mat = mat_mul(mat_inv_rigid(parent_global), node_global)
            gltf_mat = mat_to_gltf_col_major(local_mat)
            if node.children:
                child_ids = build_nodes(node.children, node_global, path + "/")
                if child_ids:
                    ids.append(builder.add_node(node.name, matrix=gltf_mat, children=child_ids))
            else:
                mesh_id = get_gltf_mesh(path, node)
                if mesh_id is not None:
                    ids.append(builder.add_node(node.name, mesh_id=mesh_id, matrix=gltf_mat))
                    instance_count += 1
        return ids

    progress(f"生成场景（{len(leaf_mesh_key)} 个实例）")
    root_children = build_nodes(occurrences, MAT_IDENTITY)
    if not root_children:
        raise RuntimeError(f"装配体节点为空：{source.name}")
    root_id = builder.add_node(source.stem, children=root_children)
    progress("写入几何与材料")
    builder.write(target, [root_id])

    if catalog is not None:
        import sw_appearance
        sw_appearance.write_report(catalog, Path(target).with_suffix(".appearance.json"))
        sw_appearance.write_materials_tsv(catalog, Path(target).with_suffix(".materials.tsv"))

    emit_assembly_bom(source, target, occurrences, leaf_mesh_key, part_files, catalog)

    mesh_instances = instance_count - brep_count
    sys.stderr.write(
        f"sw_convert：模式={mode}，{instance_count}/{len(leaf_list)} 个实例"
        f"（显示网格 {mesh_instances} / OCCT B-Rep {brep_count}），"
        f"{len(builder.meshes)} 个共享网格，{builder.total_triangles:,} 个唯一三角面，"
        f"{len(builder.blob) / 1e6:.1f} MB\n"
    )


def main():
    parser = argparse.ArgumentParser(description="Native SolidWorks to glTF converter (no FreeCAD)")
    parser.add_argument("source", help="Input .SLDPRT or .SLDASM")
    parser.add_argument("target", help="Output .gltf path")
    parser.add_argument("--mode", choices=("auto", "mesh", "brep"), default="auto")
    parser.add_argument("--appearance", choices=("0", "1"), default="1")
    parser.add_argument("--tess", default="", help="Path to f3d-step-tess binary")
    args = parser.parse_args()

    source = Path(args.source).resolve()
    target = Path(args.target).resolve()
    target.parent.mkdir(parents=True, exist_ok=True)
    use_appearance = args.appearance == "1"

    ext = source.suffix.casefold()
    if ext == ".sldprt":
        convert_part(source, target, mode=args.mode, use_appearance=use_appearance, tess_bin=args.tess)
    elif ext == ".sldasm":
        convert_assembly(source, target, mode=args.mode, use_appearance=use_appearance, tess_bin=args.tess)
    else:
        raise SystemExit(f"sw_convert：不支持的文件类型：{source.suffix}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
