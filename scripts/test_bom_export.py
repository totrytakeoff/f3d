#!/usr/bin/env python3
"""Exercise viewer BOM reading and CSV export through the real f3d-clip binary."""

import argparse
import csv
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

TREE_HEADER = [
    "层级", "类型", "名称", "文件", "配置", "数量", "缺失几何", "材料",
    "密度 (kg/m³)", "状态", "路径",
]
FLAT_HEADER = [
    "类型", "名称", "文件", "配置", "数量", "缺失几何", "材料",
    "密度 (kg/m³)", "状态", "路径",
]
SPECIAL_NAME = '零件, "A"\n第二行'


def quote_path(path):
    text = path.resolve().as_posix()
    if '"' in text or "\n" in text:
        raise AssertionError(f"unsupported test path: {text!r}")
    return '"' + text + '"'


def make_bom():
    return {
        "schema": 1,
        "source": "模型 测试.SLDASM",
        "rows": [
            {
                "depth": 0, "name": "装配 总成", "path": "装配 总成",
                "filename": "总成.SLDASM", "configuration": "默认",
                "kind": "assembly", "quantity": 1, "missing_geometry": 0,
                "material": None, "density": None, "status": "ok",
            },
            {
                "depth": 1, "name": SPECIAL_NAME,
                "path": "装配 总成/" + SPECIAL_NAME,
                "filename": "part-a.SLDCP", "configuration": "配置1",
                "kind": "part", "quantity": 1, "missing_geometry": 1,
                "material": "钢", "density": 7850.5, "status": "geometry_missing",
            },
            {
                "depth": 1, "name": "=SUM(A1)", "path": "装配 总成/=SUM(A1)",
                "filename": "formula.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 0,
                "material": " +铝", "density": None, "status": "material_unknown",
            },
            {
                "depth": 1, "name": " =HYPERLINK(1)",
                "path": "装配 总成/ =HYPERLINK(1)",
                "filename": "space.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 0,
                "material": None, "density": None, "status": "material_unknown",
            },
            {
                "depth": 1, "name": "-负数名称",
                "path": "装配 总成/-负数名称",
                "filename": "minus.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 0,
                "material": None, "density": None, "status": "material_unknown",
            },
            {
                "depth": 1, "name": "\t=1", "path": "装配 总成/\t=1",
                "filename": "tab.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 0,
                "material": None, "density": None, "status": "material_unknown",
            },
            {
                "depth": 1, "name": "路径测试",
                "path": "装配 总成/../../不应创建.csv",
                "filename": "path.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 0,
                "material": None, "density": None, "status": "material_unknown",
            },
            {
                "depth": 0, "name": "@命令", "path": "@命令",
                "filename": "at.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 0,
                "material": None, "density": None, "status": "material_unknown",
            },
        ],
        "flat": [
            {
                "name": "", "path": "", "filename": "part-a.SLDCP",
                "configuration": "配置1", "kind": "part", "quantity": 3,
                "missing_geometry": 2, "material": "钢", "density": 7850.5,
                "status": "geometry_missing",
            },
            {
                "name": "", "path": "", "filename": "formula.SLDPRT",
                "configuration": "默认", "kind": "part", "quantity": 1,
                "missing_geometry": 0, "material": " +铝", "density": None,
                "status": "material_unknown",
            },
            {
                "name": "=SUM(A1)", "path": "=SUM(A1)",
                "filename": "formula.SLDPRT", "configuration": "默认",
                "kind": "part", "quantity": 1, "missing_geometry": 1,
                "material": None, "density": None,
                "status": "identity_unverified",
            },
        ],
    }


def run_viewer(
        viewer, model, temp_root, commands=None, expect_success=True, name="view", env=None):
    args = [
        str(viewer), str(model), "--grid=false", "--filename=false",
        "--loading-progress=false", "--resolution=320,240",
        "--output=" + str(temp_root / (name + ".png")),
    ]
    if commands is not None:
        script = temp_root / (name + ".txt")
        script.write_text("\n".join(commands) + "\n", encoding="utf-8")
        args.append("--command-script=" + str(script))
    full_env = None
    if env is not None:
        full_env = os.environ.copy()
        full_env.update(env)
    proc = subprocess.run(
        args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60, env=full_env)
    text = proc.stdout.decode("utf-8", errors="replace")
    if expect_success and proc.returncode != 0:
        raise AssertionError(f"viewer failed ({proc.returncode}): {text}")
    if not expect_success and proc.returncode == 0:
        raise AssertionError(f"viewer unexpectedly succeeded: {text}")
    return text


def read_export(path, header):
    raw = path.read_bytes()
    if not raw.startswith(b"\xef\xbb\xbf"):
        raise AssertionError(f"{path.name}: missing UTF-8 BOM")
    prefix = (",".join(header) + "\r\n").encode("utf-8")
    if not raw.startswith(b"\xef\xbb\xbf" + prefix):
        raise AssertionError(f"{path.name}: header or CRLF mismatch: {raw[:200]!r}")
    if not raw.endswith(b"\r\n"):
        raise AssertionError(f"{path.name}: missing final CRLF")
    text = raw.decode("utf-8-sig")
    rows = list(csv.reader(io.StringIO(text, newline="")))
    if rows[0] != header:
        raise AssertionError(f"{path.name}: header mismatch: {rows[0]!r}")
    return raw, rows


def expect_failure(viewer, model, temp_root, command, name, env=None):
    text = run_viewer(
        viewer, model, temp_root, [command], expect_success=False, name=name, env=env)
    lower = text.lower()
    if not any(token in lower for token in ("物料清单", "bom_export", "csv", "导出")):
        raise AssertionError(f"{name}: missing readable error: {text}")
    return text


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--viewer", default=str(ROOT / "bin/f3d-clip"))
    args = parser.parse_args()
    viewer = Path(args.viewer).resolve()
    if not viewer.is_file():
        raise SystemExit(f"viewer not found: {viewer}")

    fixture_dir = ROOT / "testing/measurements"
    with tempfile.TemporaryDirectory(prefix="bom-export-") as temp_name:
        temp_root = Path(temp_name).resolve()
        model_dir = temp_root / "中文 目录"
        model_dir.mkdir(parents=True, exist_ok=True)
        model = model_dir / "模型 测试.gltf"
        shutil.copyfile(fixture_dir / "fixture.gltf", model)
        shutil.copyfile(fixture_dir / "fixture.bin", model_dir / "fixture.bin")
        bom_path = model.with_suffix(".bom.json")
        bom_path.write_text(
            json.dumps(make_bom(), ensure_ascii=False), encoding="utf-8")
        original_model = model.read_bytes()
        original_bin = (model_dir / "fixture.bin").read_bytes()
        original_bom = bom_path.read_bytes()

        tree_csv = model_dir / "树形 清单.csv"
        flat_csv = model_dir / "汇总 清单.csv"
        run_viewer(
            viewer, model, temp_root,
            ["bom_export tree " + quote_path(tree_csv),
             "bom_export flat " + quote_path(flat_csv)],
            name="export")

        tree_raw, tree_rows = read_export(tree_csv, TREE_HEADER)
        if len(tree_rows) != 9:
            raise AssertionError(f"tree row count: {len(tree_rows)}")
        # 9 record endings (header + 8 rows) plus one embedded LF each in the
        # special row's name and path fields.
        if tree_raw.count(b"\r\n") != 9 or tree_raw.count(b"\n") != 11:
            raise AssertionError("tree CSV must use CRLF record endings")
        if tree_raw.count(b"\r") != tree_raw.count(b"\r\n"):
            raise AssertionError("tree CSV contains a bare CR")

        special = tree_rows[2]
        if special != [
            "1", "part", SPECIAL_NAME, "part-a.SLDCP", "配置1", "1", "1",
            "钢", "7850.5", "geometry_missing",
            "装配 总成/" + SPECIAL_NAME,
        ]:
            raise AssertionError(f"special row changed: {special!r}")
        if tree_rows[1] != [
            "0", "assembly", "装配 总成", "总成.SLDASM", "默认", "1", "0",
            "", "", "ok", "装配 总成",
        ]:
            raise AssertionError(f"assembly row mismatch: {tree_rows[1]!r}")
        expected_formula_row = [
            "1", "part", "'=SUM(A1)", "formula.SLDPRT", "默认", "1", "0",
            "' +铝", "", "material_unknown", "装配 总成/=SUM(A1)",
        ]
        if tree_rows[3] != expected_formula_row:
            raise AssertionError(f"formula row mismatch: {tree_rows[3]!r}")
        if tree_rows[4][2] != "' =HYPERLINK(1)":
            raise AssertionError(f"leading space formula not guarded: {tree_rows[4]!r}")
        if tree_rows[4][3] != "space.SLDPRT" or tree_rows[4][4] != "默认":
            raise AssertionError(f"columns shifted: {tree_rows[4]!r}")
        if tree_rows[5][2] != "'-负数名称":
            raise AssertionError(f"minus name not guarded: {tree_rows[5]!r}")
        if tree_rows[6][2] != "'\t=1":
            raise AssertionError(f"tab formula not guarded: {tree_rows[6]!r}")
        if tree_rows[7][10] != "装配 总成/../../不应创建.csv":
            raise AssertionError(f"path field changed: {tree_rows[7]!r}")
        if tree_rows[8][2] != "'@命令" or tree_rows[8][10] != "'@命令":
            raise AssertionError(f"at formula not guarded: {tree_rows[8]!r}")
        if (model_dir.parent / "不应创建.csv").exists():
            raise AssertionError("BOM field path was used as a filesystem path")

        flat_raw, flat_rows = read_export(flat_csv, FLAT_HEADER)
        if len(flat_rows) != 4:
            raise AssertionError(f"flat row count: {len(flat_rows)}")
        if flat_raw.count(b"\r\n") != 4 or flat_raw.count(b"\n") != 4:
            raise AssertionError("flat CSV must use CRLF record endings")
        if flat_raw.count(b"\r") != flat_raw.count(b"\r\n"):
            raise AssertionError("flat CSV contains a bare CR")
        if any(len(row) != len(FLAT_HEADER) for row in flat_rows):
            raise AssertionError("flat rows must not have a depth column")
        if flat_rows[1] != [
            "part", "", "part-a.SLDCP", "配置1", "3", "2", "钢", "7850.5",
            "geometry_missing", "",
        ]:
            raise AssertionError(f"merged flat row mismatch: {flat_rows[1]!r}")
        if flat_rows[2] != [
            "part", "", "formula.SLDPRT", "默认", "1", "0", "' +铝", "",
            "material_unknown", "",
        ]:
            raise AssertionError(f"material-unknown flat row mismatch: {flat_rows[2]!r}")
        if flat_rows[3] != [
            "part", "'=SUM(A1)", "formula.SLDPRT", "默认", "1", "1", "", "",
            "identity_unverified", "'=SUM(A1)",
        ]:
            raise AssertionError(f"isolated flat row mismatch: {flat_rows[3]!r}")

        # Application commands: panel visibility and the save-dialog substitute
        # (including spaces, a backslash and a double quote in the path).
        run_viewer(
            viewer, model, temp_root,
            ["bom_panel on", "bom_panel toggle", "bom_panel off"],
            name="bom-panel")
        if not (temp_root / "bom-panel.png").exists():
            raise AssertionError("bom_panel command did not produce a render")
        print("PASS bom-panel-command", flush=True)

        dialog_name = "对话 导出 清单" if os.name == "nt" else '对话 "导出" \\ 清单'
        dialog_base = model_dir / dialog_name
        dialog_csv = Path(str(dialog_base) + ".csv")
        run_viewer(
            viewer, model, temp_root, ["bom_export_dialog tree"],
            name="bom-dialog",
            env={"CTEST_SAVE_BOM_DIALOG_FILE": str(dialog_base)})
        if not dialog_csv.is_file():
            raise AssertionError("bom_export_dialog did not add .csv or create the file")
        if dialog_csv.read_bytes() != tree_csv.read_bytes():
            raise AssertionError("bom_export_dialog CSV differs from direct tree export")
        print("PASS bom-dialog-substitute", flush=True)

        if os.name != "nt":
            before_cancel = sorted(p.name for p in model_dir.iterdir())
            run_viewer(
                viewer, model, temp_root, ["bom_export_dialog flat"],
                name="bom-dialog-cancel",
                env={"CTEST_SAVE_BOM_DIALOG_FILE": ""})
            after_cancel = sorted(p.name for p in model_dir.iterdir())
            if before_cancel != after_cancel:
                raise AssertionError("cancelled bom export dialog changed model directory")
            print("PASS bom-dialog-cancel", flush=True)

        if model.read_bytes() != original_model:
            raise AssertionError("model gltf was modified by export")
        if (model_dir / "fixture.bin").read_bytes() != original_bin:
            raise AssertionError("model bin was modified by export")
        if bom_path.read_bytes() != original_bom:
            raise AssertionError("BOM JSON was modified by export")
        print("PASS tree-and-flat-csv", flush=True)

        # Existing files and non-CSV targets must be preserved.
        existing = temp_root / "existing.csv"
        existing.write_bytes(b"keep,me\r\n")
        expect_failure(
            viewer, model, temp_root,
            "bom_export tree " + quote_path(existing), "existing-csv")
        if existing.read_bytes() != b"keep,me\r\n":
            raise AssertionError("existing CSV was overwritten")
        expect_failure(
            viewer, model, temp_root,
            "bom_export_dialog tree", "dialog-existing-csv",
            env={"CTEST_SAVE_BOM_DIALOG_FILE": str(existing)})
        if existing.read_bytes() != b"keep,me\r\n":
            raise AssertionError("existing CSV was overwritten by dialog export")

        wrong_ext = temp_root / "out.txt"
        expect_failure(
            viewer, model, temp_root,
            "bom_export tree " + quote_path(wrong_ext), "wrong-extension")
        if wrong_ext.exists():
            raise AssertionError("non-CSV target was created")

        folder = temp_root / "folder.csv"
        folder.mkdir()
        expect_failure(
            viewer, model, temp_root,
            "bom_export flat " + quote_path(folder), "directory-target")
        if not folder.is_dir():
            raise AssertionError("existing directory .csv target was removed")

        expect_failure(
            viewer, model, temp_root,
            "bom_export tree " + quote_path(model), "model-as-target")
        if model.read_bytes() != original_model:
            raise AssertionError("model was modified when used as export target")

        bad_view_csv = temp_root / "bad-view.csv"
        expect_failure(
            viewer, model, temp_root,
            "bom_export flattened " + quote_path(bad_view_csv), "bad-view")
        if bad_view_csv.exists():
            raise AssertionError("invalid view created a CSV file")

        bad_args_csv = temp_root / "bad-args.csv"
        expect_failure(
            viewer, model, temp_root,
            "bom_export tree " + quote_path(bad_args_csv) + " extra", "bad-args")
        if bad_args_csv.exists():
            raise AssertionError("invalid arguments created a CSV file")
        print("PASS existing-files-and-path-safety", flush=True)

        # Missing and corrupted BOM files must not break viewing.
        bom_path.unlink()
        run_viewer(
            viewer, model, temp_root, ["bom_panel on"], name="panel-missing-bom")
        missing_dialog_base = temp_root / "无清单 导出"
        expect_failure(
            viewer, model, temp_root,
            "bom_export_dialog tree", "dialog-missing-bom",
            env={"CTEST_SAVE_BOM_DIALOG_FILE": str(missing_dialog_base)})
        if Path(str(missing_dialog_base) + ".csv").exists():
            raise AssertionError("missing BOM created a CSV file via dialog")
        expect_failure(
            viewer, model, temp_root,
            "bom_export tree " + quote_path(temp_root / "missing.csv"),
            "missing-bom")
        if (temp_root / "missing.csv").exists():
            raise AssertionError("missing BOM created a CSV file")
        run_viewer(viewer, model, temp_root, commands=None, name="missing-view")
        print("PASS missing-bom", flush=True)

        bom_path.write_text("<<<not json", encoding="utf-8")
        expect_failure(
            viewer, model, temp_root,
            "bom_export flat " + quote_path(temp_root / "corrupt.csv"),
            "corrupt-bom")
        if (temp_root / "corrupt.csv").exists():
            raise AssertionError("corrupt BOM created a CSV file")
        run_viewer(viewer, model, temp_root, commands=None, name="corrupt-view")
        print("PASS corrupt-bom", flush=True)

        invalid_cases = []

        def add_invalid(name, mutate):
            data = make_bom()
            mutate(data)
            invalid_cases.append((name, data))

        add_invalid("schema", lambda d: d.update(schema=2))
        add_invalid("density-zero", lambda d: d["flat"][0].update(density=0))
        add_invalid("density-negative", lambda d: d["flat"][0].update(density=-1))
        add_invalid("density-type", lambda d: d["rows"][1].update(density="7850"))
        add_invalid("quantity-type", lambda d: d["rows"][1].update(quantity="1"))
        add_invalid("quantity-zero", lambda d: d["flat"][1].update(quantity=0))
        add_invalid("missing-over-quantity",
                    lambda d: d["flat"][0].update(missing_geometry=4))
        add_invalid("depth-jump", lambda d: d["rows"][1].update(depth=3))
        add_invalid("flat-kind", lambda d: d["flat"][0].update(kind="assembly"))
        add_invalid("unknown-status", lambda d: d["rows"][1].update(status="weird"))
        add_invalid("missing-field", lambda d: d["rows"][1].pop("filename"))
        add_invalid("material-type", lambda d: d["rows"][1].update(material=12))
        for name, data in invalid_cases:
            bom_path.write_text(
                json.dumps(data, ensure_ascii=False), encoding="utf-8")
            out = temp_root / (name + ".csv")
            expect_failure(
                viewer, model, temp_root,
                "bom_export tree " + quote_path(out), name)
            if out.exists():
                raise AssertionError(f"{name}: invalid BOM created a CSV file")
        print("PASS invalid-bom-rejected", flush=True)

    print("ALL PASS", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
