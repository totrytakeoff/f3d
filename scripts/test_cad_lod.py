#!/usr/bin/env python3
"""Linux UI regression test for F3D_CAD_LOD with a real EGA panorama glTF.

The input model should be a real EGA panorama glTF containing enough small
parts (for example a full EGA assembly with many small components).  The LOD
path only activates for large scenes with enough actors, and it only skips
parts that project to a small screen-space area, so a model with too few
parts or only large parts will not exercise the feature.

The test runs inside a private Xvfb display (``xvfb-run -a -s
'-screen 0 1280x800x24'``), opens the same file with F3D_CAD_LOD=0 and
F3D_CAD_LOD=1, performs the same real mouse drag with xdotool in both runs,
and checks that:

* pre-drag and post-drag screenshots are identical between the two modes;
* the mid-drag screenshot differs, proving LOD culling changed rendering;
* the F3D_CAD_LOD=1 log reports more than zero skipped main-pass props.

Usage:
    python3 scripts/test_cad_lod.py [path/to/panorama.gltf]

A relative input path is resolved against the repository root first, then
against the current working directory.  The default sample is
validation/cc/egabom2/sw.gltf.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_GLTF = "validation/cc/egabom2/sw.gltf"
XVFB_SENTINEL = "_F3D_CAD_LOD_TEST_PRIVATE_XVFB"


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Reproducible Linux UI regression for F3D_CAD_LOD. "
            "The glTF must be a real EGA panorama sample with enough small parts "
            "for LOD skipping to trigger while dragging."
        ),
        epilog=(
            "Sample requirement: use a real EGA panorama glTF with enough small parts "
            "(for example validation/cc/egabom2/sw.gltf). A scene with too few actors "
            "or only large actors will not skip any props with F3D_CAD_LOD=1 and the "
            "test will fail. The run uses a private Xvfb display and never touches the "
            "user's desktop."
        ),
    )
    parser.add_argument(
        "gltf",
        nargs="?",
        default=DEFAULT_GLTF,
        help=f"real EGA panorama glTF path (default: {DEFAULT_GLTF})",
    )
    return parser.parse_args(argv)


def resolve_gltf(raw: str) -> Path:
    path = Path(raw).expanduser()
    if not path.is_absolute():
        root_candidate = ROOT / path
        cwd_candidate = Path.cwd() / path
        if root_candidate.exists() or not cwd_candidate.exists():
            path = root_candidate
        else:
            path = cwd_candidate
    path = path.resolve()
    if not path.is_file():
        raise SystemExit(f"glTF file not found: {path}")
    return path


def launch_in_private_xvfb() -> None:
    if shutil.which("xvfb-run") is None:
        raise SystemExit("xvfb-run is required but was not found in PATH")
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env[XVFB_SENTINEL] = "1"
    command = [
        "xvfb-run",
        "-a",
        "-s",
        "-screen 0 1280x800x24",
        sys.executable,
        str(Path(__file__).resolve()),
        *sys.argv[1:],
    ]
    os.execvpe(command[0], command, env)


def xdotool(args: list[str], *, timeout: float = 15.0, check: bool = True):
    return subprocess.run(
        ["xdotool", *args],
        check=check,
        timeout=timeout,
        capture_output=True,
        text=True,
    )


def wait_for_window(filename: str, viewer: subprocess.Popen, log_path: Path) -> str:
    pattern = re.escape(filename)
    search = subprocess.Popen(
        ["xdotool", "search", "--sync", "--onlyvisible", "--name", pattern],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    deadline = time.monotonic() + 30.0
    out = ""
    err = ""
    try:
        while True:
            if viewer.poll() is not None:
                search.kill()
                out, err = search.communicate()
                log_tail = log_path.read_text(errors="replace")[-4000:]
                raise RuntimeError(
                    f"f3d-clip exited with code {viewer.returncode} before a window "
                    f"matching /{pattern}/ appeared:\n{log_tail}"
                )
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                search.kill()
                out, err = search.communicate()
                raise RuntimeError(
                    f"timed out waiting for xdotool window matching /{pattern}/: {err.strip()}"
                )
            try:
                out, err = search.communicate(timeout=min(0.5, remaining))
                break
            except subprocess.TimeoutExpired:
                continue
        if search.returncode != 0:
            raise RuntimeError(
                f"xdotool search failed ({search.returncode}) for /{pattern}/: {err.strip()}"
            )
    finally:
        if search.poll() is None:
            search.kill()
            search.communicate()

    window_ids = out.split()
    if not window_ids:
        raise RuntimeError(f"xdotool found no visible window matching /{pattern}/")
    return window_ids[0]


def get_window_box(window_id: str) -> tuple[int, int, int, int]:
    result = xdotool(["getwindowgeometry", "--shell", window_id])
    geometry: dict[str, str] = {}
    for line in result.stdout.splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            geometry[key.strip()] = value.strip()
    try:
        x = int(geometry["X"])
        y = int(geometry["Y"])
        width = int(geometry["WIDTH"])
        height = int(geometry["HEIGHT"])
    except (KeyError, ValueError) as exc:
        raise RuntimeError(f"unexpected xdotool geometry output: {result.stdout!r}") from exc
    if width <= 0 or height <= 0:
        raise RuntimeError(f"invalid window geometry: {geometry}")
    return x, y, width, height


def grab_region(display: str, box: tuple[int, int, int, int]):
    from PIL import ImageGrab

    image = ImageGrab.grab(xdisplay=display)
    return image.crop(box)


def run_viewer(mode: str, gltf: Path, work_dir: Path) -> None:
    from PIL import Image

    log_path = work_dir / f"F3D_CAD_LOD={mode}.log"
    viewer_path = ROOT / "bin" / "f3d-clip"
    if not viewer_path.is_file():
        raise RuntimeError(f"viewer binary not found: {viewer_path}")

    env = os.environ.copy()
    env["F3D_CAD_LOD"] = mode
    command = [
        str(viewer_path),
        str(gltf),
        "--resolution=1280,800",
        "--grid=false",
        "--filename=false",
        "--loading-progress=false",
        "--verbose=debug",
    ]

    with log_path.open("w") as log_file:
        viewer = subprocess.Popen(
            command,
            cwd=str(ROOT),
            env=env,
            stdout=log_file,
            stderr=subprocess.STDOUT,
        )
    try:
        window_id = wait_for_window(gltf.name, viewer, log_path)
        time.sleep(5.0)
        if viewer.poll() is not None:
            log_tail = log_path.read_text(errors="replace")[-4000:]
            raise RuntimeError(
                f"f3d-clip exited with code {viewer.returncode} during startup:\n{log_tail}"
            )

        x, y, width, height = get_window_box(window_id)
        # Same viewport crop as the existing lodqa QA: top toolbar and right panel excluded.
        crop_box = (x, y + 55, max(x + 1, x + width - 100), y + height)
        display = os.environ["DISPLAY"]
        start = (x + round(width * 535 / 1280), y + round(height * 422 / 800))
        end = (x + round(width * 656 / 1280), y + round(height * 456 / 800))

        def snap(name: str) -> None:
            time.sleep(1.0)
            if viewer.poll() is not None:
                log_tail = log_path.read_text(errors="replace")[-4000:]
                raise RuntimeError(
                    f"f3d-clip exited with code {viewer.returncode} before {name} "
                    f"snapshot:\n{log_tail}"
                )
            image = grab_region(display, crop_box)
            image.save(work_dir / f"{mode}_{name}.png")

        xdotool(["windowfocus", window_id], check=False)
        xdotool(["mousemove", str(start[0]), str(start[1])])
        snap("pre")

        xdotool(["mousedown", "1"])
        try:
            xdotool(["sleep", "0.4"])
            xdotool(["mousemove", str(end[0]), str(end[1])])
            snap("during")
        finally:
            xdotool(["mouseup", "1"], check=False)
        snap("post")

        xdotool(["key", "ctrl+q"])
        try:
            return_code = viewer.wait(timeout=10.0)
        except subprocess.TimeoutExpired as exc:
            raise RuntimeError(f"f3d-clip did not exit after Ctrl+Q (mode {mode})") from exc
        if return_code != 0:
            log_tail = log_path.read_text(errors="replace")[-4000:]
            raise RuntimeError(
                f"f3d-clip exited with code {return_code} after Ctrl+Q (mode {mode}):\n"
                f"{log_tail}"
            )
    finally:
        if viewer.poll() is None:
            viewer.kill()
            try:
                viewer.wait(timeout=5.0)
            except subprocess.TimeoutExpired:
                pass


def compare_screenshots(work_dir: Path) -> None:
    from PIL import Image, ImageChops

    for name in ("pre", "during", "post"):
        image0 = Image.open(work_dir / f"0_{name}.png").convert("RGB")
        image1 = Image.open(work_dir / f"1_{name}.png").convert("RGB")
        if image0.size != image1.size:
            raise AssertionError(
                f"{name} screenshot sizes differ: {image0.size} vs {image1.size}"
            )
        diff = ImageChops.difference(image0, image1)
        bbox = diff.getbbox()
        changed = sum(diff.convert("L").histogram()[1:])
        print(f"{name}: bbox={bbox} changed_pixels={changed}")
        if name == "during":
            if bbox is None or changed <= 0:
                raise AssertionError(
                    "during drag screenshots are identical; F3D_CAD_LOD=1 did not "
                    "change rendering (sample may not have enough small parts)"
                )
        elif bbox is not None or changed != 0:
            raise AssertionError(
                f"{name} screenshots differ between F3D_CAD_LOD=0 and 1 "
                f"(bbox={bbox}, changed_pixels={changed})"
            )


def check_lod_log(work_dir: Path) -> None:
    log_text = (work_dir / "F3D_CAD_LOD=1.log").read_text(errors="replace")
    match = re.search(
        r"F3D_CAD_LOD:\s*skipped\s+(\d+)\s+of\s+(\d+)\s+main pass props",
        log_text,
    )
    if match is None:
        raise AssertionError(
            "F3D_CAD_LOD=1 log has no 'F3D_CAD_LOD: skipped N of M main pass props' line"
        )
    skipped = int(match.group(1))
    total = int(match.group(2))
    print(f"F3D_CAD_LOD=1 log: skipped {skipped} of {total} main pass props")
    if skipped <= 0:
        raise AssertionError(
            f"F3D_CAD_LOD=1 skipped {skipped} props; expected > 0 "
            "(sample may not have enough small parts)"
        )


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    gltf = resolve_gltf(args.gltf)

    if os.environ.get(XVFB_SENTINEL) != "1":
        launch_in_private_xvfb()
        raise AssertionError("exec into private Xvfb failed")

    if shutil.which("xdotool") is None:
        raise SystemExit("xdotool is required but was not found in PATH")
    try:
        import PIL  # noqa: F401
    except ImportError as exc:
        raise SystemExit("Pillow is required (pip install pillow)") from exc

    work_dir = Path(tempfile.mkdtemp(prefix="f3d-cad-lod-test-"))
    success = False
    try:
        for mode in ("0", "1"):
            run_viewer(mode, gltf, work_dir)
        compare_screenshots(work_dir)
        check_lod_log(work_dir)
        success = True
        print("F3D_CAD_LOD UI regression passed")
        return 0
    finally:
        if success:
            shutil.rmtree(work_dir, ignore_errors=True)
        else:
            print(f"kept test artifacts: {work_dir}", file=sys.stderr)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
