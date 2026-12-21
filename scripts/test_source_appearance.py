#!/usr/bin/env python3
"""Run source-appearance binding regressions without a FreeCAD GUI."""

from collections import Counter
import importlib.util
import os
from pathlib import Path
import types
import unittest
from unittest import mock

MODULE = Path(__file__).resolve().parents[1] / "payload/usr/share/f3d-clip/sw_appearance.py"
SPEC = importlib.util.spec_from_file_location("sw_appearance", MODULE)
appearance = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(appearance)


class _FakePool:
    def __init__(self, max_workers, events, failure_index=None):
        self.max_workers = max_workers
        self.events = events
        self.failure_index = failure_index
        self.chunksize = None
        self.shutdown_calls = []
        self.closed = False

    def map(self, function, items, chunksize=1):
        items = list(items)
        self.chunksize = chunksize
        self.events.append("pool_map")
        def results():
            for index, item in enumerate(items):
                if self.failure_index == index:
                    raise RuntimeError("worker failed")
                yield function(item)
        return results()

    def shutdown(self, wait=True, cancel_futures=False):
        self.shutdown_calls.append((wait, cancel_futures))
        if wait:
            self.closed = True


class SourceAppearanceTests(unittest.TestCase):
    def setUp(self):
        self.catalog = appearance.AppearanceCatalog.__new__(appearance.AppearanceCatalog)
        self.catalog.stats = Counter()
        self.record = {
            "source": "/fixtures/part.SLDPRT", "configuration": "默认", "material": None,
            "bodies": [
                {"node": 3, "rgb_srgb": [1, 0, 0], "transparency": 0, "face_overrides": []},
                {"node": 9, "rgb_srgb": [0, 0, 1], "transparency": 0.5, "face_overrides": []},
            ],
        }

    def test_nonuniform_mesh_does_not_get_arbitrary_body_color(self):
        self.assertIsNone(self.catalog.for_piece(self.record))

    def test_body_count_mismatch_does_not_shift_colors(self):
        self.assertIsNone(self.catalog.for_piece(self.record, ordinal=0, body_count=1))

    def test_body_binding_and_transparency(self):
        material = self.catalog.for_piece(self.record, ordinal=1, body_count=2)
        self.assertEqual(material["pbrMetallicRoughness"]["baseColorFactor"], [0, 0, 1, 0.5])
        self.assertEqual(material["extras"]["solidworks"]["body_node"], 9)
        self.assertEqual(material["alphaMode"], "BLEND")

    def test_missing_color_is_not_invented_from_material_name(self):
        self.record["bodies"][0]["rgb_srgb"] = None
        self.record["material"] = {"name": "brass", "swatch_srgb_hex": "a58400"}
        self.assertIsNone(self.catalog.for_piece(self.record, ordinal=0, body_count=2))

    def test_material_is_selected_by_saved_configuration(self):
        xml = b'''<materials><material name="lib|red" matid="1"/>
            <material name="lib|blue" matid="2"/>
            <configuration name="A" material="lib|red|1"/>
            <configuration name="B" material="lib|blue|2"/></materials>'''
        self.assertEqual(appearance.material_tree(xml, "b")["name"], "lib|blue")
        self.assertIsNone(appearance.material_tree(xml, "missing"))
        self.assertIsNone(appearance.material_tree(xml, ""))

    def test_srgb_is_decoded_for_gltf_linear_factor(self):
        self.assertAlmostEqual(appearance.srgb_to_linear(0.5), 0.21404114048223255)

    def test_face_overrides_are_reported_as_unmapped(self):
        self.record["bodies"][0]["face_overrides"] = [{"node": 7, "rgb_srgb": [0, 1, 0]}]
        self.catalog.for_piece(self.record, ordinal=0, body_count=2)
        self.assertEqual(self.catalog.stats["pieces_with_unmapped_face_overrides"], 1)

    def _prefetch_catalog(self, count=8):
        catalog = appearance.AppearanceCatalog.__new__(appearance.AppearanceCatalog)
        catalog.records = {}
        catalog.stats = Counter()
        catalog.files = {}
        catalog.by_occurrence = {}
        for index in range(count):
            name = f"part{index}.SLDPRT"
            catalog.files[name.casefold()] = [Path("/fixtures") / name]
            catalog.by_occurrence[f"occ{index}"] = types.SimpleNamespace(
                cache_source=None, filename=name, configuration="默认")
        return catalog

    def _prefetch(self, catalog, events, *, overlap=None, body=None, failure_index=None,
                  progress=None, pools=None):
        if pools is None:
            pools = []
        def factory(max_workers):
            pool = _FakePool(max_workers, events, failure_index)
            pools.append(pool)
            return pool
        def extract(path, configuration):
            events.append(f"extract:{Path(path).stem}")
            return {"source": str(path), "configuration": configuration,
                    "material": None, "bodies": [], "errors": []}
        with mock.patch.object(appearance, "ProcessPoolExecutor", factory), \
             mock.patch.object(appearance, "extract_part", extract), \
             mock.patch.object(appearance.os, "cpu_count", return_value=4):
            kwargs = {} if overlap is None else {"overlap": overlap}
            with catalog.prefetch(progress, **kwargs):
                events.append("body")
                if body is not None:
                    body()
        return pools

    def test_prefetch_overlap_starts_pool_before_body_and_collects_after(self):
        catalog = self._prefetch_catalog(8)
        events = []
        pools = self._prefetch(catalog, events, overlap=True)
        self.assertEqual(events, ["pool_map", "body"]
                         + [f"extract:part{i}" for i in range(8)])
        self.assertEqual(pools[0].chunksize, 4)
        self.assertEqual(list(catalog.records), [
            (str(Path("/fixtures") / f"part{i}.SLDPRT"), "默认") for i in range(8)])
        self.assertEqual(pools[0].shutdown_calls, [(True, True)])
        self.assertTrue(pools[0].closed)

    def test_prefetch_without_overlap_collects_before_body(self):
        catalog = self._prefetch_catalog(8)
        events = []
        pools = self._prefetch(catalog, events, overlap=False)
        self.assertEqual(events, ["pool_map"]
                         + [f"extract:part{i}" for i in range(8)] + ["body"])
        self.assertEqual(len(catalog.records), 8)
        self.assertTrue(pools[0].closed)

    def test_swview_overlap_zero_restores_sequential_stage_order(self):
        catalog = self._prefetch_catalog(8)
        events = []
        with mock.patch.dict(os.environ, {"SWVIEW_OVERLAP": "0"}):
            self._prefetch(catalog, events)
        self.assertEqual(events, ["pool_map"]
                         + [f"extract:part{i}" for i in range(8)] + ["body"])

    def test_body_error_is_not_swallowed_or_retried_by_appearance_fallback(self):
        catalog = self._prefetch_catalog(8)
        events = []
        pools = []
        def factory(max_workers):
            pool = _FakePool(max_workers, events)
            pools.append(pool)
            return pool
        def body():
            raise RuntimeError("model failed")
        with mock.patch.object(appearance, "ProcessPoolExecutor", factory), \
             mock.patch.object(appearance, "extract_part",
                               lambda path, cfg: events.append("extract")), \
             mock.patch.object(appearance.os, "cpu_count", return_value=4):
            with self.assertRaisesRegex(RuntimeError, "model failed"):
                with catalog.prefetch(None, overlap=True):
                    events.append("body")
                    body()
        # no worker result was collected and no serial appearance extraction ran
        self.assertEqual(events, ["pool_map", "body"])
        self.assertEqual(catalog.records, {})
        self.assertEqual(pools[0].shutdown_calls, [(True, True)])
        self.assertTrue(pools[0].closed)

    def test_worker_failure_falls_back_serially_and_closes_pool(self):
        catalog = self._prefetch_catalog(8)
        events = []
        pools = self._prefetch(catalog, events, overlap=True, failure_index=1)
        self.assertEqual(events, ["pool_map", "body"]
                         + [f"extract:part{i}" for i in range(8)])
        self.assertEqual(list(catalog.records), [
            (str(Path("/fixtures") / f"part{i}.SLDPRT"), "默认") for i in range(8)])
        self.assertEqual(pools[0].shutdown_calls, [(True, True)])
        self.assertTrue(pools[0].closed)

    def test_enter_base_exception_closes_pool_and_propagates_without_fallback(self):
        catalog = self._prefetch_catalog(8)
        events = []
        pools = []
        class Pool(_FakePool):
            def map(self, function, items, chunksize=1):
                super().map(function, items, chunksize)
                raise KeyboardInterrupt
        with mock.patch.object(appearance, "ProcessPoolExecutor",
                               lambda max_workers: pools.append(
                                   Pool(max_workers, events)) or pools[-1]), \
             mock.patch.object(appearance, "extract_part",
                               lambda path, cfg: events.append("extract")), \
             mock.patch.object(appearance.os, "cpu_count", return_value=4):
            with self.assertRaises(KeyboardInterrupt):
                with catalog.prefetch(None, overlap=True):
                    events.append("body")
        self.assertEqual(events, ["pool_map"])
        self.assertEqual(catalog.records, {})
        self.assertEqual(pools[0].shutdown_calls, [(True, True)])
        self.assertTrue(pools[0].closed)

    def test_progress_error_does_not_trigger_serial_fallback(self):
        catalog = self._prefetch_catalog(8)
        events = []
        calls = []
        def progress(*args):
            calls.append(args)
            if len(calls) == 2:
                raise RuntimeError("progress failed")
        pools = []
        with self.assertRaisesRegex(RuntimeError, "progress failed"):
            self._prefetch(catalog, events, overlap=True, progress=progress, pools=pools)
        self.assertEqual(events, ["pool_map", "body", "extract:part0"])
        self.assertEqual(list(catalog.records), [
            (str(Path("/fixtures") / "part0.SLDPRT"), "默认")])
        self.assertEqual(len(calls), 2)
        self.assertEqual(pools[0].shutdown_calls, [(True, True)])
        self.assertTrue(pools[0].closed)

    def test_prefetch_all_keeps_public_behavior_and_closes_pool(self):
        catalog = self._prefetch_catalog(8)
        events = []
        pools = []
        def factory(max_workers):
            pool = _FakePool(max_workers, events)
            pools.append(pool)
            return pool
        with mock.patch.object(appearance, "ProcessPoolExecutor", factory), \
             mock.patch.object(appearance, "extract_part",
                               lambda path, cfg: {"source": str(path), "configuration": cfg,
                                                  "material": None, "bodies": [], "errors": []}), \
             mock.patch.object(appearance.os, "cpu_count", return_value=4):
            catalog.prefetch_all()
        self.assertEqual(len(catalog.records), 8)
        self.assertEqual(pools[0].shutdown_calls, [(True, True)])
        self.assertTrue(pools[0].closed)

    def test_small_and_empty_task_sets_do_not_start_pool(self):
        def factory(max_workers):
            raise AssertionError("pool must not be created")
        def extract(path, configuration):
            events.append(f"extract:{Path(path).stem}")
            return {"source": str(path), "configuration": configuration,
                    "material": None, "bodies": [], "errors": []}
        with mock.patch.object(appearance, "ProcessPoolExecutor", factory), \
             mock.patch.object(appearance, "extract_part", extract), \
             mock.patch.object(appearance.os, "cpu_count", return_value=4):
            for count in (0, 3):
                catalog = self._prefetch_catalog(count)
                events = []
                with catalog.prefetch(None, overlap=True):
                    events.append("body")
                self.assertEqual(events, [f"extract:part{i}" for i in range(count)] + ["body"])
                self.assertEqual(len(catalog.records), count)


if __name__ == "__main__":
    unittest.main()
