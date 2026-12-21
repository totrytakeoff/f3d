#!/usr/bin/env python3
"""Compare STEP surface gaps with analytic answers and separate solid volumes.

Run with python3 -B scripts/test_step_surface_reference.py (requires DRAWEXE).
The viewer currently supplies the surface result. The solid intersection volume
is an independent reference produced by OCCT DRAW, not a viewer capability.
"""

import argparse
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
    check(float(result[1]), volume, f"{name} common volume")

    script = directory / f"{name}.txt"
    clip = "clip_axis -z\nclip_origin 0 0 0\n" if clipped else ""
    script.write_text(f"measure_mode gap\nmeasure_pick {first[0]} {first[1]}\n"
                      f"{clip}measure_pick {second[0]} {second[1]}\nmeasure_report\n",
                      encoding="utf-8")
    x, y, z = focus
    log = subprocess.run([
        str(viewer), str(model), "--resolution=800,800",
        f"--camera-position={x},{y},{z+100}", f"--camera-focal-point={x},{y},{z}",
        "--camera-view-up=0,1,0", "--camera-view-angle=30", "--camera-orthographic=false",
        f"--command-script={script}", f"--output={directory / (name + '.png')}"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        timeout=60, check=True).stdout
    measured = re.search(rf"距离：({NUMBER}) mm", log)
    if not measured or "几何来源：OCCT 曲面" not in log:
        raise AssertionError(f"{name}: missing OCCT surface result\n{log}")
    check(float(measured[1]), gap, f"{name} gap")
    print(f"PASS {name}: viewer gap {gap} mm, DRAW common volume {volume} mm³")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--viewer", type=Path, default=ROOT / "bin/f3d-clip")
    parser.add_argument("--draw", default="DRAWEXE")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="f3d-step-reference-") as root:
        for case in cases():
            run_case(args.draw, args.viewer.resolve(), Path(root), case)


if __name__ == "__main__":
    main()
