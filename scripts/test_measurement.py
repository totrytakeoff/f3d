#!/usr/bin/env python3
"""Exercise measurement math, rendered UI and real model-ray picks."""

import argparse
from pathlib import Path
import subprocess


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
        "gap": (["measure_mode gap", "measure_units mm", "measure_pick 380 500",
                 "measure_pick 720 500"], ["距离：7.000 mm", "结果点 A：", "Block A", "Block B"]),
        "rim": (["measure_mode rim", "measure_units mm", "measure_pick 1059 500"],
                ["直径：10.000 mm", "圆心：22.000, 0.000, 10.000 mm"]),
        "vertex-snap": (["measure_mode distance", "measure_units mm",
                         "measure_pick 282 402", "measure_pick 818 598"],
                        ["距离：28.792 mm", "P1: -22.000, -5.000, 10.000 [网格顶点]",
                         "P2: 5.000, 5.000, 10.000 [网格顶点]"]),
        "pause-preserves-result": (["measure_mode distance", "measure_units mm",
                                    "measure_point 0 0 0", "measure_point 3 4 0", "measure"],
                                   ["距离：5.000 mm"]),
    }
    for name, (commands, expected) in cases.items():
        script = output / (name + ".txt")
        script.write_text("\n".join([*commands, "measure_report"]) + "\n")
        log = output / (name + ".log")
        with log.open("w") as stream:
            subprocess.run([args.viewer, str(root / "testing/measurements/fixture.gltf"),
                            "--camera-index=0", "--resolution=1600,1000", "--grid=false",
                            "--filename=false", "--loading-progress=false",
                            "--command-script=" + str(script),
                            "--output=" + str(output / (name + ".png"))],
                           stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=60)
        text = log.read_text()
        for fragment in expected:
            if fragment not in text:
                raise AssertionError(f"{name}: missing {fragment!r}; see {log}")
        print(f"PASS {name}", flush=True)


if __name__ == "__main__":
    main()
