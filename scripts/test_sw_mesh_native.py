"""Compare the optional native display-mesh decoder with the pure-Python path."""
import os
from pathlib import Path
import random
import struct
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
HELPERS = ROOT / "payload/usr/share/f3d-clip"
sys.path.insert(0, str(HELPERS))

import sw_convert


class FakeTable:
    def __init__(self, offset, count, lengths):
        self.descriptors = [None, (offset, count)]
        self.lengths = list(lengths)


def build_case(specs, *, prefix=b"pre", tail=b"tail"):
    """specs: iterable of (vertices, lengths, gap_bytes_before_table)."""
    data = bytearray(prefix)
    tables = []
    for vertices, lengths, gap in specs:
        if gap:
            data.extend(gap)
        offset = len(data)
        for vertex in vertices:
            data.extend(struct.pack("<3f", *vertex))
        tables.append(FakeTable(offset, len(vertices), lengths))
    data.extend(tail)
    return bytes(data), tables


def result_snapshot(value):
    if value is None:
        return None
    vertices, indices = value
    return (
        vertices.typecode,
        vertices.tobytes(),
        indices.typecode,
        indices.tobytes(),
    )


class MeshTestBase(unittest.TestCase):
    def assertSameResult(self, expected, actual, message=None):
        self.assertEqual(result_snapshot(expected), result_snapshot(actual), message)

    def assertMatchesReference(self, data, tables, *, native=True, force_python=False):
        try:
            expected = sw_convert._tables_to_indexed_mesh_python(data, tables)
            expected_error = None
        except Exception as error:  # noqa: BLE001 - compare exceptional behavior too
            expected = None
            expected_error = type(error)
        env = {"SWVIEW_NATIVE_MESH": "0"} if force_python else {"SWVIEW_NATIVE_MESH": "1"}
        with patch.dict(os.environ, env, clear=False):
            if expected_error is not None:
                with self.assertRaises(expected_error):
                    sw_convert.tables_to_indexed_mesh(data, tables)
            else:
                actual = sw_convert.tables_to_indexed_mesh(data, tables)
                self.assertSameResult(expected, actual)
            if native:
                runtime = sw_convert._native_mesh_runtime()
                if runtime is not None:
                    direct = sw_convert._tables_to_indexed_mesh_native(runtime, data, tables)
                    if direct is not sw_convert._NATIVE_MESH_FALLBACK:
                        self.assertSameResult(expected, direct)
                    else:
                        self.assertIsNone(expected_error)
        return expected


class FallbackTests(MeshTestBase):
    def test_disable_switch_uses_reference(self):
        data, tables = build_case([
            ([(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (1.0, 1.0, 0.0)],
             [4], b""),
            ([(2.0, 3.0, 4.0), (5.0, 6.0, 7.0), (8.0, 9.0, 10.0)], [3], b"\x01\x02\x03"),
        ])
        with patch.dict(os.environ, {"SWVIEW_NATIVE_MESH": "0"}, clear=False):
            self.assertFalse(sw_convert.native_mesh_enabled())
            self.assertMatchesReference(data, tables, native=False, force_python=True)

    def test_short_strips_and_odd_even_winding(self):
        vertices = [(float(i), -float(i), 0.5 * i) for i in range(12)]
        data, tables = build_case([
            (vertices, [3, 4, 5, 6, 1, 2, -3, 0, 40], b""),
            ([], [99, -7], b"xyz"),
            (vertices[:5], [2, 3], b"gap"),
        ])
        expected = self.assertMatchesReference(data, tables, native=False, force_python=True)
        self.assertIsNotNone(expected)
        indices = list(expected[1])
        # A length-3 strip at cursor 2 of the third table (base 12) after an invalid length-2 strip.
        self.assertIn([14, 15, 16], [indices[i:i + 3] for i in range(0, len(indices), 3)])

    def test_nonfinite_returns_none_in_python_fallback(self):
        for bad in (float("nan"), float("inf"), float("-inf")):
            with self.subTest(bad=bad):
                data, tables = build_case([
                    ([(0.0, 0.0, 0.0), (1.0, 2.0, bad), (0.0, 1.0, 0.0)], [3], b""),
                ])
                expected = self.assertMatchesReference(
                    data, tables, native=True, force_python=True)
                self.assertIsNone(expected)

    def test_seven_vertex_two_strip_regression(self):
        vertices = [(float(i), float(i) + 0.25, -float(i)) for i in range(7)]
        data, tables = build_case([(vertices, [4, 3], b"")])
        expected_vertices = [
            value for x, y, z in vertices for value in (1000.0 * x, 1000.0 * z, -1000.0 * y)
        ]
        expected_indices = [0, 1, 2, 1, 3, 2, 4, 5, 6]
        python_result = sw_convert._tables_to_indexed_mesh_python(data, tables)
        self.assertEqual(list(python_result[0]), expected_vertices)
        self.assertEqual(list(python_result[1]), expected_indices)
        for force_python in (True, False):
            with self.subTest(force_python=force_python):
                env = {"SWVIEW_NATIVE_MESH": "0" if force_python else "1"}
                with patch.dict(os.environ, env, clear=False):
                    result = sw_convert.tables_to_indexed_mesh(data, tables)
                self.assertEqual(list(result[0]), expected_vertices)
                self.assertEqual(list(result[1]), expected_indices)
        self.assertMatchesReference(data, tables, native=True)

    def test_missing_ctypes_falls_back_to_python(self):
        data, tables = build_case([
            ([(float(i), float(i) + 1.0, -float(i)) for i in range(7)], [4, 3], b""),
        ])
        expected = sw_convert._tables_to_indexed_mesh_python(data, tables)
        saved_state = sw_convert._NATIVE_MESH_STATE
        sw_convert._NATIVE_MESH_STATE = None
        try:
            with patch.dict(os.environ, {"SWVIEW_NATIVE_MESH": "1"}, clear=False), \
                    patch.dict(sys.modules, {"ctypes": None}):
                self.assertFalse(sw_convert.native_mesh_enabled())
                with patch.object(
                    sw_convert,
                    "_tables_to_indexed_mesh_native",
                    side_effect=AssertionError("native path must not run without ctypes"),
                ):
                    actual = sw_convert.tables_to_indexed_mesh(data, tables)
                self.assertSameResult(expected, actual)
        finally:
            sw_convert._NATIVE_MESH_STATE = saved_state


class NativeTests(MeshTestBase):
    def setUp(self):
        with patch.dict(os.environ, {"SWVIEW_NATIVE_MESH": "1"}, clear=False):
            runtime = sw_convert._native_mesh_runtime()
        if runtime is None:
            self.skipTest("native display-mesh helper is not built for this tree")
        self.runtime = runtime

    def test_native_is_enabled_and_used(self):
        data, tables = build_case([
            ([(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)], [3], b""),
        ])
        expected = sw_convert._tables_to_indexed_mesh_python(data, tables)
        with patch.dict(os.environ, {"SWVIEW_NATIVE_MESH": "1"}, clear=False):
            self.assertTrue(sw_convert.native_mesh_enabled())
            with patch.object(
                sw_convert,
                "_tables_to_indexed_mesh_python",
                side_effect=AssertionError("pure Python path must not be used"),
            ):
                actual = sw_convert.tables_to_indexed_mesh(data, tables)
            self.assertSameResult(expected, actual)
        with patch.dict(os.environ, {"SWVIEW_NATIVE_MESH": "0"}, clear=False):
            self.assertFalse(sw_convert.native_mesh_enabled())
            actual = sw_convert.tables_to_indexed_mesh(data, tables)
            self.assertSameResult(expected, actual)

    def test_non_contiguous_tables_and_unaligned_offsets(self):
        specs = [
            ([(1.0, 2.0, 3.0), (-4.0, 5.0, -6.0), (0.0, -0.0, 0.0), (7.0, 8.0, 9.0)],
             [4], b""),
            ([], [3], b"\x01"),
            ([(10.0, 11.0, 12.0), (13.0, 14.0, 15.0), (16.0, 17.0, 18.0)],
             [3], b"\x02\x03\x04"),
            ([(3.0e38, -3.0e38, 1.0e-44), (0.0, 0.0, -0.0), (2.0, 2.0, 2.0)],
             [3], b"\x05\x06"),
        ]
        data, tables = build_case(specs)
        self.assertMatchesReference(data, tables, native=True)
        self.assertMatchesReference(data, tables, native=False, force_python=True)

    def test_random_multiple_tables(self):
        rng = random.Random(20261221)
        special = [0.0, -0.0, 1.0e-44, 3.4e38, -3.4e38, 1.0e-20, -123.5]
        for case_index in range(60):
            specs = []
            for _ in range(rng.randint(1, 5)):
                count = rng.choice([0, 1, 2, 3, rng.randint(3, 50)])
                vertices = []
                for _ in range(count):
                    if rng.random() < 0.2:
                        vertices.append(tuple(rng.choice(special) for _ in range(3)))
                    else:
                        vertices.append(tuple(
                            rng.uniform(-1e4, 1e4) for _ in range(3)))
                lengths = []
                for _ in range(rng.randint(0, 8)):
                    choices = [1, 2, 0, -1, -5, rng.randint(3, 9), count + 3]
                    lengths.append(rng.choice(choices))
                if count and rng.random() < 0.7:
                    lengths.insert(0, count)
                gap = bytes(rng.randrange(0, 4) for _ in range(rng.randint(0, 5)))
                specs.append((vertices, lengths, gap))
            data, tables = build_case(specs)
            with self.subTest(case=case_index):
                expected = self.assertMatchesReference(data, tables, native=True)
                self.assertSameResult(
                    expected,
                    sw_convert._tables_to_indexed_mesh_python(data, tables),
                )

    def test_nonfinite_is_rejected_by_native(self):
        for bad in (float("nan"), float("inf"), float("-inf")):
            with self.subTest(bad=bad):
                data, tables = build_case([
                    ([(0.0, 0.0, 0.0), (1.0, 2.0, 3.0), (4.0, bad, 6.0)], [3], b""),
                ])
                direct = sw_convert._tables_to_indexed_mesh_native(
                    self.runtime, data, tables)
                self.assertIsNone(direct)
                self.assertMatchesReference(data, tables, native=True)

    def test_malformed_offsets_fall_back_without_allocation(self):
        cases = [
            # offset past end
            (b"\x00" * 24, [FakeTable(100, 1, [3])]),
            # truncated vertex array
            (b"\x00" * 24, [FakeTable(0, 3, [3])]),
            # huge declared count
            (b"\x00" * 12, [FakeTable(0, 1 << 40, [3])]),
            # count beyond uint64
            (b"\x00" * 12, [FakeTable(0, 1 << 64, [3])]),
            # truncated slice length not multiple of 12 raises struct.error
            (b"\x00" * 13, [FakeTable(0, 2, [3])]),
            # negative offset exercises the Python slice quirks
            (b"\x00" * 48, [FakeTable(-12, 1, [3])]),
        ]
        for data, tables in cases:
            with self.subTest(data_len=len(data), offset=tables[0].descriptors[1][0],
                              count=tables[0].descriptors[1][1]):
                direct = sw_convert._tables_to_indexed_mesh_native(
                    self.runtime, data, tables)
                self.assertIs(direct, sw_convert._NATIVE_MESH_FALLBACK)
                self.assertMatchesReference(data, tables, native=False)

    def test_negative_and_huge_lengths(self):
        vertices = [(float(i), float(i + 1), float(i + 2)) for i in range(4)]
        for lengths in ([-4, 3], [3, 1 << 70], [1 << 63]):
            with self.subTest(lengths=lengths):
                data, tables = build_case([(vertices, lengths, b"")])
                self.assertMatchesReference(data, tables, native=True)

    def test_count_zero_table_is_ignored(self):
        data, tables = build_case([
            ([], [3, -1], b""),
            ([(1.0, 2.0, 3.0), (4.0, 5.0, 6.0), (7.0, 8.0, 9.0)], [3], b""),
            ([], [5], b"\x00"),
        ])
        expected = self.assertMatchesReference(data, tables, native=True)
        self.assertEqual(list(expected[1]), [0, 1, 2])


if __name__ == "__main__":
    unittest.main()
