"""Best-effort assembly conversion feedback. Conversion never depends on a GUI."""
import os
import shutil
import subprocess
import sys
import time


class AssemblyProgress:
    def __init__(self):
        self.dialog = None
        self.start = time.monotonic()
        self.last = None
        self.setting = os.environ.get("SWVIEW_PROGRESS", "auto")
        self.gui = (self.setting not in ("0", "text", "pipe") and sys.platform.startswith("linux")
                    and (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))
                    and shutil.which("zenity"))

    def __call__(self, stage, done=0, total=0):
        if self.setting == "0":
            return
        # At most ten intermediate updates per stage, even for thousands of parts.
        marker = (stage, 10 * done // total if total else 0)
        if marker == self.last:
            return
        self.last = marker
        label = stage + (f"  {done}/{total}" if total else "")
        print("sw_convert：" + label, file=sys.stderr, flush=True)
        if self.gui and time.monotonic() - self.start >= 1:
            program, self.gui = self.gui, None
            try:
                self.dialog = subprocess.Popen(
                    [program, "--progress", "--title=F3D-Clip", "--pulsate", "--auto-close",
                     "--no-cancel", "--width=360", "--text=" + label],
                    stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            except OSError:
                pass
        if self.dialog and self.dialog.poll() is None:
            try:
                self.dialog.stdin.write(("# " + label + "\n").encode())
                self.dialog.stdin.flush()
            except OSError:
                self.close()

    def close(self):
        if self.dialog:
            child, self.dialog = self.dialog, None
            try:
                child.stdin.close()
            except OSError:
                pass
            try:
                child.wait(timeout=0.5)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
