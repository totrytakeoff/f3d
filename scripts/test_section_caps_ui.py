#!/usr/bin/env python3
"""Exercise section cap actor lifetimes on a private Xvfb with xdotool and Pillow."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from PIL import ImageGrab

from test_section_caps import FIXTURES, ROOT


def check_window(folder):
    env = dict(os.environ, CTEST_OPEN_DIALOG_FILE=str(FIXTURES / "fixture.gltf"))
    viewer = subprocess.Popen(
        [ROOT / "bin/f3d-clip", FIXTURES / "pair.step", "--resolution=1320,840",
         f"--statefile-filename={folder / 'state.json'}"], env=env)

    def check_alive():
        if viewer.poll() is not None:
            raise AssertionError(f"Viewer exited with {viewer.returncode}")

    def x(*args):
        check_alive()
        subprocess.run(["xdotool", *args], timeout=10, check=True)

    def click(xpos, ypos):
        x("mousemove", str(xpos), str(ypos), "sleep", "0.25", "click", "1")
        time.sleep(0.4)

    def section(visible):
        # Count orange pixels in the model area, excluding the panel and toolbar.
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            time.sleep(0.4)
            check_alive()
            image = ImageGrab.grab((0, 80, 920, 800), xdisplay=os.environ["DISPLAY"])
            colors = image.convert("RGB").getcolors(920 * 720)
            count = sum(n for n, (r, g, b) in colors if r > 200 and g > 70 and b < 100)
            if (count > 10000 if visible else count < 100):
                return
        raise AssertionError(f"Expected visible={visible}, got {count} orange pixels")

    try:
        x("search", "--sync", "--onlyvisible", "--name", "pair.step")
        time.sleep(2)
        click(439, 22)  # Clip panel
        click(1058, 48)  # Hide the plane
        click(1120, 178)  # -Z
        click(974, 75)  # Cap
        section(True)
        click(974, 425)  # Second plane
        section(True)
        for _ in range(3):
            for y in [48, 75]:  # Disable clipping, then disable only the caps.
                click(974, y)
                section(False)
                click(974, y)
                section(True)
        x("key", "ctrl+o")
        x("search", "--sync", "--onlyvisible", "--name", "fixture.gltf")
        time.sleep(1)
        section(True)
        x("key", "F5")
        time.sleep(2)
        section(True)
        x("key", "ctrl+q")
        if viewer.wait(timeout=10) != 0:
            raise AssertionError("Viewer failed during shutdown")
        print("PASS double clipping, toggle cycles, file change and reload")
    finally:
        if viewer.poll() is None:
            viewer.kill()
            viewer.wait()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["xvfb-run", "-a", "-s", "-screen 0 1320x840x24", sys.executable,
                        "-B", "-c", "from test_section_caps_ui import check_window, Path, sys\n"
                        "check_window(Path(sys.argv[1]))", tmp],
                       cwd=Path(__file__).resolve().parent, check=True, timeout=120)
