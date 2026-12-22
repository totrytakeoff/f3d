"""Generate a synthetic display stream for package tests and check OLE conversion."""
import argparse
from contextlib import redirect_stderr
import io
import math
import os
from unittest.mock import patch
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
HELPERS = ROOT / "payload/usr/share/f3d-clip"
PAIR_STEP = ROOT / "testing/measurements/pair.step"
TESS_CIRCLE_MAGIC = b"F3DOCCT\0"
TESS_BREP_MAGIC = b"F3DBREP\0"
sys.path.insert(0, str(HELPERS))

import sw_convert
from opensw_vendor.sldprt import builtin, dcl
from opensw_vendor.sldprt.xt.binary import BinaryError, parse_nodes
from opensw_vendor.sldprt.container import SECTION_MAGIC
from opensw_vendor.sldprt.load import load_model
from opensw_vendor.sldprt.local_body import _payload
from opensw_vendor.sldprt.step import write_step
from sw_convert import GltfBuilder, part_display_mesh, read_tess_bin
from sw_progress import AssemblyProgress


def make_fixture(path):
    # A 20 mm square strip in a minimal block container, no customer geometry.
    raw = b"".join([
        struct.pack("<5I", 4, 8, 2, 1, 4),
        struct.pack("<4I12f", 12, 100, 2, 4, 0, 0, 0, .02, 0, 0, 0, .02, 0, .02, .02, 0),
        struct.pack("<4I", 12, 100, 2, 0),
        struct.pack("<5I", 4, 8, 2, 1, 0),
        struct.pack("<5I", 4, 8, 2, 1, 6),
        struct.pack("<4IB", 1, 8, 2, 1, 0),
    ])
    name = bytes((b >> 4) | ((b & 15) << 4) for b in b"Contents/DisplayLists")
    packed = zlib.compress(raw)[2:-4]
    header = struct.pack("<6s5I", bytes.fromhex("140006000800"), 1, zlib.crc32(raw),
                         len(packed), len(raw), len(name))
    path.write_bytes(header + name + packed)


def find_tess_binary():
    override = os.environ.get("F3D_STEP_TESS")
    if override:
        candidate = Path(override)
        return candidate if candidate.is_file() else None
    names = ("f3d-step-tess.exe",) if os.name == "nt" else ("f3d-step-tess",)
    folders = (
        ROOT / "payload/opt/f3d-clip/bin",
        ROOT / "bin",
        ROOT / "build/plugins/occt",
        ROOT / "build/plugins/occt/Release",
    )
    for folder in folders:
        for name in names:
            candidate = folder / name
            if candidate.is_file():
                return candidate
    return None


def tess_binary(bodies, extension=b""):
    out = bytearray(struct.pack("<I", len(bodies)))
    for verts, indices in bodies:
        out += struct.pack("<II", len(verts) // 3, len(indices))
        out += struct.pack(f"<{len(verts)}f", *verts)
        out += struct.pack(f"<{len(indices)}I", *indices)
    out += extension
    return bytes(out)


def circle_extension(circle_bodies, *, magic=TESS_CIRCLE_MAGIC, version=1, body_count=None):
    out = bytearray(magic)
    out += struct.pack(
        "<II", version, len(circle_bodies) if body_count is None else body_count)
    for rows in circle_bodies:
        out += struct.pack("<I", len(rows))
    for rows in circle_bodies:
        for row in rows:
            out += struct.pack("<9d", *row)
    return bytes(out)


def brep_sidecar(payloads, *, magic=TESS_BREP_MAGIC, version=1, body_count=None):
    out = bytearray(magic)
    out += struct.pack(
        "<II", version, len(payloads) if body_count is None else body_count)
    for payload in payloads:
        payload = bytes(payload)
        out += struct.pack("<I", len(payload))
        out += payload
    return bytes(out)


def export_step_gltf(step_path, target_gltf, tess_bin):
    """Run f3d-step-tess and export its bodies through the real GltfBuilder."""
    step_path = Path(step_path)
    target_gltf = Path(target_gltf)
    target_gltf.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="f3d_step_") as tmp:
        tmp = Path(tmp)
        out_bin = tmp / "mesh.bin"
        manifest = tmp / "manifest.tsv"
        manifest.write_text(f"{step_path}\t{out_bin}\n", encoding="utf-8")
        proc = subprocess.run(
            [str(tess_bin), "--batch", str(manifest), "0.1", "0.5", "--brep"],
            capture_output=True, text=True, check=False, timeout=60)
        if proc.returncode != 0:
            raise RuntimeError(proc.stderr or f"f3d-step-tess exited {proc.returncode}")
        bodies = read_tess_bin(out_bin, include_brep=True)
    builder = GltfBuilder()
    mesh_id = builder.add_mesh(
        [(verts, indices, None, circles, brep)
         for verts, indices, circles, brep in bodies])
    if mesh_id is None:
        raise RuntimeError(f"no geometry tessellated from {step_path}")
    root_id = builder.add_node(step_path.stem, mesh_id=mesh_id)
    builder.write(target_gltf, [root_id])
    return json.loads(target_gltf.read_text(encoding="utf-8"))


def write_planar_step(path, vertices, edges, faces):
    """Write a small STEP shell of planar z=0 faces for circle topology tests."""
    def num(value):
        return repr(float(value))

    entities = {}
    next_id = [100]

    def put(text):
        entity_id = next_id[0]
        next_id[0] += 1
        entities[entity_id] = text
        return entity_id

    vertex_ids = {}
    edge_ids = {}
    point_of = {}

    def vertex(name):
        if name not in vertex_ids:
            pid = put(f"CARTESIAN_POINT('',({num(vertices[name][0])},"
                      f"{num(vertices[name][1])},{num(vertices[name][2])}))")
            vertex_ids[name] = put(f"VERTEX_POINT('',#{pid})")
            point_of[name] = pid
        return vertex_ids[name]

    def edge(name):
        if name in edge_ids:
            return edge_ids[name]
        spec = edges[name]
        if spec[0] == "line":
            _, v1, v2 = spec
            id1, id2 = vertex(v1), vertex(v2)
            dx = vertices[v2][0] - vertices[v1][0]
            dy = vertices[v2][1] - vertices[v1][1]
            dz = vertices[v2][2] - vertices[v1][2]
            length = math.sqrt(dx * dx + dy * dy + dz * dz)
            direction = put(f"DIRECTION('',({num(dx / length)},"
                            f"{num(dy / length)},{num(dz / length)}))")
            vector = put(f"VECTOR('',#{direction},1.)")
            line = put(f"LINE('',#{point_of[v1]},#{vector})")
            curve = line
        else:
            _, v1, v2, cx, cy, radius, axis = spec
            id1, id2 = vertex(v1), vertex(v2)
            center = put(f"CARTESIAN_POINT('',({num(cx)},{num(cy)},0.))")
            zdir = put(f"DIRECTION('',(0.,0.,{num(axis)}))")
            xdir = put("DIRECTION('',(1.,0.,0.))")
            placement = put(f"AXIS2_PLACEMENT_3D('',#{center},#{zdir},#{xdir})")
            curve = put(f"CIRCLE('',#{placement},{num(radius)})")
        edge_ids[name] = put(f"EDGE_CURVE('',#{id1},#{id2},#{curve},.T.)")
        return edge_ids[name]

    face_ids = []
    for loop in faces:
        oriented = []
        for name, forward in loop:
            ori = ".T." if forward else ".F."
            oriented.append(put(f"ORIENTED_EDGE('',*,*,#{edge(name)},{ori})"))
        refs = ",".join(f"#{i}" for i in oriented)
        loop_id = put(f"EDGE_LOOP('',({refs}))")
        bound = put(f"FACE_OUTER_BOUND('',#{loop_id},.T.)")
        face_ids.append(put(f"ADVANCED_FACE('',(#{bound}),#16,.T.)"))

    face_refs = ",".join(f"#{i}" for i in face_ids)
    entities.update({
        1: "APPLICATION_PROTOCOL_DEFINITION('international standard',"
           "'automotive_design',2000,#2)",
        2: "APPLICATION_CONTEXT('core data for mechanical design processes')",
        3: "SHAPE_DEFINITION_REPRESENTATION(#4,#10)",
        4: "PRODUCT_DEFINITION_SHAPE('','',#5)",
        5: "PRODUCT_DEFINITION('design','',#6,#9)",
        6: "PRODUCT_DEFINITION_FORMATION('','',#7)",
        7: "PRODUCT('Open CASCADE STEP translator 7.9 1',"
           "'Open CASCADE STEP translator 7.9 1','',(#8))",
        8: "PRODUCT_CONTEXT('',#2,'mechanical')",
        9: "PRODUCT_DEFINITION_CONTEXT('part definition',#2,'design')",
        10: "MANIFOLD_SURFACE_SHAPE_REPRESENTATION('',(#11,#17),#90)",
        11: "AXIS2_PLACEMENT_3D('',#12,#13,#14)",
        12: "CARTESIAN_POINT('',(0.,0.,0.))",
        13: "DIRECTION('',(0.,0.,1.))",
        14: "DIRECTION('',(1.,0.,0.))",
        15: "AXIS2_PLACEMENT_3D('',#12,#13,#14)",
        16: "PLANE('',#15)",
        17: "SHELL_BASED_SURFACE_MODEL('',(#18))",
        18: f"OPEN_SHELL('',({face_refs}))",
        90: "( GEOMETRIC_REPRESENTATION_CONTEXT(3)"
            " GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#93))"
            " GLOBAL_UNIT_ASSIGNED_CONTEXT((#91,#92,#94))"
            " REPRESENTATION_CONTEXT('Context #1',"
            "'3D Context with UNIT and UNCERTAINTY') )",
        91: "( LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.) )",
        92: "( NAMED_UNIT(*) PLANE_ANGLE_UNIT() SI_UNIT($,.RADIAN.) )",
        93: "UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(1.E-07),#91,"
            "'distance_accuracy_value','confusion accuracy')",
        94: "( NAMED_UNIT(*) SI_UNIT($,.STERADIAN.) SOLID_ANGLE_UNIT() )",
    })
    body = "\n".join(f"#{i} = {text};" for i, text in sorted(entities.items()))
    path.write_text(
        "ISO-10303-21;\n"
        "HEADER;\n"
        "FILE_DESCRIPTION(('Open CASCADE Model'),'2;1');\n"
        "FILE_NAME('Open CASCADE Shape Model','2026-12-21T00:00:00',('Author'),"
        "('Open CASCADE'),'Open CASCADE STEP processor 7.9','Open CASCADE 7.9',"
        "'Unknown');\n"
        "FILE_SCHEMA(('AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }'));\n"
        "ENDSEC;\n"
        "DATA;\n"
        f"{body}\n"
        "ENDSEC;\n"
        "END-ISO-10303-21;\n",
        encoding="utf-8")


RECT_VERTICES = {
    "r0": (-6.0, -5.0, 0.0), "r1": (8.0, -5.0, 0.0),
    "r2": (8.0, 6.0, 0.0), "r3": (-6.0, 6.0, 0.0),
}
RECT_EDGES = {
    "bottom": ("line", "r0", "r1"), "right": ("line", "r1", "r2"),
    "top": ("line", "r2", "r3"), "left": ("line", "r3", "r0"),
}
RECT_FACE = [("bottom", True), ("right", True), ("top", True), ("left", True)]


class ConversionTests(unittest.TestCase):
    def test_display(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fixture.SLDPRT"
            make_fixture(path)
            vertices, indices = part_display_mesh(path)
            self.assertEqual(list(indices), [0, 1, 2, 1, 3, 2])
            self.assertAlmostEqual(max(vertices), 20, places=5)

            builder = GltfBuilder()
            builder.add_mesh([(vertices, indices, None)])
            self.assertEqual(builder.blob, struct.pack("<12f6I", *vertices, *indices))

    def test_progress(self):
        with patch.dict(os.environ, SWVIEW_PROGRESS="text"), redirect_stderr(io.StringIO()) as log:
            progress = AssemblyProgress()
            for i in range(101):
                progress("解码", i, 100)
            progress.close()
            self.assertEqual(len(log.getvalue().splitlines()), 11)
            self.assertIn("100/100", log.getvalue())
        with patch.dict(os.environ, SWVIEW_PROGRESS="0"), redirect_stderr(io.StringIO()) as log:
            AssemblyProgress()("解码", 2, 3)
            self.assertEqual(log.getvalue(), "")

    def test_dcl(self):
        # Mark Adler's blast example with overlapping back references.
        data = bytes.fromhex("00 04 82 24 25 8f 80 7f")
        self.assertEqual(dcl.decompress(data, 13), b"AIAIAIAIAIAIA")
        for invalid in (data[:-1], data + b"x", b"\x01\x03"):
            with self.assertRaises(ValueError):
                dcl.decompress(invalid, 13)
        with self.assertRaises(ValueError):
            dcl.decompress(data, 12)

    def test_section(self):
        prefix = bytes.fromhex("01000000 fffeff ff 0100 4100 0000 00000000")
        packed = zlib.compress(b"PS")
        section = SECTION_MAGIC + struct.pack("<II", 2, len(packed)) + packed + bytes(8)
        blob = prefix + struct.pack("<I", len(section)) + section
        self.assertEqual(_payload(blob), b"PS")
        for invalid in (blob[:-1], blob + bytes(1), b"\x02" + blob[1:], blob[:-1] + b"x"):
            with self.assertRaises(ValueError):
                _payload(invalid)

    def test_fixed_layout(self):
        # User field size, a variable-length STRING node, terminator.
        data = struct.pack(">IHIH3sHH", 0, 79, 3, 2, b"abc", 1, 1)
        base = builtin.base_schema()
        nodes, _ = parse_nodes(data, 0, base, fixed_layout=True)
        self.assertEqual(bytes(nodes[0].values["string"]), b"abc")
        for invalid in (data[:-1], data + b"x", data[:-1] + b"\x02"):
            with self.assertRaises(BinaryError):
                parse_nodes(invalid, 0, base, fixed_layout=True)

    def test_tess_old_format_and_no_circles(self):
        verts = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0]
        indices = [0, 1, 2]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "legacy.bin"
            path.write_bytes(tess_binary([(verts, indices)]))
            bodies = read_tess_bin(path)
            self.assertEqual(len(bodies), 1)
            body_verts, body_indices, circles = bodies[0]
            self.assertEqual(list(body_indices), indices)
            self.assertEqual(body_verts, [1.0, 3.0, -2.0, 4.0, 6.0, -5.0, 7.0, 9.0, -8.0])
            self.assertIsNone(circles)

            # An extension with empty counts still leaves the primitive unchanged.
            path.write_bytes(tess_binary([(verts, indices)], circle_extension([[]])))
            self.assertIsNone(read_tess_bin(path)[0][2])

            builder = GltfBuilder()
            builder.add_mesh([(body_verts, body_indices, None)])
            baseline = builder.meshes[0]["primitives"][0]
            builder = GltfBuilder()
            builder.add_mesh([(body_verts, body_indices, None, None)])
            self.assertEqual(builder.meshes[0]["primitives"][0], baseline)
            self.assertNotIn("extras", builder.meshes[0]["primitives"][0])
            self.assertEqual(builder.blob, struct.pack("<9f3I", *body_verts, *body_indices))

    def test_tess_multi_body_circles(self):
        bodies_in = [
            ([0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0], [0, 1, 2]),
            ([2.0, 0.0, 0.0, 3.0, 0.0, 0.0, 2.0, 1.0, 0.0], [0, 1, 2]),
        ]
        rows0 = [
            [1.0, 2.0, 3.0, 6.0, 2.0, 3.0, 1.0, 7.0, 3.0],
            [10.0, 20.0, 30.0, 10.0, 25.0, 30.0, 10.0, 20.0, 35.0],
        ]
        rows1 = [[-1.0, 0.0, 2.5, 4.0, 0.0, 2.5, -1.0, 5.0, 2.5]]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "multi.bin"
            path.write_bytes(tess_binary(bodies_in, circle_extension([rows0, rows1])))
            bodies = read_tess_bin(path)
            self.assertEqual(len(bodies), 2)
            self.assertEqual(len(bodies[0][2]), 2)
            self.assertEqual(len(bodies[1][2]), 1)
            expected0 = [1.0, 3.0, -2.0, 6.0, 3.0, -2.0, 1.0, 3.0, -7.0]
            expected1 = [-1.0, 2.5, 0.0, 4.0, 2.5, 0.0, -1.0, 2.5, -5.0]
            for got, want in zip(bodies[0][2][0], expected0):
                self.assertAlmostEqual(got, want, places=12)
            for got, want in zip(bodies[1][2][0], expected1):
                self.assertAlmostEqual(got, want, places=12)
            builder = GltfBuilder()
            mesh_id = builder.add_mesh([(v, i, None, c) for v, i, c in bodies])
            target = Path(tmp) / "multi.gltf"
            root_id = builder.add_node("multi", mesh_id=mesh_id)
            builder.write(target, [root_id])
            prims = json.loads(target.read_text(encoding="utf-8"))["meshes"][0]["primitives"]
            self.assertEqual(len(prims), 2)
            self.assertEqual(len(prims[0]["extras"]["f3dOcctCirclesV1"]), 2)
            self.assertEqual(len(prims[1]["extras"]["f3dOcctCirclesV1"][0]), 9)
            for got, want in zip(prims[1]["extras"]["f3dOcctCirclesV1"][0], expected1):
                self.assertAlmostEqual(got, want, places=12)

    def test_tess_corrupt_extension(self):
        bodies_in = [
            ([0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0], [0, 1, 2]),
            ([2.0, 0.0, 0.0, 3.0, 0.0, 0.0, 2.0, 1.0, 0.0], [0, 1, 2]),
        ]
        rows = [[1.0, 2.0, 3.0, 6.0, 2.0, 3.0, 1.0, 7.0, 3.0]]
        base = tess_binary(bodies_in)
        extension = circle_extension([rows, []])
        nan_extension = (
            TESS_CIRCLE_MAGIC + struct.pack("<II", 1, 2) + struct.pack("<II", 1, 0)
            + struct.pack("<9d", *([float("nan")] * 9)))
        cases = [
            base + extension[:-1],
            base + extension + b"x",
            base + extension[:10],
            base + b"BADMAGIC" + extension[8:],
            base + extension[:8] + struct.pack("<I", 2) + extension[12:],
            base + extension[:12] + struct.pack("<I", 3) + extension[16:],
            base + extension[:16] + struct.pack("<I", 0xFFFFFFFF) + extension[20:],
            base + nan_extension,
        ]
        with tempfile.TemporaryDirectory() as tmp:
            valid_path = Path(tmp) / "valid.bin"
            valid_path.write_bytes(base + extension)
            valid_bodies = read_tess_bin(valid_path)
            self.assertEqual(len(valid_bodies[0][2]), 1)
            self.assertIsNone(valid_bodies[1][2])
            for index, data in enumerate(cases):
                path = Path(tmp) / f"bad{index}.bin"
                path.write_bytes(data)
                bodies = read_tess_bin(path)
                self.assertEqual(len(bodies), 2)
                for got, expected in zip(bodies, valid_bodies):
                    self.assertEqual(got[0], expected[0])
                    self.assertEqual(got[1], expected[1])
                    self.assertIsNone(got[2])
                builder = GltfBuilder()
                builder.add_mesh([(v, i, None, c) for v, i, c in bodies])
                for prim in builder.meshes[0]["primitives"]:
                    self.assertNotIn("extras", prim)

    def test_pair_step_circles(self):
        tess_bin = find_tess_binary()
        if tess_bin is None:
            self.skipTest("f3d-step-tess build unavailable")
        if not PAIR_STEP.is_file():
            self.skipTest("pair.step fixture unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            out_bin = tmp / "pair.bin"
            proc = subprocess.run(
                [str(tess_bin), str(PAIR_STEP), str(out_bin)],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            bodies = read_tess_bin(out_bin)
            self.assertEqual(len(bodies), 2)

            axis_centers = []
            hole_centers_by_body = []
            for body_verts, body_indices, circles in bodies:
                self.assertTrue(body_verts and body_indices and circles)
                self.assertEqual(len(circles), 4)
                hole_centers = []
                small_radii = []
                for row in circles:
                    self.assertEqual(len(row), 9)
                    center = row[0:3]
                    u = row[3:6]
                    v = row[6:9]
                    du = [u[k] - center[k] for k in range(3)]
                    dv = [v[k] - center[k] for k in range(3)]
                    ru = math.sqrt(sum(x * x for x in du))
                    rv = math.sqrt(sum(x * x for x in dv))
                    self.assertGreater(ru, 0.0)
                    self.assertAlmostEqual(ru, rv, places=6)
                    self.assertLess(
                        abs(sum(a * b for a, b in zip(du, dv))), 1e-6 * ru * rv)
                    # The transformed cylinder axis must be glTF Y, not SW Z.
                    cross = [
                        du[1] * dv[2] - du[2] * dv[1],
                        du[2] * dv[0] - du[0] * dv[2],
                        du[0] * dv[1] - du[1] * dv[0],
                    ]
                    self.assertAlmostEqual(abs(cross[1]) / (ru * rv), 1.0, places=6)
                    self.assertLess(abs(cross[0]) / (ru * rv), 1e-6)
                    self.assertLess(abs(cross[2]) / (ru * rv), 1e-6)
                    # Radius vectors lie in the glTF XZ plane after Z-up -> Y-up.
                    self.assertLess(abs(du[1]), 1e-6 * ru)
                    self.assertLess(abs(dv[1]), 1e-6 * rv)
                    if abs(ru - 5.123456) < 1e-4:
                        small_radii.append(ru)
                        hole_centers.append(center)
                    else:
                        self.assertAlmostEqual(ru, 10.0, places=4)
                self.assertEqual(len(small_radii), 2)
                for radius in small_radii:
                    self.assertAlmostEqual(2.0 * radius, 10.246912, places=4)
                self.assertEqual(len(hole_centers), 2)
                axis_x = hole_centers[0][0]
                if abs(axis_x) < 12.0:
                    self.assertAlmostEqual(axis_x, 0.0, places=4)
                else:
                    self.assertAlmostEqual(axis_x, 24.0, places=4)
                axis_centers.append(axis_x)
                xs = body_verts[0::3]
                self.assertAlmostEqual(min(xs), axis_x - 10.0, delta=0.25)
                self.assertAlmostEqual(max(xs), axis_x + 10.0, delta=0.25)
                self.assertEqual(
                    sorted(round(center[1], 6) for center in hole_centers), [0.0, 4.0])
                for center in hole_centers:
                    self.assertAlmostEqual(center[0], axis_x, places=4)
                    self.assertAlmostEqual(center[2], 0.0, places=4)
                hole_centers_by_body.append(
                    {round(center[1], 6): center for center in hole_centers})

            self.assertAlmostEqual(sorted(axis_centers)[0], 0.0, places=4)
            self.assertAlmostEqual(sorted(axis_centers)[1], 24.0, places=4)
            center_distance = math.dist(
                hole_centers_by_body[0][4.0], hole_centers_by_body[1][4.0])
            self.assertAlmostEqual(center_distance, 24.0, places=4)

            target = tmp / "pair.gltf"
            scene = export_step_gltf(PAIR_STEP, target, tess_bin)
            prims = scene["meshes"][0]["primitives"]
            self.assertEqual(len(prims), 2)
            for prim, body in zip(prims, bodies):
                rows = prim.get("extras", {}).get("f3dOcctCirclesV1")
                self.assertIsNotNone(rows)
                self.assertEqual(len(rows), 4)
                for row in rows:
                    self.assertEqual(len(row), 9)
                self.assertEqual(rows, body[2])
            bounds = sorted(
                (accessor["min"][0], accessor["max"][0])
                for accessor in scene["accessors"] if accessor["type"] == "VEC3")
            self.assertEqual(len(bounds), 2)
            for got, want in zip(bounds, ((-10.0, 10.0), (14.0, 34.0))):
                self.assertAlmostEqual(got[0], want[0], delta=0.25)
                self.assertAlmostEqual(got[1], want[1], delta=0.25)

    def test_tess_segmented_circle(self):
        tess_bin = find_tess_binary()
        if tess_bin is None:
            self.skipTest("f3d-step-tess build unavailable")
        vertices = {
            **RECT_VERTICES,
            "a": (4.0, 3.0, 0.0), "b": (1.0, 3.0, 0.0),
            "s": (-1.25, 0.0, 0.0),
        }
        edges = {
            **RECT_EDGES,
            "upper": ("circle", "a", "b", 2.5, 3.0, 1.5, 1.0),
            "lower": ("circle", "b", "a", 2.5, 3.0, 1.5, 1.0),
            "single": ("circle", "s", "s", -2.0, 0.0, 0.75, 1.0),
        }
        faces = [
            RECT_FACE,
            [("upper", True), ("lower", True)],
            [("single", True)],
        ]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            step = tmp / "segmented.step"
            out_bin = tmp / "segmented.bin"
            write_planar_step(step, vertices, edges, faces)
            proc = subprocess.run(
                [str(tess_bin), str(step), str(out_bin)],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            bodies = read_tess_bin(out_bin)
            self.assertEqual(len(bodies), 1)
            body_verts, body_indices, circles = bodies[0]
            self.assertTrue(body_verts and body_indices and circles)
            # Two half arcs form one circle; the native single-edge circle appears once.
            self.assertEqual(len(circles), 2)
            found = []
            for row in circles:
                center = row[0:3]
                du = [row[3 + k] - center[k] for k in range(3)]
                dv = [row[6 + k] - center[k] for k in range(3)]
                ru = math.sqrt(sum(x * x for x in du))
                rv = math.sqrt(sum(x * x for x in dv))
                self.assertAlmostEqual(ru, rv, places=6)
                self.assertLess(abs(sum(x * y for x, y in zip(du, dv))), 1e-6 * ru * rv)
                found.append((round(ru, 6), tuple(round(x, 6) for x in center)))
            # read_tess_bin applies the OCCT Z-up -> glTF Y-up swizzle (x, z, -y).
            self.assertEqual(sorted(found), sorted([
                (0.75, (-2.0, 0.0, 0.0)),
                (1.5, (2.5, 0.0, -3.0)),
            ]))

    def test_tess_arc_rejections(self):
        tess_bin = find_tess_binary()
        if tess_bin is None:
            self.skipTest("f3d-step-tess build unavailable")
        cases = {
            "open-arc": (
                {"a": (1.0, 0.0, 0.0), "b": (0.0, -1.0, 0.0)},
                {"arc": ("circle", "a", "b", 0.0, 0.0, 1.0, 1.0)},
                [[("arc", True)]],
            ),
            "different-centers": (
                {"a": (1.0, 0.0, 0.0), "b": (-1.0, 0.0, 0.0)},
                {
                    "arc1": ("circle", "a", "b", 0.0, 0.0, 1.0, 1.0),
                    "arc2": ("circle", "b", "a", 0.0, 0.5,
                             math.hypot(1.0, 0.5), 1.0),
                },
                [[("arc1", True), ("arc2", True)]],
            ),
            "duplicate-half": (
                {"a": (1.0, 0.0, 0.0), "b": (-1.0, 0.0, 0.0)},
                {
                    "upper": ("circle", "a", "b", 0.0, 0.0, 1.0, 1.0),
                    "same-reversed": ("circle", "b", "a", 0.0, 0.0, 1.0, -1.0),
                },
                [[("upper", True), ("same-reversed", True)]],
            ),
            "repeated-edge": (
                {"a": (1.0, 0.0, 0.0), "b": (-1.0, 0.0, 0.0)},
                {"upper": ("circle", "a", "b", 0.0, 0.0, 1.0, 1.0)},
                [[("upper", True), ("upper", False)]],
            ),
            "line-in-wire": (
                {"a": (1.0, 0.0, 0.0), "b": (-1.0, 0.0, 0.0)},
                {
                    "upper": ("circle", "a", "b", 0.0, 0.0, 1.0, 1.0),
                    "chord": ("line", "b", "a"),
                },
                [[("upper", True), ("chord", True)]],
            ),
        }
        for name, (vertices, edges, faces) in cases.items():
            with self.subTest(case=name), tempfile.TemporaryDirectory() as tmp:
                tmp = Path(tmp)
                step = tmp / f"{name}.step"
                out_bin = tmp / f"{name}.bin"
                write_planar_step(
                    step, {**RECT_VERTICES, **vertices}, {**RECT_EDGES, **edges},
                    [RECT_FACE, *faces])
                proc = subprocess.run(
                    [str(tess_bin), str(step), str(out_bin)],
                    capture_output=True, text=True, check=False, timeout=60)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                bodies = read_tess_bin(out_bin)
                self.assertTrue(bodies and bodies[0][0] and bodies[0][1])
                rows = [row for body in bodies if body[2] for row in body[2]]
                self.assertEqual(rows, [])

    def test_tess_brep_sidecar(self):
        self.assertEqual(sw_convert._TESS_BREP_MAX_BODY_BYTES, 16 * 1024 * 1024)
        self.assertEqual(sw_convert._TESS_BREP_MAX_TOTAL_BYTES, 64 * 1024 * 1024)
        bodies_in = [
            ([0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0], [0, 1, 2]),
            ([2.0, 0.0, 0.0, 3.0, 0.0, 0.0, 2.0, 1.0, 0.0], [0, 1, 2]),
        ]
        rows0 = [[1.0, 2.0, 3.0, 6.0, 2.0, 3.0, 1.0, 7.0, 3.0]]
        payloads = [b"DBRep_DrawableShape\r\nbody-A\x00", b"DBRep_DrawableShape\nbody-B\x00"]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            bin_path = tmp / "part.bin"
            sidecar = tmp / "part.brep"
            bin_path.write_bytes(tess_binary(bodies_in, circle_extension([rows0, []])))
            sidecar.write_bytes(brep_sidecar(payloads))
            plain = read_tess_bin(bin_path)
            self.assertEqual(len(plain[0]), 3)
            bodies = read_tess_bin(bin_path, include_brep=True)
            self.assertEqual(len(bodies), 2)
            self.assertEqual(len(bodies[0]), 4)
            self.assertEqual(bodies[0][3], payloads[0])
            self.assertEqual(bodies[1][3], payloads[1])
            self.assertEqual(bodies[0][2], read_tess_bin(
                bin_path, brep_path=sidecar)[0][2])
            self.assertEqual(bodies[0][0], plain[0][0])
            self.assertEqual(bodies[0][1], plain[0][1])

            sidecar.write_bytes(brep_sidecar([b"", b"DBRep body-B"]))
            bodies = read_tess_bin(bin_path, include_brep=True)
            self.assertIsNone(bodies[0][3])
            self.assertEqual(bodies[1][3], b"DBRep body-B")

            valid = brep_sidecar(payloads)
            cases = [
                valid[:-1],
                valid + b"x",
                b"BADMAGIC" + valid[8:],
                valid[:8] + struct.pack("<I", 2) + valid[12:],
                valid[:12] + struct.pack("<I", 3) + valid[16:],
                valid[:16] + struct.pack("<I", 0xFFFFFFFF) + valid[20:],
                b"",
            ]
            for data in cases:
                sidecar.write_bytes(data)
                for body in read_tess_bin(bin_path, include_brep=True):
                    self.assertEqual(len(body), 4)
                    self.assertIsNone(body[3])
                    self.assertTrue(body[0] and body[1])

            with patch.object(sw_convert, "_TESS_BREP_MAX_BODY_BYTES", 8):
                sidecar.write_bytes(brep_sidecar([b"12345678", b"123456789"]))
                bodies = read_tess_bin(bin_path, include_brep=True)
                self.assertEqual(bodies[0][3], b"12345678")
                self.assertIsNone(bodies[1][3])

    def test_brep_gltf_builder(self):
        verts = [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0]
        indices = [0, 1, 2]
        circles = [[1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0]]
        body_a = b"DBRep_DrawableShape\nbody-A\x00"
        body_b = b"DBRep_DrawableShape\nbody-B\x00"
        builder = GltfBuilder()
        mesh_id = builder.add_mesh([
            (verts, indices, None, circles, body_a),
            (verts, indices, None, None, body_a),
            (verts, indices, None, circles, body_b),
        ])
        self.assertIsNotNone(mesh_id)
        prims = builder.meshes[0]["primitives"]
        self.assertEqual(len(prims), 3)
        self.assertEqual(len(builder.views), 8)
        view_a = prims[0]["extras"]["f3dOcctBrepV1"]
        self.assertIsInstance(view_a, int)
        self.assertEqual(prims[1]["extras"], {"f3dOcctBrepV1": view_a})
        view_b = prims[2]["extras"]["f3dOcctBrepV1"]
        self.assertIsInstance(view_b, int)
        self.assertNotEqual(view_a, view_b)
        self.assertEqual(prims[0]["extras"]["f3dOcctCirclesV1"], circles)
        self.assertEqual(prims[2]["extras"]["f3dOcctCirclesV1"], circles)
        for view_id, payload in ((view_a, body_a), (view_b, body_b)):
            view = builder.views[view_id]
            self.assertEqual(view["buffer"], 0)
            self.assertNotIn("target", view)
            self.assertEqual(view["byteOffset"] % 4, 0)
            self.assertEqual(view["byteLength"], len(payload))
            start = view["byteOffset"]
            self.assertEqual(bytes(builder.blob[start:start + view["byteLength"]]), payload)
        self.assertEqual(builder.blob.count(body_a), 1)
        self.assertEqual(builder.blob.count(body_b), 1)
        self.assertEqual(builder._brep_total, len(body_a) + len(body_b))
        self.assertGreater(builder.views[view_b]["byteOffset"], builder.views[view_a]["byteOffset"])
        self.assertEqual(builder.views[view_b]["byteOffset"] % 4, 0)

        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "out.gltf"
            root_id = builder.add_node("root", mesh_id=mesh_id)
            builder.write(target, [root_id])
            scene = json.loads(target.read_text(encoding="utf-8"))
            bin_data = target.with_suffix(".bin").read_bytes()
            json_prims = scene["meshes"][0]["primitives"]
            for prim in json_prims:
                self.assertIsInstance(prim["extras"]["f3dOcctBrepV1"], int)
            view = scene["bufferViews"][view_a]
            self.assertNotIn("target", view)
            self.assertEqual(
                bin_data[view["byteOffset"]:view["byteOffset"] + view["byteLength"]], body_a)

        with patch.object(sw_convert, "_TESS_BREP_MAX_BODY_BYTES", 8), \
                patch.object(sw_convert, "_TESS_BREP_MAX_TOTAL_BYTES", 12):
            limited = GltfBuilder()
            limited.add_mesh([
                (verts, indices, None, circles, b"123456789"),
                (verts, indices, None, None, b"12345678"),
                (verts, indices, None, None, b"12345678"),
                (verts, indices, None, None, b"12345"),
                (verts, indices, None, None, b"1234"),
                (verts, indices, None, None, b""),
            ])
            lim_prims = limited.meshes[0]["primitives"]
            self.assertEqual(lim_prims[0]["extras"], {"f3dOcctCirclesV1": circles})
            first_view = lim_prims[1]["extras"]["f3dOcctBrepV1"]
            self.assertEqual(lim_prims[2]["extras"], {"f3dOcctBrepV1": first_view})
            self.assertNotIn("extras", lim_prims[3])
            second_view = lim_prims[4]["extras"]["f3dOcctBrepV1"]
            self.assertNotEqual(first_view, second_view)
            self.assertNotIn("extras", lim_prims[5])
            self.assertEqual(limited._brep_total, 12)
            self.assertEqual(len(limited._brep_views), 2)

    def test_brep_pipeline_policy_and_propagation(self):
        verts = [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0]
        indices = [0, 1, 2]
        circle_row = [1.0, 2.0, 3.0, 6.0, 2.0, 3.0, 1.0, 7.0, 3.0]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            tess_bin = tmp / "f3d-step-tess"
            tess_bin.write_bytes(b"dummy")

            def fake_load_model(path, configuration=None):
                stem = Path(path).stem
                if stem == "fail":
                    raise ValueError("broken part")
                report = SimpleNamespace(
                    skipped_bodies=1 if stem == "partial" else 0,
                    refusals=(lambda: "surfaces: bad") if stem == "refusal" else (lambda: ""),
                )
                return SimpleNamespace(
                    from_local_body=stem == "local", tag=stem, report=report)

            def fake_write_step(model, path, *, name="part"):
                Path(path).write_text(model.tag, encoding="utf-8")
                return model.report

            def fake_run(cmd, **kwargs):
                manifest = Path(cmd[2])
                for line in manifest.read_text(encoding="utf-8").splitlines():
                    step_path, out_path = line.split("\t")
                    stem = Path(step_path).read_text(encoding="utf-8").strip()
                    out_path = Path(out_path)
                    out_path.write_bytes(tess_binary(
                        [(verts, indices)], circle_extension([[circle_row]])))
                    if stem != "nosidecar":
                        out_path.with_suffix(".brep").write_bytes(
                            brep_sidecar([f"DBRep {stem}".encode("ascii")]))
                return SimpleNamespace(returncode=0, stderr="", stdout="")

            requests = [
                ("complete", tmp / "complete.SLDPRT", ""),
                ("local", tmp / "local.SLDPRT", ""),
                ("partial", tmp / "partial.SLDPRT", ""),
                ("refusal", tmp / "refusal.SLDPRT", ""),
                ("nosidecar", tmp / "nosidecar.SLDPRT", ""),
                ("fail", tmp / "fail.SLDPRT", ""),
            ]
            with patch.object(sw_convert, "load_model", side_effect=fake_load_model), \
                    patch.object(sw_convert, "write_step", side_effect=fake_write_step), \
                    patch.object(sw_convert.subprocess, "run", side_effect=fake_run), \
                    redirect_stderr(io.StringIO()):
                results = sw_convert.tessellate_parts_brep(requests, tess_bin)
            self.assertEqual(
                set(results), {"complete", "local", "partial", "refusal", "nosidecar"})
            expected_circles = [[1.0, 3.0, -2.0, 6.0, 3.0, -2.0, 1.0, 3.0, -7.0]]
            expected_verts = [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, -1.0]
            complete = results["complete"][0]
            self.assertEqual(len(complete), 4)
            self.assertEqual(complete[0], expected_verts)
            self.assertEqual(complete[1], [0, 1, 2])
            self.assertEqual(complete[2], expected_circles)
            self.assertEqual(complete[3], b"DBRep complete")
            for key in ("local", "partial", "refusal"):
                body = results[key][0]
                self.assertEqual(len(body), 3, key)
                self.assertEqual(body[0], expected_verts, key)
                self.assertEqual(body[1], [0, 1, 2], key)
                self.assertEqual(body[2], expected_circles, key)
            body = results["nosidecar"][0]
            self.assertEqual(len(body), 4)
            self.assertEqual(body[0], expected_verts)
            self.assertEqual(body[1], [0, 1, 2])
            self.assertEqual(body[2], expected_circles)
            self.assertIsNone(body[3])

            body_with_brep = [(verts, indices, [circle_row], b"DBRep part")]
            source = tmp / "part.SLDPRT"
            source.write_bytes(b"")
            target = tmp / "part.gltf"
            with patch.object(sw_convert, "tessellate_parts_brep",
                              return_value={"main": body_with_brep}), \
                    redirect_stderr(io.StringIO()):
                sw_convert.convert_part(
                    source, target, mode="brep", use_appearance=False, tess_bin="dummy")
            scene = json.loads(target.read_text(encoding="utf-8"))
            prim = scene["meshes"][0]["primitives"][0]
            self.assertIsInstance(prim["extras"]["f3dOcctBrepV1"], int)
            self.assertEqual(prim["extras"]["f3dOcctCirclesV1"], [circle_row])
            view = scene["bufferViews"][prim["extras"]["f3dOcctBrepV1"]]
            self.assertNotIn("target", view)
            bin_data = target.with_suffix(".bin").read_bytes()
            self.assertEqual(
                bin_data[view["byteOffset"]:view["byteOffset"] + view["byteLength"]],
                b"DBRep part")

            display_target = tmp / "display.gltf"
            with patch.object(sw_convert, "part_display_mesh",
                              return_value=(verts, indices)), \
                    patch.object(sw_convert, "tessellate_parts_brep",
                                 side_effect=AssertionError("display mesh must not use B-Rep")), \
                    redirect_stderr(io.StringIO()):
                sw_convert.convert_part(
                    source, display_target, mode="auto", use_appearance=False, tess_bin="")
            display_scene = json.loads(display_target.read_text(encoding="utf-8"))
            display_prim = display_scene["meshes"][0]["primitives"][0]
            self.assertNotIn("extras", display_prim)
            self.assertEqual(len(display_scene["bufferViews"]), 2)

            node = SimpleNamespace(
                name="Leaf", children=[], cache_source=None, cache_occurrence=None,
                part_key=("part.sldprt",), configuration="")
            assembly_target = tmp / "assembly.gltf"
            with patch.object(sw_convert, "read_occurrences", return_value=[node]), \
                    patch.object(sw_convert, "resolve_global_poses",
                                 return_value={"Leaf": sw_convert.MAT_IDENTITY}), \
                    patch.object(sw_convert, "named_leaves",
                                 return_value=[("Leaf", (node, None))]), \
                    patch.object(sw_convert, "index_part_files",
                                 return_value={"part.sldprt": [source]}), \
                    patch.object(sw_convert, "part_display_mesh",
                                 return_value=None), \
                    patch.object(sw_convert, "tessellate_parts_brep",
                                 return_value={node.part_key: body_with_brep}), \
                    patch.object(sw_convert, "emit_assembly_bom",
                                 return_value=None), \
                    redirect_stderr(io.StringIO()):
                sw_convert._convert_assembly(
                    source, assembly_target, "brep", False, "dummy",
                    lambda *args, **kwargs: None)
            assembly_scene = json.loads(assembly_target.read_text(encoding="utf-8"))
            assembly_prim = assembly_scene["meshes"][0]["primitives"][0]
            self.assertIsInstance(assembly_prim["extras"]["f3dOcctBrepV1"], int)
            self.assertEqual(assembly_prim["extras"]["f3dOcctCirclesV1"], [circle_row])
            assembly_view = assembly_scene["bufferViews"][
                assembly_prim["extras"]["f3dOcctBrepV1"]]
            self.assertNotIn("target", assembly_view)
            assembly_bin = assembly_target.with_suffix(".bin").read_bytes()
            self.assertEqual(
                assembly_bin[assembly_view["byteOffset"]:
                             assembly_view["byteOffset"] + assembly_view["byteLength"]],
                b"DBRep part")

            solid_key = ("solid.sldprt", "")
            display_key = ("display.sldprt", "")
            solid_node = SimpleNamespace(
                name="Solid", children=[], cache_source=None, cache_occurrence=None,
                part_key=solid_key, configuration="")
            display_node = SimpleNamespace(
                name="Display", children=[], cache_source=None, cache_occurrence=None,
                part_key=display_key, configuration="")
            solid_pose = (
                (1.0, 0.0, 0.0, 10.0),
                (0.0, 1.0, 0.0, -20.0),
                (0.0, 0.0, 1.0, 30.0),
                (0.0, 0.0, 0.0, 1.0),
            )
            display_pose = (
                (0.0, -1.0, 0.0, 5.0),
                (1.0, 0.0, 0.0, 0.0),
                (0.0, 0.0, 1.0, -7.0),
                (0.0, 0.0, 0.0, 1.0),
            )
            fallback_target = tmp / "assembly-fallback.gltf"
            with patch.object(sw_convert, "read_occurrences",
                              return_value=[solid_node, display_node]), \
                    patch.object(sw_convert, "resolve_global_poses",
                                 return_value={"Solid": solid_pose,
                                               "Display": display_pose}), \
                    patch.object(sw_convert, "named_leaves",
                                 return_value=[("Solid", (solid_node, None)),
                                               ("Display", (display_node, None))]), \
                    patch.object(sw_convert, "index_part_files",
                                 return_value={"solid.sldprt": [source],
                                               "display.sldprt": [source]}), \
                    patch.object(sw_convert, "part_display_mesh",
                                 return_value=None), \
                    patch.object(sw_convert, "tessellate_parts_brep",
                                 return_value={solid_key: body_with_brep}), \
                    patch.object(sw_convert, "extract_container_meshes",
                                 return_value=({"Display": 0}, [(verts, indices)])), \
                    patch.object(sw_convert, "emit_assembly_bom",
                                 return_value=None), \
                    redirect_stderr(io.StringIO()):
                sw_convert._convert_assembly(
                    source, fallback_target, "brep", False, "dummy",
                    lambda *args, **kwargs: None)
            fallback_scene = json.loads(fallback_target.read_text(encoding="utf-8"))
            instance_nodes = {
                item["name"]: item
                for item in fallback_scene["nodes"] if "mesh" in item
            }
            self.assertEqual(set(instance_nodes), {"Solid", "Display"})
            solid_instance = instance_nodes["Solid"]
            display_instance = instance_nodes["Display"]
            self.assertEqual(solid_instance["matrix"],
                             sw_convert.mat_to_gltf_col_major(solid_pose))
            self.assertEqual(display_instance["matrix"],
                             sw_convert.mat_to_gltf_col_major(display_pose))
            solid_prim = fallback_scene[
                "meshes"][solid_instance["mesh"]]["primitives"][0]
            self.assertIsInstance(solid_prim["extras"]["f3dOcctBrepV1"], int)
            display_prim = fallback_scene[
                "meshes"][display_instance["mesh"]]["primitives"][0]
            self.assertNotIn("f3dOcctBrepV1", display_prim.get("extras", {}))

            misaligned_node = SimpleNamespace(
                name="Misaligned", children=[], cache_source=None,
                cache_occurrence=None, part_key=("misaligned.sldprt", ""),
                configuration="")
            aligned_node = SimpleNamespace(
                name="Aligned", children=[], cache_source=None,
                cache_occurrence=None, part_key=("aligned.sldprt", ""),
                configuration="")
            offset_verts = [
                verts[0] + 5.0, verts[1], verts[2],
                verts[3] + 5.0, verts[4], verts[5],
                verts[6] + 5.0, verts[7], verts[8],
            ]
            mismatch_target = tmp / "assembly-mismatch.gltf"
            mismatch_stderr = io.StringIO()
            with patch.object(sw_convert, "read_occurrences",
                              return_value=[misaligned_node, aligned_node]), \
                    patch.object(sw_convert, "resolve_global_poses",
                                 return_value={
                                     "Misaligned": sw_convert.MAT_IDENTITY,
                                     "Aligned": sw_convert.MAT_IDENTITY}), \
                    patch.object(sw_convert, "named_leaves",
                                 return_value=[
                                     ("Misaligned", (misaligned_node, None)),
                                     ("Aligned", (aligned_node, None))]), \
                    patch.object(sw_convert, "index_part_files",
                                 return_value={
                                     "misaligned.sldprt": [source],
                                     "aligned.sldprt": [source]}), \
                    patch.object(sw_convert, "part_display_mesh",
                                 return_value=(verts, indices)), \
                    patch.object(sw_convert, "tessellate_parts_brep",
                                 return_value={
                                     misaligned_node.part_key: [
                                         (offset_verts, indices, [circle_row], b"DBRep offset")],
                                     aligned_node.part_key: body_with_brep}), \
                    patch.object(sw_convert, "emit_assembly_bom",
                                 return_value=None), \
                    redirect_stderr(mismatch_stderr):
                sw_convert._convert_assembly(
                    source, mismatch_target, "brep", False, "dummy",
                    lambda *args, **kwargs: None)
            mismatch_scene = json.loads(mismatch_target.read_text(encoding="utf-8"))
            mismatch_nodes = {
                item["name"]: item
                for item in mismatch_scene["nodes"] if "mesh" in item
            }
            self.assertEqual(set(mismatch_nodes), {"Misaligned", "Aligned"})
            misaligned_prim = mismatch_scene[
                "meshes"][mismatch_nodes["Misaligned"]["mesh"]]["primitives"][0]
            aligned_prim = mismatch_scene[
                "meshes"][mismatch_nodes["Aligned"]["mesh"]]["primitives"][0]
            self.assertNotIn("f3dOcctBrepV1", misaligned_prim.get("extras", {}))
            self.assertIsInstance(aligned_prim["extras"]["f3dOcctBrepV1"], int)
            self.assertIn("偏差超过 1.0mm", mismatch_stderr.getvalue())
            self.assertIn("1 个实例", mismatch_stderr.getvalue())

    def test_tess_brep_binary(self):
        tess_bin = find_tess_binary()
        if tess_bin is None:
            self.skipTest("f3d-step-tess build unavailable")
        if not PAIR_STEP.is_file():
            self.skipTest("pair.step fixture unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            out_bin = tmp / "pair.bin"
            proc = subprocess.run(
                [str(tess_bin), str(PAIR_STEP), str(out_bin)],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertFalse(out_bin.with_suffix(".brep").exists())
            for body in read_tess_bin(out_bin, include_brep=True):
                self.assertTrue(body[0] and body[1] and body[2])
                self.assertIsNone(body[3])

            manifest = tmp / "manifest.tsv"
            batch_bin = tmp / "batch.bin"
            manifest.write_text(f"{PAIR_STEP}\t{batch_bin}\n", encoding="utf-8")
            proc = subprocess.run(
                [str(tess_bin), "--batch", str(manifest)],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertFalse(batch_bin.with_suffix(".brep").exists())

            proc = subprocess.run(
                [str(tess_bin), "--batch", str(manifest), "0.1", "0.5", "--brep"],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            sidecar = batch_bin.with_suffix(".brep")
            self.assertTrue(sidecar.is_file())
            raw = sidecar.read_bytes()
            self.assertEqual(raw[:8], TESS_BREP_MAGIC)
            version, count = struct.unpack_from("<II", raw, 8)
            self.assertEqual((version, count), (1, 2))
            payloads = []
            offset = 16
            for _ in range(count):
                (size,) = struct.unpack_from("<I", raw, offset)
                offset += 4
                payloads.append(raw[offset:offset + size])
                offset += size
            self.assertEqual(offset, len(raw))
            for payload in payloads:
                self.assertIn(b"CASCADE Topology", payload[:100])
            batch_bodies = read_tess_bin(batch_bin, include_brep=True)
            self.assertEqual(len(batch_bodies), 2)
            for body, payload in zip(batch_bodies, payloads):
                self.assertTrue(body[0] and body[1] and body[2])
                self.assertEqual(body[3], payload)

            existing = b"pre-existing sidecar"
            sidecar.write_bytes(existing)
            proc = subprocess.run(
                [str(tess_bin), "--batch", str(manifest), "0.1", "0.5", "--brep"],
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(sidecar.read_bytes(), existing)

            target = tmp / "pair.gltf"
            scene = export_step_gltf(PAIR_STEP, target, tess_bin)
            bin_data = target.with_suffix(".bin").read_bytes()
            prims = scene["meshes"][0]["primitives"]
            self.assertEqual(len(prims), 2)
            for prim, payload in zip(prims, payloads):
                self.assertIn("f3dOcctCirclesV1", prim["extras"])
                view_id = prim["extras"]["f3dOcctBrepV1"]
                self.assertIsInstance(view_id, int)
                view = scene["bufferViews"][view_id]
                self.assertNotIn("target", view)
                self.assertEqual(view["byteOffset"] % 4, 0)
                self.assertEqual(
                    bin_data[view["byteOffset"]:view["byteOffset"] + view["byteLength"]],
                    payload)

    def test_local_samples(self):
        fixtures = ROOT / "validation/ubuntu-packages"
        if not fixtures.exists():
            self.skipTest("local CAD samples unavailable")
        for folder, faces in (("ole", 440), ("sw-model", 109)):
            with self.subTest(folder=folder), tempfile.TemporaryDirectory() as tmp:
                source = fixtures / folder / "fixture.SLDPRT"
                model = load_model(source)
                self.assertTrue(model.from_local_body)
                self.assertEqual(len(model.of_type("FACE")), faces)
                report = write_step(model, Path(tmp) / "part.step")
                self.assertFalse(report.refusals())
                self.assertEqual((report.bodies, report.faces, report.skipped_bodies), (1, faces, 0))
                target = Path(tmp) / "sw.gltf"
                subprocess.run([sys.executable, "-B", str(HELPERS / "sw_convert.py"), str(source),
                                str(target), "--mode=auto", "--tess",
                                str(ROOT / "payload/opt/f3d-clip/bin/f3d-step-tess")],
                               check=True, timeout=60)
                scene = json.loads(target.read_text())
                self.assertEqual(len(scene["meshes"]), 1)
                self.assertEqual(scene["buffers"][0]["byteLength"], target.with_suffix(".bin").stat().st_size)
                self.assertGreaterEqual(scene["accessors"][1]["count"], faces * 3)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--fixture", type=Path,
        help="Write synthetic SLDPRT file, or pair STEP glTF when path ends with .gltf")
    args = parser.parse_args()
    if args.fixture:
        if args.fixture.suffix.casefold() == ".gltf":
            tess_bin = find_tess_binary()
            if tess_bin is None:
                raise SystemExit("f3d-step-tess build unavailable")
            export_step_gltf(PAIR_STEP, args.fixture, tess_bin)
        else:
            make_fixture(args.fixture)
    unittest.main(argv=[sys.argv[0]])
