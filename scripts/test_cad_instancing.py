#!/usr/bin/env python3
"""Compare GPU instancing with individual draws on a generated assembly or a real glTF."""
import argparse
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import tempfile

from PIL import Image, ImageChops, ImageStat

from test_mass_properties import ROOT, box_matrix, write_box_gltf


def generate(directory):
    model, _ = write_box_gltf(directory, "grid", box_matrix(0, 0, 0, 1, 1, 1))
    doc = json.loads(model.read_text())
    doc["nodes"] = [
        {"name": f"Box {i}", "mesh": 0,
         "matrix": box_matrix((i % 20) * 2, (i // 20) * 2, 0, 1, 1, 1, (i * 17) % 90)}
        for i in range(400)
    ]
    doc["scenes"][0]["nodes"] = list(range(400))
    model.write_text(json.dumps(doc))
    return model


def render(directory, viewer, model, mode, name, commands, extra):
    script = directory / "commands.txt"
    script.write_text(commands)
    target = directory / f"{name}-{mode}.png"
    env = dict(os.environ, F3D_CAD_INSTANCING=str(mode), F3D_CAD_LOD="0")
    env["F3D_CAD_CULL"] = "1" if name == "zoom" else "2"
    run = subprocess.run(
        [viewer, model, "--resolution=1280,800", "--grid=false", "--filename=false",
         "--loading-progress=false", "--verbose=debug", *extra,
         f"--command-script={script}", f"--output={target}"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100, text=True, env=env)
    target.with_suffix(".log").write_text(run.stdout)
    assert run.returncode == 0 and target.is_file(), run.stdout[-900:]
    assert "Shader failed" not in run.stdout and "ERR|" not in run.stdout, run.stdout[-900:]
    return Image.open(target).convert("RGB"), run.stdout


def check(directory, viewer, model, name, commands, extra=()):
    (ref, base), (gpu, enabled) = [
        render(directory, viewer, model, mode, name, commands, extra) for mode in (0, 1)]
    delta = ImageChops.difference(ref, gpu)
    error = max(ImageStat.Stat(delta).mean)
    changed = sum(delta.convert("L").histogram()[10:])
    print(f"{name} mean error {error:.5f}, {changed} pixels changed by >= 10", flush=True)
    assert error < 0.15 and changed < ref.width * ref.height * 0.001
    if name == "zoom":
        assert "F3D_CAD_CULL: culled" in enabled
        assert "F3D_CAD_INSTANCING: batched" not in enabled
        assert delta.getbbox() is None
    if "benchmark_cad" in commands:
        hits = []
        for log in (base, enabled):
            row = json.loads(log.split("BENCHMARK_CAD ")[-1].splitlines()[0])
            print("median render ms", round(statistics.median(row["frames_ms"]), 3))
            hits.append([(p["hit"], p.get("position")) for k in ("cold", "warm")
                         for p in row["picking"][k]])
        assert hits[0] == hits[1] and any(hit for hit, _ in hits[0])
        assert "F3D_CAD_INSTANCING: batched" not in base
        match = re.search(r"F3D_CAD_INSTANCING: batched (\d+) actors into (\d+)", enabled)
        assert match and int(match[1]) > int(match[2]) > 0, enabled[-550:]
        print(match[0])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("model", nargs="?", type=Path)
    parser.add_argument("--viewer", type=Path, default=ROOT / "bin/f3d-clip")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        directory = args.output or Path(tmp)
        directory.mkdir(parents=True, exist_ok=True)
        model = args.model or generate(directory)
        check(directory, args.viewer, model, "rotate", "benchmark_cad 36 4 4 2.0\n")
        check(directory, args.viewer, model, "zoom", "\n", ["--camera-view-angle=5"])
        check(directory, args.viewer, model, "clip", "clip_axis +x\nclip_cap on\n")
        check(directory, args.viewer, model, "edges", "\n",
              ["--edges=true"])


if __name__ == "__main__":
    main()
