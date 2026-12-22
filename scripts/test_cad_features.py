#!/usr/bin/env python3
"""Exercise analytic CAD snapping through actual camera picks. Requires OCCT DRAWEXE."""
from pathlib import Path
import argparse
import math
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def render(viewer, directory, model, commands, focus=0):
    script = directory / "commands.txt"
    script.write_text("measure_mode distance\nmeasure_units mm\n" + commands +
                      "\nmeasure_report\n", encoding="utf-8")
    run = subprocess.run([viewer, model, "--resolution=800,800", "--grid=false",
                          "--filename=false", "--loading-progress=false",
                          f"--camera-position={focus},0,104", f"--camera-focal-point={focus},0,4",
                          "--camera-view-up=0,1,0", "--camera-view-angle=30",
                          "--camera-orthographic=false", f"--command-script={script}",
                          f"--output={directory / 'result.png'}"], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, timeout=60)
    assert run.returncode == 0, run.stdout[-1000:]
    return run.stdout


def check(viewer, directory):
    box = directory / "box.step"
    subprocess.run(["DRAWEXE", "-b"], input="pload ALL\nbox a -10 -5 0 20 10 4\n"
                   "stepwrite a a box.step\nexit\n", text=True, cwd=directory,
                   check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=45)
    original = box.read_bytes()
    enable = "measure_snap_feature on\n"
    points = "measure_pick 254 329\nmeasure_pick 403 329"
    output = render(viewer, directory, box, enable + points)
    for expected in ("-10.000, -5.000, 4.000", "0.000, -5.000, 4.000",
                     "解析端点", "解析中点", "距离：10.000 mm"):
        assert expected in output, output[-800:]
    for toggle in ("", enable + "measure_snap_feature off\n"):
        output = render(viewer, directory, box, toggle + points)
        assert "解析端点" not in output and "解析中点" not in output, output[-800:]
    output = render(viewer, directory, box, enable + "measure_pick 470 329\nmeasure_pick 470 471")
    assert output.count("解析直线") >= 2 and "距离：10.000 mm" in output, output[-800:]
    assert original == box.read_bytes()
    pair = ROOT / "testing/measurements/pair.step"
    rim = "measure_pick 300 400\nmeasure_pick 500 400"
    output = render(viewer, directory, pair, enable + rim, 12)
    assert output.count("解析圆弧") >= 2, output[-700:]
    for i, center in enumerate((0, 24), 1):
        match = re.search(rf"P{i}: ([-.0-9]+), ([-.0-9]+), ([-.0-9]+)", output)
        assert match, output[-700:]
        x, y, z = map(float, match.groups())
        assert abs(math.hypot(x - center, y) - 5.123456) < 0.001 and z == 4, match.groups()
    output = render(viewer, directory, pair, enable + "measure_snap_center on\n" + rim, 12)
    assert "距离：24.000 mm" in output and "解析圆心" in output, output[-700:]
    print("PASS endpoint, midpoint, line, circle, center priority and default-off snapping")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--viewer", type=Path, default=ROOT / "bin/f3d-clip")
    with tempfile.TemporaryDirectory() as temp:
        check(parser.parse_args().viewer, Path(temp))
