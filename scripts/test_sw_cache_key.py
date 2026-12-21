"""Regression tests for SolidWorks scene cache invalidation on tess changes."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from test_sw_conversion import make_fixture
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]


def test_linux_swview():
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / "中文 目录"
        bin_dir = base / "bin"
        bin_dir.mkdir(parents=True)
        shutil.copy2(ROOT / "bin/swview", bin_dir / "swview")
        converter = base / "payload/usr/share/f3d-clip/sw_convert.py"
        converter.parent.mkdir(parents=True)
        converter.write_text(
            "import os, sys\n"
            "from pathlib import Path\n"
            "out = Path(sys.argv[2])\n"
            "out.parent.mkdir(parents=True, exist_ok=True)\n"
            "out.write_text('{}', encoding='utf-8')\n"
            "(out.parent / 'sw.bin').write_bytes(b'bin')\n"
            "(out.parent / 'sw.appearance.json').write_text('{}', encoding='utf-8')\n"
            "log = Path(os.environ['STUB_COUNT'])\n"
            "total = int(log.read_text()) if log.exists() else 0\n"
            "log.write_text(str(total + 1))\n",
            encoding="utf-8",
        )
        tess = bin_dir / "f3d-step-tess"
        tess.write_bytes(b"tess-v1")
        tess.chmod(0o755)
        part = base / "零件 1.SLDPRT"
        make_fixture(part)
        count = base / "count"
        env = dict(os.environ, XDG_CACHE_HOME=str(base / "cache"), STUB_COUNT=str(count))

        def run(mode):
            result = subprocess.run(
                ["sh", str(bin_dir / "swview"), "--convert-only", f"--mode={mode}", str(part)],
                env=env, capture_output=True, text=True, timeout=30,
            )
            assert result.returncode == 0, result.stderr
            gltf = Path(result.stdout.strip())
            assert gltf.is_file(), gltf
            return gltf.parent.name, int(count.read_text())

        auto1, calls = run("auto")
        assert calls == 1
        brep1, calls = run("brep")
        assert calls == 2
        mesh1, calls = run("mesh")
        assert calls == 3
        assert run("auto") == (auto1, 3)

        tess.write_bytes(b"tess-v2")
        auto2, calls = run("auto")
        assert auto2 != auto1 and calls == 4
        brep2, calls = run("brep")
        assert brep2 != brep1 and calls == 5
        assert run("mesh") == (mesh1, 5)

        tess.unlink()
        _, calls = run("auto")
        assert calls == 6


def test_windows_scene_key():
    path = ROOT / "packaging/windows/f3d_clip_win.py"
    spec = importlib.util.spec_from_file_location("f3d_clip_win_under_test", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / "中文 win"
        base.mkdir()
        source = base / "part.SLDPRT"
        make_fixture(source)
        converter = base / "sw_convert.py"
        converter.write_bytes(b"converter")
        tess = base / "f3d-step-tess.exe"
        tess.write_bytes(b"TESS0001")
        with mock.patch.object(module, "BIN", base / "bin"), \
                mock.patch.object(module, "TESS", tess):
            auto1 = module.scene_key(source, converter, "auto", "1")
            brep1 = module.scene_key(source, converter, "brep", "1")
            mesh1 = module.scene_key(source, converter, "mesh", "1")
            assert module.scene_key(source, converter, "auto", "1") == auto1

            tess.write_bytes(b"TESS0002")
            assert module.scene_key(source, converter, "auto", "1") != auto1
            assert module.scene_key(source, converter, "brep", "1") != brep1
            assert module.scene_key(source, converter, "mesh", "1") == mesh1

        with mock.patch.object(module, "BIN", base / "bin"), \
                mock.patch.object(module, "TESS", ""):
            empty = module.scene_key(source, converter, "auto", "1")
        with mock.patch.object(module, "BIN", base / "bin"), \
                mock.patch.object(module, "TESS", base / "missing.exe"):
            assert module.scene_key(source, converter, "auto", "1") == empty
        with mock.patch.object(module, "BIN", base / "bin"), \
                mock.patch.object(module, "TESS", base):
            assert module.scene_key(source, converter, "auto", "1") == empty


def main():
    test_windows_scene_key()
    if sys.platform.startswith("linux") and shutil.which("flock") and shutil.which("python3"):
        test_linux_swview()
    else:
        print("skipped Linux swview cache key test")
    print("SW scene cache tess key tests passed")


if __name__ == "__main__":
    main()
