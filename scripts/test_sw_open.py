"""Exercise the viewer's dialog, drop, reload and failed conversion paths under Xvfb."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

from test_sw_conversion import ROOT, make_fixture


def main():
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        part = directory / "零件 ' A.SldPrt"
        make_fixture(part)
        make_fixture(directory / "drop.SLDPRT")
        (directory / "broken.sldasm").write_bytes(b"broken")
        env = dict(os.environ, XDG_CACHE_HOME=tmp, CTEST_OPEN_DIALOG_FILE=str(part),
                   SWVIEW_MODE="auto", SWVIEW_PROGRESS="0")

        def run(*args):
            return subprocess.run([ROOT / "bin/f3d-clip", "--resolution=720,480", *args],
                                  cwd=tmp, env=env, capture_output=True, text=True, timeout=90)

        (directory / "commands").write_text(
            "open_file_dialog\nreload_current_file_group\nsave_statefile good.json\n"
            "add_files_or_set_hdri broken.sldasm\nsave_statefile kept.json\n")
        result = run(ROOT / "testing/measurements/pair.step", "--command-script=commands",
                     "--output=dialog.png")
        assert result.returncode == 0, result.stderr
        assert "SolidWorks conversion failed" in result.stderr, result.stderr
        assert result.stderr.count("正在原生转换") == 2, result.stderr
        for name in ("good.json", "kept.json"):
            state = json.loads((directory / name).read_text())
            assert state["files"] == [part.name], state["files"]
            groups = state["file_groups"]
            assert groups["groups"][groups["current"]]["files"] == [part.name]
        (directory / "events").write_text(
            "# StreamVersion 1.2\nDropFilesEvent 100 100 0 0 0 0 1 1 drop.SLDPRT\n"
            "RenderEvent 100 100 0 0 0 0 0\n")
        result = run("--interaction-test-play=events", "--output=drop.png")
        assert result.returncode == 0, result.stderr
        assert len(list((directory / "swview-native").glob("*.model/sw.bin"))) == 2
        for image in ("dialog.png", "drop.png"):
            assert (directory / image).stat().st_size > 0
        print("SW dialog, reload, cache hit, failed conversion and drop passed")


if __name__ == "__main__":
    main()
