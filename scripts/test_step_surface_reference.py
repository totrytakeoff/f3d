#!/usr/bin/env python3
"""Compare STEP surface gaps with analytic answers and separate solid volumes.

Run with python3 -B scripts/test_step_surface_reference.py (requires DRAWEXE).
The viewer measures surface distance and solid intersection independently.
Compare against analytic answers and the standalone OCCT DRAW reference.
"""

import argparse
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
NUMBER = r"[-+0-9.eE]+"


def check(actual, expected, label):
    if not math.isclose(actual, expected, abs_tol=1e-6, rel_tol=1e-8):
        raise AssertionError(f"{label}: got {actual}, expected {expected}")


def cases():
    for name, x, gap, volume in [
        ("overlap", 5, 0, 500),
        ("thin-overlap", 9.99, 0, 1),
        ("touch", 10, 0, 0),
        ("separate", 12, 2, 0),
    ]:
        yield (name, f"box a 0 0 0 10 10 10\nbox b {x} 0 0 10 10 10",
               (10, 5, 10), (278, 400), (464, 400), gap, volume, False)
    yield ("nested", "box a -10 -10 -10 20 20 20\nbox b -5 -5 -5 10 10 10",
           (0, 0, 0), (500, 400), (400, 400), 5, 1000, True)
    # Parallel bars whose axis-aligned bounds overlap despite a 1 mm gap.
    yield ("rotated", "box a -10 -1 0 20 2 4\nbox b -10 2 0 20 2 4\n"
           "trotate a b 0 0 0 0 0 1 45", (0, 0, 4), (400, 400), (368, 432),
           1, 0, False)
    # Two strips crossing at 45 degrees. Intersection area = width² / sin(45°).
    yield ("crossed", "box a -10 -2 0 20 4 4\nbox b -10 -2 0 20 4 4\n"
           "trotate b 0 0 0 0 0 1 45", (0, 0, 4), (280, 400), (480, 480),
           0, 64 * math.sqrt(2), False)


def run_case(draw, viewer, directory, case):
    name, geometry, focus, first, second, gap, volume, clipped = case
    model = directory / f"{name}.step"
    commands = (f"pload ALL\n{geometry}\ncompound a b both\n"
                f"stepwrite a both {model.name}\nbcommon common a b\n"
                "vprops common\nexit\n")
    draw_log = subprocess.run(
        [draw, "-b"], cwd=directory, input=commands, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=45, check=True).stdout
    result = re.search(rf"Mass\s*:\s*({NUMBER})", draw_log)
    if not result or not model.is_file():
        raise AssertionError(f"{name}: DRAW failed to build reference\n{draw_log}")
    # DRAW prints the reference volume with six significant digits.
    check(float(result[1]), float(f"{volume:.6g}"), f"{name} common volume")

    script = directory / f"{name}.txt"
    clip = "clip_axis -z\nclip_origin 0 0 0\nclip_cap on\n" if clipped else ""
    mass_command = "mass_properties 7850\n" if name == "rotated" else ""
    script.write_text(f"select_pick {first[0]} {first[1]}\n"
                      f"{mass_command}{clip}select_pick {second[0]} {second[1]} toggle\n"
                      "interference_check\ninterference_check\nclip_axis off\n"
                      f"measure_mode gap\nmeasure_pick {first[0]} {first[1]}\n"
                      f"{clip}measure_pick {second[0]} {second[1]}\nmeasure_report\n",
                      encoding="utf-8")
    x, y, z = focus
    original = model.read_bytes()
    log = subprocess.run([
        str(viewer), str(model), "--resolution=800,800",
        f"--camera-position={x},{y},{z+100}", f"--camera-focal-point={x},{y},{z}",
        "--camera-view-up=0,1,0", "--camera-view-angle=30", "--camera-orthographic=false",
        f"--command-script={script}", f"--output={directory / (name + '.png')}"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        timeout=60, check=True).stdout
    if model.read_bytes() != original:
        raise AssertionError(f"{name}: source STEP changed")
    results = []
    for line in log.splitlines():
        if '"volume_mm3"' in line:
            row, _ = json.JSONDecoder().raw_decode(line[line.index("{"):])
            if "geometry_source" in row:
                assert name == "rotated" and row["geometry_source"] == "occt_solid", row
                # A 20 x 2 x 4 mm box rotated by 45 degrees about Z.
                mass = 160 * 7850e-9
                check(row["mass_kg"], mass, "rotated mass")
                inertia = row["inertia_kg_mm2"]
                for key, factor in (("ixx", 218 / 12), ("iyy", 218 / 12),
                                    ("izz", 404 / 12), ("ixy", -16.5),
                                    ("ixz", 0), ("iyz", 0)):
                    check(inertia[key], mass * factor, f"rotated {key}")
            else:
                results.append(row)
    if name == "rotated" and '"geometry_source"' not in log:
        raise AssertionError("missing rotated mass properties")
    if len(results) != 2 or results[0] != results[1]:
        raise AssertionError(f"{name}: missing or inconsistent solid results\n{log}")
    check(results[0]["volume_mm3"], volume, f"{name} viewer volume")
    relation = "containment" if name == "nested" else (
        "overlap" if volume > 0 else "no-positive-volume")
    if results[0]["relation"] != relation:
        raise AssertionError(f"{name}: expected {relation}, got {results[0]}")
    measured = re.search(rf"距离：({NUMBER}) mm", log)
    if not measured or "几何来源：OCCT 曲面" not in log:
        raise AssertionError(f"{name}: missing OCCT surface result\n{log}")
    check(float(measured[1]), gap, f"{name} gap")
    print(f"PASS {name}: gap {gap} mm, common volume {volume:g} mm³")


def check_rejections(viewer, directory):
    step = directory / "overlap.step"
    camera = ["--resolution=800,800", "--camera-position=10,5,110",
              "--camera-focal-point=10,5,10", "--camera-view-up=0,1,0",
              "--camera-view-angle=30", "--camera-orthographic=false"]
    one = "select_pick 278 400\n"
    add = "select_pick 464 400 toggle\n"
    tests = [
        ("none", "", "interference_check"),
        ("one", one, "interference_check"),
        ("toggle-off", one + add + add, "interference_check"),
        ("invalid-toggle", one + "select_pick 464 400 extra\n", "select_pick"),
        ("unknown-units", one + add + "measure_units model\n", "输入单位未知"),
        ("mesh", "measure_units mm\nselect_pick 380 500\nselect_pick 720 500 toggle\n",
         "显示网格"),
    ]
    for name, prefix, message in tests:
        model, options = step, camera
        if name == "mesh":
            model = ROOT / "testing/measurements/fixture.gltf"
            options = ["--camera-index=0", "--resolution=1600,1000"]
        script = directory / f"{name}.txt"
        script.write_text(prefix + "interference_check\n", encoding="utf-8")
        proc = subprocess.run([
            str(viewer), str(model), *options, f"--command-script={script}",
            f"--output={directory / (name + '.png')}"], stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, timeout=60)
        if proc.returncode != 1 or message not in proc.stdout or '"volume_mm3"' in proc.stdout:
            raise AssertionError(f"{name}: expected a command error\n{proc.stdout}")
        print(f"PASS reject {name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--viewer", type=Path, default=ROOT / "bin/f3d-clip")
    parser.add_argument("--draw", default="DRAWEXE")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="f3d-step-reference-") as root:
        for case in cases():
            run_case(args.draw, args.viewer.resolve(), Path(root), case)
        check_rejections(args.viewer.resolve(), Path(root))


if __name__ == "__main__":
    main()
