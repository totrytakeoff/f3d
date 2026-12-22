#!/usr/bin/env python3
"""Validate measured clipping loops for STEP tubes and transformed display meshes."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import tempfile

from test_mass_properties import ROOT, box_matrix, write_box_gltf


def check(viewer, directory):
    def run(model, commands, reject=None):
        path = directory / "commands.txt"
        path.write_text(commands + "\n")
        proc = subprocess.run([viewer, model, "--resolution=640,480",
                               f"--command-script={path}", f"--output={directory / 'view.png'}"],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, timeout=60)
        rows = [json.loads(line) for line in proc.stdout.splitlines()
                if line.startswith("{") and "area_mm2" in line]
        if reject:
            assert proc.returncode >= 0 and reject in proc.stdout and not rows, proc.stdout[-700:]
            return
        assert proc.returncode == 0 and rows, proc.stdout[-700:]
        for row in rows:
            assert row["geometry_source"] == "display_mesh"
            assert row["closed_loop_count"] == len(row["loops"])
            assert math.isclose(row["area_mm2"], sum((-1 if loop["hole"] else 1) * loop["area_mm2"]
                                                     for loop in row["loops"]))
            assert math.isclose(row["perimeter_mm"], sum(loop["perimeter_mm"] for loop in row["loops"]))
        return rows

    tube = ROOT / "testing/measurements/pair.step"
    horizontal = "clip_axis -z\nclip_origin 12 0 2\n"
    first, flipped = run(tube, horizontal + "clip_measure\nclip_flip\nclip_cap on\nclip_measure 1")
    for row in (first, flipped):
        assert row["complete"] and row["instance_count"] == 2 and row["closed_loop_count"] == 4
        assert sum(loop["hole"] for loop in row["loops"]) == 2
        # Mesh tessellation error is expected relative to the ideal circles.
        assert math.isclose(row["area_mm2"], 2 * math.pi * (100 - 5.123456**2), rel_tol=0.01)
        assert math.isclose(row["perimeter_mm"], 4 * math.pi * (10 + 5.123456), rel_tol=0.01)
    run(tube, "clip_measure", "剖切未启用")
    run(tube, horizontal + "clip_measure 2", "第二剖面未启用")
    run(tube, horizontal + "clip_origin 12 0 20\nclip_measure", "闭环")

    model, _ = write_box_gltf(directory, "box", box_matrix(0, 0, 0, 10, 20, 4, 30))
    section = "clip_axis +z\nclip_origin 0 0 2\n"
    run(model, section + "clip_measure", "单位未知")
    doc = json.loads(model.read_text())
    doc["nodes"].append(dict(mesh=0, matrix=box_matrix(0, 0, 0, 5, 10, 4, 30)))
    doc["scenes"][0]["nodes"].append(1)
    model.write_text(json.dumps(doc))
    rows = run(model, section + "measure_units mm\nclip_measure\nmeasure_units cm\nclip_measure")
    assert len(rows) == 2
    for scale, row in zip((1, 10), rows):
        assert row["complete"] and row["instance_count"] == 2 and not any(
            loop["hole"] for loop in row["loops"])
        assert math.isclose(row["area_mm2"], 250 * scale**2, rel_tol=1e-6), row
        assert math.isclose(row["perimeter_mm"], 90 * scale, rel_tol=1e-6), row
    doc["accessors"][1]["count"] -= 6
    model.write_text(json.dumps(doc))
    run(model, section + "measure_units mm\nclip_measure", "开口或非流形")
    fixture = ROOT / "testing/measurements/fixture.gltf"
    mixed = json.loads(fixture.read_text())
    mixed["accessors"][1]["count"] -= 6
    bad_part = directory / "mixed.gltf"
    bad_part.write_text(json.dumps(mixed))
    (directory / "fixture.bin").write_bytes(fixture.with_suffix(".bin").read_bytes())
    partial, = run(bad_part, "measure_units mm\nclip_axis -z\nclip_origin 0 0 5\nclip_measure")
    assert partial["partial"] and not partial["complete"] and partial["warnings"]
    assert partial["open_loop_components"] and partial["closed_loop_count"] > 0
    print("PASS holes, orientation, transformed overlapping instances, units and invalid sections")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--viewer", type=Path, default=ROOT / "bin/f3d-clip")
    with tempfile.TemporaryDirectory() as tmp:
        check(parser.parse_args().viewer, Path(tmp))
