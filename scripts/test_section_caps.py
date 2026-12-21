#!/usr/bin/env python3
"""Run under Xvfb with Pillow and a local build of f3d-clip."""

import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "testing/measurements"


def render(folder, model, commands):
    script = folder / "clip.txt"
    script.write_text(commands + "\n")
    target = folder / "view.png"
    target.unlink(missing_ok=True)
    camera = ["--camera-index=0", "--resolution=1600,1000"]
    if model.suffix == ".step":
        camera = ["--resolution=800,800", "--camera-position=12,0,102",
                  "--camera-focal-point=12,0,2", "--camera-view-up=0,1,0",
                  "--camera-view-angle=30", "--camera-orthographic=false"]
    subprocess.run([ROOT / "bin/f3d-clip", model, *camera, "--grid=false", "--filename=false",
                    f"--command-script={script}", f"--output={target}"], check=True, timeout=45)
    with Image.open(target) as image:
        return image.convert("RGB")


def check_section(folder, model, commands, filled, empty):
    base = render(folder, model, commands)
    capped = render(folder, model, commands + "\nclip_cap on")
    for x, y in filled + empty:
        for i in range(x - 2, x + 3):
            for j in range(y - 2, y + 3):
                before = base.getpixel((i, j))
                after = capped.getpixel((i, j))
                changed = max(abs(a - b) for a, b in zip(before, after)) > 20
                if changed != ((x, y) in filled):
                    raise AssertionError(f"{model.name} at {i},{j}: {before} -> {after}")
    print(f"PASS {model.name} closed sections and gaps")


def main(folder):
    step = FIXTURES / "pair.step"
    commands = "clip_axis -z\nclip_origin 12 0 2"
    check_section(folder, step, commands, [(330, 400), (471, 400), (221, 508), (579, 292)],
                  [(221, 400), (579, 400), (400, 400)])
    for action in ["clip_cap off", "clip_flip", "clip_origin 12 0 10", "clip_axis off"]:
        base = render(folder, step, f"{commands}\n{action}")
        result = render(folder, step, f"{commands}\nclip_cap on\n{action}")
        if base.tobytes() != result.tobytes():
            raise AssertionError(f"Unexpected visible cap after {action}")
        print(f"PASS {action}")

    model = FIXTURES / "fixture.gltf"
    commands = "clip_axis -z\nclip_origin 0 0 5"
    check_section(folder, model, commands, [(380, 500), (720, 500), (1290, 500)],
                  [(1160, 500), (530, 500)])
    shutil.copy(FIXTURES / "fixture.bin", folder)
    data = json.loads(model.read_text())
    # A second instance of the same mesh, scaled about the center of block A.
    data["scenes"][0]["nodes"].append(len(data["nodes"]))
    data["nodes"].append(dict(mesh=0, scale=[0.5] * 3, translation=[-8.5, 0, 2.5]))
    nested = folder / "nested.gltf"
    nested.write_text(json.dumps(data))
    check_section(folder, nested, commands, [(380, 500), (450, 500)], [(530, 500)])
    data = json.loads(model.read_text())
    data["accessors"][1]["count"] -= 6  # Omit a side of block A.
    opened = folder / "open.gltf"
    opened.write_text(json.dumps(data))
    check_section(folder, opened, commands, [(720, 500)], [(380, 500)])


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
