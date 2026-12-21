#!/usr/bin/env python3
"""Synthetic tests for SolidWorks assembly BOM generation (no user data)."""

import contextlib
import io
import json
import sys
import tempfile
from pathlib import Path
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
HELPERS = ROOT / "payload/usr/share/f3d-clip"
sys.path.insert(0, str(HELPERS))

import sw_convert
from sw_convert import MAT_IDENTITY, Occurrence, build_bom, emit_assembly_bom, write_bom

BASE = Path("虚拟") / "目录"


def part_files(mapping):
    files = {}
    for name, paths in mapping.items():
        files[name.casefold()] = [Path(path) for path in paths]
    return files


def material_record(name="材料", density=None, density_key="Dens"):
    if name is None and density is None:
        material = None
    else:
        physical = {}
        if density is not None:
            physical[density_key] = {"value": density}
        material = {"name": name, "physical": physical}
    return {
        "source": "ignored",
        "configuration": "ignored",
        "material": material,
        "bodies": [],
    }


class FakeCatalog:
    def __init__(self, records):
        self.records = records
        self.issues = []

    def for_occurrence(self, *args, **kwargs):
        self.issues.append("unexpected for_occurrence")
        raise AssertionError("BOM must not call catalog.for_occurrence")

    for_object = for_occurrence

    def record(self, *args, **kwargs):
        self.issues.append("unexpected record")
        raise AssertionError("BOM must not extract material records again")


class SwBomTests(unittest.TestCase):
    def assert_consistent(self, data):
        self.assertEqual(data["schema"], 1)
        rows = data["rows"]
        for row in rows:
            self.assertEqual(row["quantity"], 1)
            self.assertEqual(row["depth"], row["path"].count("/"))
            self.assertIsInstance(row["missing_geometry"], int)
            if row["kind"] == "assembly":
                self.assertEqual(row["missing_geometry"], 0)
            else:
                self.assertIn(row["missing_geometry"], (0, 1))
        leaf_rows = [row for row in rows if row["kind"] == "part"]
        flat = data["flat"]
        self.assertTrue(all(item["kind"] == "part" for item in flat))
        self.assertEqual(sum(item["quantity"] for item in flat), len(leaf_rows))
        self.assertEqual(
            sum(item["missing_geometry"] for item in flat),
            sum(row["missing_geometry"] for row in leaf_rows),
        )
        self.assertTrue(all(item["quantity"] >= 1 for item in flat))
        for item in flat:
            self.assertIsInstance(item["missing_geometry"], int)
            self.assertGreaterEqual(item["missing_geometry"], 0)
            self.assertLessEqual(item["missing_geometry"], item["quantity"])
            if item["status"] in ("identity_unverified", "ambiguous_reference"):
                self.assertTrue(item["name"])
                self.assertTrue(item["path"])
                self.assertEqual(item["quantity"], 1)
            else:
                self.assertEqual(item["name"], "")
                self.assertEqual(item["path"], "")

    def test_nested_preorder_flat_summary_and_cached_isolation(self):
        bolt = BASE / "螺钉.SLDPRT"
        washer = BASE / "垫片.SLDPRT"
        plate = BASE / "底板.SLDPRT"
        files = part_files({
            "螺钉.SLDPRT": [bolt],
            "垫片.SLDPRT": [washer],
            "底板.SLDPRT": [plate],
        })
        records = {
            (str(bolt), "默认"): material_record("不锈钢", 7900),
            (str(washer), "配置a"): material_record("黄铜", "8500"),
            (str(plate), "默认"): material_record("铝", 2700),
        }
        catalog = FakeCatalog(records)
        occurrences = (
            Occurrence(
                "总装壳-1", MAT_IDENTITY, (
                    Occurrence(
                        "子装配-1", MAT_IDENTITY, (
                            Occurrence("螺钉-1", MAT_IDENTITY, filename="螺钉.SLDPRT", configuration="默认"),
                            Occurrence("螺钉-2", MAT_IDENTITY, filename="螺钉.SLDPRT", configuration="默认"),
                            Occurrence("垫片-A", MAT_IDENTITY, filename="垫片.SLDPRT", configuration="配置A"),
                            Occurrence("垫片-a", MAT_IDENTITY, filename="垫片.SLDPRT", configuration="配置a"),
                        ),
                        filename="子装配.SLDASM", configuration="装配配置",
                    ),
                    Occurrence("螺钉-3", MAT_IDENTITY, filename="螺钉.SLDPRT", configuration="默认"),
                ),
                filename="总装.SLDASM", configuration="总装配置",
            ),
            Occurrence(
                "缓存件-1", MAT_IDENTITY, filename="底板.SLDPRT", configuration="默认",
                cache_source=Path("子装配.SLDASM"), cache_occurrence="底板-1",
            ),
            Occurrence("底板-1", MAT_IDENTITY, filename="底板.SLDPRT", configuration="默认"),
        )
        leaf_paths = [
            "总装壳-1/子装配-1/螺钉-1",
            "总装壳-1/子装配-1/螺钉-2",
            "总装壳-1/子装配-1/垫片-A",
            "总装壳-1/子装配-1/垫片-a",
            "总装壳-1/螺钉-3",
            "缓存件-1",
            "底板-1",
        ]
        leaf_mesh_key = {path: ("part_mesh", index) for index, path in enumerate(leaf_paths)}
        data = build_bom("总装 模型.SLDASM", occurrences, leaf_mesh_key, files, catalog)
        self.assert_consistent(data)
        self.assertEqual(catalog.issues, [])
        self.assertEqual(
            [(row["path"], row["depth"], row["kind"]) for row in data["rows"]],
            [
                ("总装壳-1", 0, "assembly"),
                ("总装壳-1/子装配-1", 1, "assembly"),
                (leaf_paths[0], 2, "part"),
                (leaf_paths[1], 2, "part"),
                (leaf_paths[2], 2, "part"),
                (leaf_paths[3], 2, "part"),
                (leaf_paths[4], 1, "part"),
                ("缓存件-1", 0, "part"),
                ("底板-1", 0, "part"),
            ],
        )
        self.assertEqual(data["rows"][0]["material"], None)
        self.assertEqual(data["rows"][0]["density"], None)
        self.assertEqual(data["rows"][0]["status"], "ok")
        self.assertEqual(data["rows"][0]["filename"], "总装.SLDASM")
        self.assertEqual(data["rows"][0]["configuration"], "总装配置")
        self.assertEqual(data["rows"][1]["filename"], "子装配.SLDASM")
        self.assertEqual(data["rows"][1]["configuration"], "装配配置")

        by_name = {item["filename"] + "|" + item["configuration"]: item for item in data["flat"]}
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["quantity"], 3)
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["material"], "不锈钢")
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["density"], 7900.0)
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["status"], "ok")
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["name"], "")
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["path"], "")
        self.assertEqual(by_name["螺钉.SLDPRT|默认"]["missing_geometry"], 0)
        self.assertEqual(by_name["垫片.SLDPRT|配置A"]["quantity"], 2)
        self.assertEqual(by_name["垫片.SLDPRT|配置A"]["density"], 8500.0)
        self.assertEqual(by_name["垫片.SLDPRT|配置A"]["status"], "ok")
        self.assertEqual(by_name["底板.SLDPRT|默认"]["quantity"], 1)
        self.assertEqual(by_name["底板.SLDPRT|默认"]["material"], "铝")
        self.assertEqual(by_name["底板.SLDPRT|默认"]["name"], "")
        self.assertEqual(by_name["底板.SLDPRT|默认"]["path"], "")
        # The cached occurrence keeps its own row and cannot merge with the real part.
        cached = [row for row in data["rows"] if row["name"] == "缓存件-1"][0]
        self.assertEqual(cached["status"], "identity_unverified")
        self.assertIsNone(cached["material"])
        self.assertIsNone(cached["density"])
        self.assertEqual(cached["missing_geometry"], 0)
        cached_flat = [item for item in data["flat"] if item["status"] == "identity_unverified"]
        self.assertEqual(len(cached_flat), 1)
        self.assertEqual(cached_flat[0]["quantity"], 1)
        self.assertEqual(cached_flat[0]["name"], "缓存件-1")
        self.assertEqual(cached_flat[0]["path"], "缓存件-1")
        self.assertIn("总装壳-1", [row["name"] for row in data["rows"]])

    def test_statuses_missing_ambiguous_geometry_and_material(self):
        ambiguous_a = BASE / "重复A" / "重复.SLDPRT"
        ambiguous_b = BASE / "重复B" / "重复.SLDPRT"
        no_geometry = BASE / "无几何.SLDPRT"
        no_material = BASE / "无材料.SLDPRT"
        files = part_files({
            "重复.SLDPRT": [ambiguous_a, ambiguous_b],
            "无几何.SLDPRT": [no_geometry],
            "无材料.SLDPRT": [no_material],
        })
        records = {
            (str(no_geometry), "默认"): material_record("钢材", 7850),
            (str(no_material), "默认"): material_record(None, None),
        }
        catalog = FakeCatalog(records)
        occurrences = (
            Occurrence("缺件-1", MAT_IDENTITY, filename="缺失.SLDPRT", configuration="默认"),
            Occurrence("缺件-2", MAT_IDENTITY, filename="缺失.SLDPRT", configuration="默认"),
            Occurrence("缺件-3", MAT_IDENTITY, filename="缺失.SLDPRT", configuration="其他"),
            Occurrence("歧义-1", MAT_IDENTITY, filename="重复.SLDPRT", configuration="默认"),
            Occurrence("歧义-2", MAT_IDENTITY, filename="重复.SLDPRT", configuration="默认"),
            Occurrence("无几何-1", MAT_IDENTITY, filename="无几何.SLDPRT", configuration="默认"),
            Occurrence("无材料-1", MAT_IDENTITY, filename="无材料.SLDPRT", configuration="默认"),
            Occurrence("空引用-1", MAT_IDENTITY, filename="", configuration="默认"),
            Occurrence("空引用-2", MAT_IDENTITY, filename="", configuration="默认"),
        )
        leaf_mesh_key = {
            path: ("part_mesh", index)
            for index, path in enumerate([
                "歧义-1", "歧义-2", "无材料-1", "空引用-1",
            ])
        }
        data = build_bom("总装.SLDASM", occurrences, leaf_mesh_key, files, catalog)
        self.assert_consistent(data)
        self.assertEqual(catalog.issues, [])
        rows = {row["name"]: row for row in data["rows"]}
        self.assertEqual(rows["缺件-1"]["status"], "reference_missing")
        self.assertEqual(rows["缺件-1"]["missing_geometry"], 1)
        self.assertEqual(rows["歧义-1"]["status"], "ambiguous_reference")
        self.assertEqual(rows["歧义-1"]["missing_geometry"], 0)
        self.assertEqual(rows["无几何-1"]["status"], "geometry_missing")
        self.assertEqual(rows["无几何-1"]["missing_geometry"], 1)
        self.assertEqual(rows["无几何-1"]["material"], "钢材")
        self.assertEqual(rows["无几何-1"]["density"], 7850.0)
        self.assertEqual(rows["无材料-1"]["status"], "material_unknown")
        self.assertEqual(rows["无材料-1"]["missing_geometry"], 0)
        self.assertIsNone(rows["无材料-1"]["material"])
        self.assertEqual(rows["空引用-1"]["status"], "identity_unverified")
        self.assertEqual(rows["空引用-1"]["missing_geometry"], 0)
        self.assertEqual(rows["空引用-2"]["status"], "identity_unverified")
        self.assertEqual(rows["空引用-2"]["missing_geometry"], 1)

        missing_default = [
            item for item in data["flat"]
            if item["filename"] == "缺失.SLDPRT" and item["configuration"] == "默认"
        ]
        self.assertEqual(len(missing_default), 1)
        self.assertEqual(missing_default[0]["quantity"], 2)
        self.assertEqual(missing_default[0]["missing_geometry"], 2)
        self.assertEqual(missing_default[0]["status"], "reference_missing")
        missing_other = [
            item for item in data["flat"]
            if item["filename"] == "缺失.SLDPRT" and item["configuration"] == "其他"
        ]
        self.assertEqual(len(missing_other), 1)
        self.assertEqual(missing_other[0]["quantity"], 1)
        self.assertEqual(missing_other[0]["missing_geometry"], 1)
        ambiguous_flat = [
            item for item in data["flat"] if item["filename"] == "重复.SLDPRT"
        ]
        self.assertEqual(len(ambiguous_flat), 2)
        self.assertTrue(all(item["quantity"] == 1 for item in ambiguous_flat))
        self.assertTrue(all(item["status"] == "ambiguous_reference" for item in ambiguous_flat))
        self.assertEqual(
            sorted(item["path"] for item in ambiguous_flat), ["歧义-1", "歧义-2"]
        )
        self.assertEqual(
            sorted(item["name"] for item in ambiguous_flat), ["歧义-1", "歧义-2"]
        )
        self.assertTrue(all(item["missing_geometry"] == 0 for item in ambiguous_flat))
        empty_flat = [item for item in data["flat"] if item["filename"] == ""]
        self.assertEqual(len(empty_flat), 2)
        self.assertTrue(all(item["quantity"] == 1 for item in empty_flat))
        self.assertTrue(all(item["status"] == "identity_unverified" for item in empty_flat))
        self.assertEqual(
            sorted(item["path"] for item in empty_flat), ["空引用-1", "空引用-2"]
        )
        self.assertEqual(
            sorted(item["name"] for item in empty_flat), ["空引用-1", "空引用-2"]
        )
        self.assertEqual(
            {item["path"]: item["missing_geometry"] for item in empty_flat},
            {"空引用-1": 0, "空引用-2": 1},
        )

    def test_no_appearance_keeps_structure_and_marks_material_unknown(self):
        part = BASE / "零件.SLDPRT"
        files = part_files({"零件.SLDPRT": [part]})
        occurrences = (
            Occurrence("组-1", MAT_IDENTITY, (
                Occurrence("件-1", MAT_IDENTITY, filename="零件.SLDPRT", configuration="默认"),
            )),
            Occurrence("件-2", MAT_IDENTITY, filename="零件.SLDPRT", configuration="默认"),
        )
        leaf_mesh_key = {
            "组-1/件-1": ("part_mesh", 0),
            "件-2": ("part_mesh", 0),
        }
        data = build_bom("总装.SLDASM", occurrences, leaf_mesh_key, files, None)
        self.assert_consistent(data)
        self.assertEqual(len(data["flat"]), 1)
        self.assertEqual(data["flat"][0]["quantity"], 2)
        self.assertEqual(data["flat"][0]["status"], "material_unknown")
        self.assertIsNone(data["flat"][0]["material"])
        self.assertIsNone(data["flat"][0]["density"])
        for row in data["rows"]:
            if row["kind"] == "part":
                self.assertEqual(row["status"], "material_unknown")
                self.assertIsNone(row["material"])
                self.assertIsNone(row["density"])
            else:
                self.assertEqual(row["kind"], "assembly")

    def test_invalid_density_is_null_and_valid_density_is_numeric(self):
        cases = [
            ("0", None), ("-5", None), ("nan", None), ("inf", None),
            ("abc", None), ("", None), (0, None), (-1, None),
            (float("nan"), None), (float("inf"), None), (True, None),
            (None, None), ("7850", 7850.0), (2700, 2700.0), (" 1200.5 ", 1200.5),
        ]
        for index, (raw, expected) in enumerate(cases):
            with self.subTest(raw=raw):
                filename = f"零件{index}.SLDPRT"
                part = BASE / filename
                files = part_files({filename: [part]})
                records = {
                    (str(part), "默认"): material_record("中文材料", raw),
                }
                occurrences = (
                    Occurrence(f"实例{index}", MAT_IDENTITY, filename=filename, configuration="默认"),
                )
                leaf_mesh_key = {f"实例{index}": ("part_mesh", index)}
                data = build_bom("总装.SLDASM", occurrences, leaf_mesh_key, files, FakeCatalog(records))
                self.assert_consistent(data)
                self.assertEqual(data["flat"][0]["material"], "中文材料")
                if expected is None:
                    self.assertIsNone(data["flat"][0]["density"])
                else:
                    self.assertEqual(data["flat"][0]["density"], expected)
        filename = "小写密度.SLDPRT"
        part = BASE / filename
        files = part_files({filename: [part]})
        records = {
            (str(part), "默认"): {
                "material": {"name": "材料", "physical": {"density": {"value": "7000"}}},
            },
        }
        occurrences = (Occurrence("实例", MAT_IDENTITY, filename=filename, configuration="默认"),)
        data = build_bom("总装.SLDASM", occurrences, {"实例": ("part_mesh", 0)}, files,
                         FakeCatalog(records))
        self.assertEqual(data["flat"][0]["density"], 7000.0)

    def test_single_file_and_configuration_match_case_insensitively(self):
        part = BASE / "MixedCase.SLDPRT"
        files = part_files({"mixedcase.sldprt": [part]})
        records = {(str(part), "default"): material_record("钢", 7800)}
        occurrences = (
            Occurrence("件-1", MAT_IDENTITY, filename="MixedCase.SLDPRT", configuration="Default"),
            Occurrence("件-2", MAT_IDENTITY, filename="mixedcase.SLDPRT", configuration="default"),
            Occurrence("件-3", MAT_IDENTITY, filename="MIXEDCASE.SLDPRT", configuration="Other"),
        )
        leaf_mesh_key = {f"件-{index}": ("part_mesh", 0) for index in (1, 2, 3)}
        data = build_bom("总装.SLDASM", occurrences, leaf_mesh_key, files, FakeCatalog(records))
        self.assert_consistent(data)
        groups = {(item["configuration"].casefold(),): item for item in data["flat"]}
        self.assertEqual(groups[("default",)]["quantity"], 2)
        self.assertEqual(groups[("default",)]["status"], "ok")
        self.assertEqual(groups[("other",)]["quantity"], 1)
        self.assertEqual(groups[("other",)]["status"], "material_unknown")

    def test_unverified_and_ambiguous_instances_never_merge(self):
        cached = BASE / "共享件.SLDPRT"
        ambiguous_a = BASE / "同名A" / "同名.SLDPRT"
        ambiguous_b = BASE / "同名B" / "同名.SLDPRT"
        files = part_files({
            "共享件.SLDPRT": [cached],
            "同名.SLDPRT": [ambiguous_a, ambiguous_b],
        })
        occurrences = (
            Occurrence(
                "共享件-1", MAT_IDENTITY, filename="共享件.SLDPRT", configuration="默认",
                cache_source=Path("子装配.SLDASM"), cache_occurrence="共享件-1-123",
            ),
            Occurrence(
                "共享件-2", MAT_IDENTITY, filename="共享件.SLDPRT", configuration="默认",
                cache_source=Path("子装配.SLDASM"), cache_occurrence="共享件-2-123",
            ),
            Occurrence("同名-1-123", MAT_IDENTITY, filename="同名.SLDPRT", configuration="默认"),
            Occurrence("同名-2-123", MAT_IDENTITY, filename="同名.SLDPRT", configuration="默认"),
        )
        shared_key = ("cache_mesh", "子装配.SLDASM", 0)
        leaf_mesh_key = {
            "共享件-1": shared_key,
            "共享件-2": shared_key,
            "同名-1-123": ("part_mesh", 0),
            "同名-2-123": ("part_mesh", 0),
        }
        data = build_bom("总装.SLDASM", occurrences, leaf_mesh_key, files, None)
        self.assert_consistent(data)
        self.assertEqual(len(data["flat"]), 4)
        self.assertTrue(all(item["quantity"] == 1 for item in data["flat"]))
        statuses = sorted(item["status"] for item in data["flat"])
        self.assertEqual(statuses, [
            "ambiguous_reference", "ambiguous_reference",
            "identity_unverified", "identity_unverified",
        ])

    def test_shared_geometry_and_multibody_part_count_once_per_occurrence(self):
        multi = BASE / "多体.SLDPRT"
        shared = BASE / "共用.SLDPRT"
        files = part_files({
            "多体.SLDPRT": [multi],
            "共用.SLDPRT": [shared],
        })
        records = {
            (str(multi), "默认"): material_record("多体材料", 1000),
            (str(shared), "默认"): material_record("共用材料", 2000),
        }
        occurrences = (
            Occurrence("多体-1", MAT_IDENTITY, filename="多体.SLDPRT", configuration="默认"),
            Occurrence("共用-1", MAT_IDENTITY, filename="共用.SLDPRT", configuration="默认"),
            Occurrence("共用-2", MAT_IDENTITY, filename="共用.SLDPRT", configuration="默认"),
        )
        # One occurrence can reference a multi-body/multi-primitive geometry key;
        # two occurrences can share one mesh key. Count occurrences, not primitives.
        multi_key = ("brep", ("多体.SLDPRT", "默认"))
        shared_key = ("part_mesh", ("共用.SLDPRT", "默认"))
        leaf_mesh_key = {
            "多体-1": multi_key,
            "共用-1": shared_key,
            "共用-2": shared_key,
        }
        data = build_bom("总装.SLDASM", occurrences, leaf_mesh_key, files, FakeCatalog(records))
        self.assert_consistent(data)
        by_file = {item["filename"]: item for item in data["flat"]}
        self.assertEqual(by_file["多体.SLDPRT"]["quantity"], 1)
        self.assertEqual(by_file["共用.SLDPRT"]["quantity"], 2)

    def test_write_bom_unicode_atomic_and_failure_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "中文 目录"
            root.mkdir()
            source = root / "总装.SLDASM"
            target = root / "sw.gltf"
            part = root / "甲.SLDPRT"
            occurrences = (
                Occurrence("零件-甲", MAT_IDENTITY, filename="甲.SLDPRT", configuration="默认"),
            )
            files = part_files({"甲.SLDPRT": [part]})
            catalog = FakeCatalog({
                (str(part), "默认"): material_record("铜", 8960),
            })
            leaf_mesh_key = {"零件-甲": ("part_mesh", 0)}
            stale = root / "sw.bom.json.tmp"
            stale.write_text("其他临时文件", encoding="utf-8")
            emit_assembly_bom(source, target, occurrences, leaf_mesh_key, files, catalog)
            bom_path = root / "sw.bom.json"
            self.assertTrue(bom_path.is_file())
            self.assertEqual(list(root.glob("sw.bom.json.*.tmp")), [])
            self.assertEqual(stale.read_text(encoding="utf-8"), "其他临时文件")
            text = bom_path.read_text(encoding="utf-8")
            self.assertIn("总装.SLDASM", text)
            self.assertIn("零件-甲", text)
            self.assertIn("铜", text)
            self.assertNotIn(str(tmp), text)
            data = json.loads(text)
            self.assertEqual(data["source"], "总装.SLDASM")
            self.assertEqual(data["rows"][0]["name"], "零件-甲")
            self.assertEqual(data["rows"][0]["density"], 8960.0)

            with mock.patch.object(sw_convert, "build_bom", side_effect=RuntimeError("坏数据")):
                stderr = io.StringIO()
                with contextlib.redirect_stderr(stderr):
                    emit_assembly_bom(source, target, occurrences, {}, files, catalog)
            self.assertIn("BOM 生成失败", stderr.getvalue())

            fail_target = root / "失败.bom.json"
            other_tmp = root / "失败.bom.json.other.tmp"
            other_tmp.write_text("保留", encoding="utf-8")
            with mock.patch.object(sw_convert.os, "replace", side_effect=OSError("replace failed")):
                with self.assertRaises(OSError):
                    write_bom(fail_target, {"schema": 1, "source": "x", "rows": [], "flat": []})
            self.assertFalse(fail_target.exists())
            self.assertEqual(list(root.glob("失败.bom.json.*.tmp")), [other_tmp])
            self.assertEqual(other_tmp.read_text(encoding="utf-8"), "保留")


if __name__ == "__main__":
    unittest.main()
