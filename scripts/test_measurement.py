#!/usr/bin/env python3
"""Exercise measurement math, rendered UI and real model-ray picks."""

import argparse
import json
import shutil
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_sw_conversion import (
    PAIR_STEP, export_step_gltf, find_tess_binary, make_fixture)


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument("--viewer", default=str(root / "bin/f3d-clip"))
    parser.add_argument("--output", default=str(root / "validation/measurement"))
    parser.add_argument("--skip-core", action="store_true")
    args = parser.parse_args()
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    if not args.skip_core:
        binary = output / "test-tools"
        subprocess.run(["c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-I",
                        str(root / "vtkext/private/module"),
                        str(root / "scripts/TestMeasurementTools.cxx"),
                        str(root / "vtkext/private/module/F3DMeasurementTools.cxx"),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    cases = {
        "distance": (["measure_mode distance", "measure_units mm cm",
                      "measure_point 0 0 10", "measure_point 30 40 10"], ["距离：5.000 cm"]),
        "angle": (["measure_mode angle", "measure_units mm", "measure_point 3 0 10",
                   "measure_point 0 0 10", "measure_point 0 4 10"], ["夹角：90.000 °"]),
        "circle": (["measure_mode circle", "measure_units mm", "measure_point 27 0 10",
                    "measure_point 22 5 10", "measure_point 17 0 10"],
                   ["直径：10.000 mm", "圆心：22.000, 0.000, 10.000 mm"]),
        "planes": (["measure_mode planes", "measure_units mm",
                    "measure_plane 0 0 0 0 0 1", "measure_plane 100 100 7 0 0 -1"],
                   ["距离：7.000 mm", "夹角：0.000 °"]),
        "point-plane": (["measure_mode point_plane", "measure_units mm", "measure_point 0 0 7",
                         "measure_plane 2 1 0 0 0 1"], ["垂直距离：7.000 mm"]),
        "gap": (["measure_mode gap", "measure_units mm", "measure_pick 380 500",
                 "measure_pick 720 500"], ["距离：7.000 mm", "结果点 A：", "Block A", "Block B"]),
        "rim": (["measure_mode rim", "measure_units mm", "measure_pick 1059 500"],
                ["直径：10.000 mm", "圆心：22.000, 0.000, 10.000 mm", "几何来源：显示网格"]),
        "vertex-snap": (["measure_mode distance", "measure_units mm",
                         "measure_pick 282 402", "measure_pick 818 598"],
                        ["距离：28.792 mm", "P1: -22.000, -5.000, 10.000 [网格顶点]",
                         "P2: 5.000, 5.000, 10.000 [网格顶点]"]),
        "pause-preserves-result": (["measure_mode distance", "measure_units mm",
                                    "measure_point 0 0 0", "measure_point 3 4 0", "measure"],
                                   ["距离：5.000 mm"]),
    }
    fixture = root / "testing/measurements/fixture.gltf"
    pair = json.loads(fixture.read_text())
    pair["nodes"].append({"name": "Tube B", "mesh": 2, "translation": [-36, 0, 0]})
    pair["scenes"][0]["nodes"] = [2, 3, len(pair["nodes"]) - 1]
    pair["buffers"][0]["uri"] = "pair.bin"
    shutil.copyfile(fixture.with_suffix(".bin"), output / "pair.bin")
    (output / "pair.gltf").write_text(json.dumps(pair))
    cases["hole-center"] = (["measure_mode hole_center", "measure_units mm",
                             "measure_pick 1059 500", "measure_pick 339 500"],
                            ["中心距：36.000 mm", "轴线夹角：0.000 °", "Tube B"])
    cases["cad-rim"] = (["measure_mode rim", "measure_units mm", "measure_pick 300 400"],
                        ["直径：10.247 mm", "几何来源：OCCT 解析圆边"])
    cases["cad-pair"] = (["measure_mode hole_center", "measure_units mm",
                          "measure_pick 300 400", "measure_pick 500 400"],
                         ["中心距：24.000 mm", "P2: 24.000, 0.000, 4.000 [解析圆心]",
                          "几何来源：OCCT 解析圆边"])
    default_camera = ("--camera-index=0", "--resolution=1600,1000")
    cad_camera = ("--resolution=800,800", "--camera-position=12,0,104",
                  "--camera-focal-point=12,0,4", "--camera-view-up=0,1,0",
                  "--camera-view-angle=30", "--camera-orthographic=false")

    def run_case(name, model, commands, expected, camera=default_camera, forbidden=()):
        script = output / (name + ".txt")
        script.write_text("\n".join([*commands, "measure_report"]) + "\n")
        log = output / (name + ".log")
        with log.open("w") as stream:
            subprocess.run([args.viewer, str(model), *camera, "--grid=false",
                            "--filename=false", "--loading-progress=false",
                            "--command-script=" + str(script),
                            "--output=" + str(output / (name + ".png"))],
                           stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=60)
        text = log.read_text()
        for fragment in expected:
            if fragment not in text:
                raise AssertionError(f"{name}: missing {fragment!r}; see {log}")
        for fragment in forbidden:
            if fragment in text:
                raise AssertionError(f"{name}: unexpected {fragment!r}; see {log}")
        print(f"PASS {name}", flush=True)

    for name, (commands, expected) in cases.items():
        model = output / "pair.gltf" if name == "hole-center" else fixture
        camera = default_camera
        if name.startswith("cad-"):
            model = fixture.with_name("pair.step")
            camera = cad_camera
        run_case(name, model, commands, expected, camera)

    # SolidWorks-converted B-Rep glTF: analytic OCCT circles attached per primitive.
    tess_bin = find_tess_binary()
    if tess_bin is None:
        print("SKIP cad-gltf cases: f3d-step-tess build unavailable", flush=True)
    else:
        cad_dir = output / "cad"
        cad_pair = cad_dir / "pair.gltf"
        export_step_gltf(PAIR_STEP, cad_pair, tess_bin)
        sw_camera = ("--resolution=800,800", "--camera-position=12,104,0",
                     "--camera-focal-point=12,4,0", "--camera-view-up=0,0,-1",
                     "--camera-view-angle=30", "--camera-orthographic=false")
        analytic = ["几何来源：OCCT 解析圆边；", "输入单位：mm"]
        no_analytic = ["网格拟合", "显示网格"]

        run_case("cad-gltf-rim", cad_pair,
                 ["measure_mode rim", "measure_pick 300 400"],
                 ["直径：10.247 mm", "圆心：0.000, 4.000, 0.000 mm", *analytic],
                 sw_camera, forbidden=no_analytic)
        run_case("cad-gltf-pair", cad_pair,
                 ["measure_mode hole_center", "measure_pick 300 400",
                  "measure_pick 500 400"],
                 ["中心距：24.000 mm", "P1: 0.000, 4.000, 0.000 [解析圆心]",
                  "P2: 24.000, 4.000, 0.000 [解析圆心]", *analytic],
                 sw_camera, forbidden=no_analytic)

        # Two nodes share one mesh; the second instance is translated by 48 mm in X.
        document = json.loads(cad_pair.read_text(encoding="utf-8"))
        document["nodes"] = [
            {"name": "pair", "mesh": 0},
            {"name": "pair shifted", "mesh": 0, "translation": [48, 0, 0]},
        ]
        document["scenes"][0]["nodes"] = [0, 1]
        instance_path = cad_dir / "instance.gltf"
        instance_path.write_text(json.dumps(document), encoding="utf-8")
        instance_camera = ("--resolution=800,800", "--camera-position=60,104,0",
                           "--camera-focal-point=60,4,0", "--camera-view-up=0,0,-1",
                           "--camera-view-angle=30", "--camera-orthographic=false")
        run_case("cad-gltf-instance-rim", instance_path,
                 ["measure_mode rim", "measure_pick 300 400"],
                 ["直径：10.247 mm", "圆心：48.000, 4.000, 0.000 mm", *analytic],
                 instance_camera, forbidden=no_analytic)
        run_case("cad-gltf-instance-pair", instance_path,
                 ["measure_mode hole_center", "measure_pick 300 400",
                  "measure_pick 500 400"],
                 ["中心距：24.000 mm", "P2: 72.000, 4.000, 0.000 [解析圆心]", *analytic],
                 instance_camera, forbidden=no_analytic)

        # Ordinary generator: same geometry/value, but mesh fitting only.
        plain = json.loads(cad_pair.read_text(encoding="utf-8"))
        plain["asset"]["generator"] = "plain glTF test"
        plain_path = cad_dir / "plain.gltf"
        plain_path.write_text(json.dumps(plain), encoding="utf-8")
        run_case("cad-gltf-plain", plain_path,
                 ["measure_mode rim", "measure_pick 300 400"],
                 ["直径：10.247", "几何来源：显示网格；", "输入单位：模型单位"],
                 sw_camera, forbidden=["OCCT 解析圆边"])

        # Missing extras on our generator fall back to the display mesh.
        missing = json.loads(cad_pair.read_text(encoding="utf-8"))
        for mesh in missing["meshes"]:
            for primitive in mesh["primitives"]:
                primitive.pop("extras", None)
        missing_path = cad_dir / "missing-extras.gltf"
        missing_path.write_text(json.dumps(missing), encoding="utf-8")
        run_case("cad-gltf-missing-extras", missing_path,
                 ["measure_mode hole_center", "measure_pick 300 400",
                  "measure_pick 500 400"],
                 ["中心距：24.000 mm", "P2: 24.000, 4.000, ", "[圆孔圆心]",
                  "几何来源：显示网格；", "输入单位：mm"],
                 sw_camera, forbidden=["OCCT", "解析圆心"])

        # One malformed primitive extras must degrade without affecting the shared mesh.
        bad = json.loads(cad_pair.read_text(encoding="utf-8"))
        bad["meshes"][0]["primitives"][0]["extras"] = {
            "f3dOcctCirclesV1": [[0, 0, 0, 1, 0, 0, 1, 0, 0]],
        }
        bad_path = cad_dir / "bad-extras.gltf"
        bad_path.write_text(json.dumps(bad), encoding="utf-8")
        run_case("cad-gltf-bad-extras", bad_path,
                 ["measure_mode rim", "measure_pick 300 400"],
                 ["直径：10.247", "几何来源：显示网格；", "输入单位：mm"],
                 sw_camera, forbidden=["OCCT", "解析圆心"])

    # Unit detection from glTF generator, using a synthetic SLDPRT converted by the real converter.
    sw_dir = output / "中文目录"
    sw_dir.mkdir(parents=True, exist_ok=True)
    source = sw_dir / "fixture.SLDPRT"
    make_fixture(source)
    sw_model = sw_dir / "sw.gltf"
    subprocess.run([sys.executable, "-B", str(root / "payload/usr/share/f3d-clip/sw_convert.py"),
                    str(source), str(sw_model), "--mode=auto", "--appearance=0"],
                   check=True, timeout=60)
    assert json.loads(sw_model.read_text(encoding="utf-8"))["asset"]["generator"] == (
        "f3d-clip sw_convert (native OpenSW)")
    run_case("units-sw-convert",
             sw_model,
             ["measure_mode distance", "measure_point 0 0 0", "measure_point 3 4 0"],
             ["距离：5.000 mm", "输入单位：mm"])
    run_case("units-user-override",
             sw_model,
             ["measure_units cm", "measure_mode distance",
              "measure_point 0 0 0", "measure_point 3 4 0"],
             ["距离：5.000 cm", "输入单位：cm"], forbidden=["5.000 mm"])

    base_gltf = fixture.read_text()

    legacy_dir = output / "legacy"
    legacy_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(fixture.with_suffix(".bin"), legacy_dir / "fixture.bin")
    legacy = json.loads(base_gltf)
    legacy["asset"]["generator"] = "sw_to_gltf (f3d-clip)"
    legacy["buffers"][0]["uri"] = "fixture.bin"
    legacy_path = legacy_dir / "fixture.gltf"
    legacy_path.write_text(json.dumps(legacy))
    run_case("units-legacy-generator",
             legacy_path,
             ["measure_mode distance", "measure_point 0 0 0", "measure_point 3 4 0"],
             ["距离：5.000 mm", "输入单位：mm"])

    run_case("units-plain-gltf",
             fixture,
             ["measure_mode distance", "measure_point 0 0 0", "measure_point 3 4 0"],
             ["距离：5.000 模型单位", "输入单位：模型单位"], forbidden=["5.000 mm"])

    misleading_dir = output / "misleading"
    misleading_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(fixture.with_suffix(".bin"), misleading_dir / "fixture.bin")
    misleading = json.loads(base_gltf)
    misleading["nodes"] = [
        {"name": "f3d-clip sw_convert (native OpenSW)"},
        {"name": "sw_to_gltf (f3d-clip)"},
    ] + misleading["nodes"]
    misleading["scenes"][0]["nodes"] = [0, 1] + [
        index + 2 for index in misleading["scenes"][0]["nodes"]]
    misleading["asset"]["generator"] = "f3d-clip sw_convert (native OpenSW) extra"
    misleading["buffers"][0]["uri"] = "fixture.bin"
    # Put the misleading node names before "asset" so a raw substring scan would match.
    ordered = {"nodes": misleading.pop("nodes"), "asset": misleading.pop("asset")}
    ordered.update(misleading)
    misleading_path = misleading_dir / "sw.gltf"
    misleading_path.write_text(json.dumps(ordered))
    run_case("units-misleading-gltf",
             misleading_path,
             ["measure_mode distance", "measure_point 0 0 0", "measure_point 3 4 0"],
             ["距离：5.000 模型单位", "输入单位：模型单位"], forbidden=["5.000 mm"])


if __name__ == "__main__":
    main()
