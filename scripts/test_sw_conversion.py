"""Generate a synthetic display stream for package tests and check OLE conversion."""
import argparse
from contextlib import redirect_stderr
import io
import os
from unittest.mock import patch
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
HELPERS = ROOT / "payload/usr/share/f3d-clip"
sys.path.insert(0, str(HELPERS))

from opensw_vendor.sldprt import builtin, dcl
from opensw_vendor.sldprt.xt.binary import BinaryError, parse_nodes
from opensw_vendor.sldprt.container import SECTION_MAGIC
from opensw_vendor.sldprt.load import load_model
from opensw_vendor.sldprt.local_body import _payload
from opensw_vendor.sldprt.step import write_step
from sw_convert import GltfBuilder, part_display_mesh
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
    parser.add_argument("--fixture", type=Path)
    args = parser.parse_args()
    if args.fixture:
        make_fixture(args.fixture)
    unittest.main(argv=[sys.argv[0]])
