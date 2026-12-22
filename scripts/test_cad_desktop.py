#!/usr/bin/env python3
"""Isolated tests for Linux CAD desktop integration.

Uses temporary directories only; never touches the system MIME, desktop or
thumbnail caches, and never runs the real viewer.
"""
import fnmatch
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
DESKTOP = ROOT / "payload/usr/share/applications/f3d-clip.desktop"
MIME_XML = ROOT / "payload/usr/share/mime/packages/f3d-clip-cad.xml"
THUMBNAILER = ROOT / "payload/usr/share/thumbnailers/f3d-clip.thumbnailer"
THUMBNAIL_SCRIPT = ROOT / "payload/usr/bin/f3d-clip-thumbnailer"

REQUIRED_MIME = {
    "model/step",
    "application/vnd.solidworks.part",
    "application/vnd.solidworks.assembly",
}


def read_desktop_entry(path):
    entries = {}
    section = None
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            entries.setdefault(section, {})
            continue
        if "=" not in line or section is None:
            raise AssertionError(f"invalid desktop line in {path}: {raw!r}")
        key, value = line.split("=", 1)
        entries[section][key] = value
    return entries


class DesktopIntegrationTests(unittest.TestCase):
    def test_desktop_file(self):
        entries = read_desktop_entry(DESKTOP)
        self.assertIn("Desktop Entry", entries)
        desktop = entries["Desktop Entry"]
        self.assertEqual(desktop["Type"], "Application")
        self.assertEqual(desktop["Name"], "F3D-Clip")
        self.assertIn("查看器", desktop["Name[zh_CN]"])
        self.assertIn("查看器", desktop["GenericName[zh_CN]"])
        self.assertIn("查看", desktop["Comment[zh_CN]"])
        self.assertEqual(desktop["TryExec"], "f3d-clip")
        self.assertEqual(desktop["Icon"], "f3d-clip")
        self.assertEqual(desktop["Terminal"], "false")
        exec_argv = desktop["Exec"].split()
        self.assertEqual(exec_argv, ["f3d-clip", "%f"])
        self.assertNotIn("%F", desktop["Exec"])
        categories = desktop["Categories"].split(";")
        self.assertIn("Graphics", categories)
        self.assertIn("3DGraphics", categories)

        mimes = {m for m in desktop["MimeType"].split(";") if m}
        self.assertTrue(REQUIRED_MIME <= mimes, mimes)
        self.assertNotIn("application/sla", mimes)
        self.assertNotIn("model/stl", mimes)
        self.assertNotIn("application/vnd.step", mimes)

    def test_mime_package(self):
        tree = ElementTree.parse(MIME_XML)
        ns = {"m": "http://www.freedesktop.org/standards/shared-mime-info"}
        types = {}
        for node in tree.getroot().findall("m:mime-type", ns):
            name = node.attrib["type"]
            comments = [c.text or "" for c in node.findall("m:comment", ns)]
            globs = [g.attrib["pattern"] for g in node.findall("m:glob", ns)]
            types[name] = (comments, globs)

        self.assertEqual(
            set(types),
            {"application/vnd.solidworks.part", "application/vnd.solidworks.assembly"},
        )
        for name, (comments, globs) in types.items():
            self.assertTrue(any("SolidWorks" in c for c in comments), comments)
            self.assertTrue(any("SolidWorks" in c and any("\u4e00" <= ch <= "\u9fff" for ch in c)
                                for c in comments), comments)
            self.assertNotIn("sla", name)
            self.assertNotIn("stl", name)
            self.assertTrue(globs)

        part_globs = types["application/vnd.solidworks.part"][1]
        for sample in ("part.sldprt", "PART.SLDPRT", "Part.SldPrt"):
            self.assertTrue(
                any(fnmatch.fnmatchcase(sample, glob) for glob in part_globs),
                (sample, part_globs),
            )
        asm_globs = types["application/vnd.solidworks.assembly"][1]
        for sample in ("assembly.sldasm", "ASSEMBLY.SLDASM", "Assembly.SldAsm"):
            self.assertTrue(
                any(fnmatch.fnmatchcase(sample, glob) for glob in asm_globs),
                (sample, asm_globs),
            )

        updater = shutil.which("update-mime-database")
        if updater:
            with tempfile.TemporaryDirectory() as tmp:
                mime = Path(tmp) / "mime"
                (mime / "packages").mkdir(parents=True)
                shutil.copy2(MIME_XML, mime / "packages" / MIME_XML.name)
                result = subprocess.run(
                    [updater, str(mime)], capture_output=True, text=True, timeout=30
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                globs2 = (mime / "globs2").read_text(encoding="utf-8")
                self.assertIn("application/vnd.solidworks.part", globs2)
                self.assertIn("application/vnd.solidworks.assembly", globs2)

    @unittest.skipUnless((ROOT / "payload/opt/f3d-clip/bin/f3d").exists(), "requires local build")
    def test_real_thumbnail_is_transparent_without_tree(self):
        from PIL import Image
        from test_sw_conversion import make_fixture
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            part = work / "中文 样件.SldPrt"
            make_fixture(part)
            env = dict(os.environ, XDG_CACHE_HOME=folder,
                       F3D_CLIP_THUMBNAILER_F3D_CLIP=str(ROOT / "bin/f3d-clip"))
            for model in (part, ROOT / "testing/measurements/pair.step"):
                original = model.read_bytes()
                out = work / "预览.png"
                subprocess.run([THUMBNAIL_SCRIPT, model, out, "256"], env=env,
                               timeout=75, check=True)
                with Image.open(out) as image:
                    self.assertEqual(image.size, (256, 256))
                    self.assertEqual(image.mode, "RGBA")
                    alpha = image.getchannel("A")
                    self.assertIsNotNone(alpha.getbbox())
                    # An accidentally enabled SW hierarchy occupies the upper left corner.
                    self.assertIsNone(alpha.crop((0, 0, 45, 24)).getbbox())
                self.assertEqual(model.read_bytes(), original)
                out.unlink()

    def test_thumbnailer_file(self):
        entries = read_desktop_entry(THUMBNAILER)
        self.assertIn("Thumbnailer Entry", entries)
        entry = entries["Thumbnailer Entry"]
        self.assertEqual(entry["Type"], "X-Thumbnailer")
        self.assertIn("F3D-Clip", entry["Name"])
        self.assertEqual(entry["TryExec"], "/usr/bin/f3d-clip-thumbnailer")
        self.assertEqual(
            entry["Exec"].split(),
            ["/usr/bin/f3d-clip-thumbnailer", "%i", "%o", "%s"],
        )
        mimes = {m for m in entry["MimeType"].split(";") if m}
        self.assertTrue(REQUIRED_MIME <= mimes, mimes)
        self.assertNotIn("application/sla", mimes)

    def test_packaging_scripts_install_icon_and_shared_desktop(self):
        pkgbuild = (ROOT / "PKGBUILD").read_text(encoding="utf-8")
        self.assertIn("payload/opt", pkgbuild)
        self.assertIn("payload/usr", pkgbuild)
        self.assertIn("usr/share/icons/hicolor/256x256/apps/f3d-clip.png", pkgbuild)
        self.assertIn("opt/f3d-clip/share/icons/hicolor/256x256/apps/f3d.png", pkgbuild)

        pack = (ROOT / "deb/pack.sh").read_text(encoding="utf-8")
        self.assertIn("usr/share/icons/hicolor/256x256/apps/f3d-clip.png", pack)
        self.assertNotIn("f3d.desktop", pack)
        self.assertNotIn("sed -e", pack)

    def test_pkgbuild_package_layout(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            fake = tmp / "fake"
            for rel in (
                "payload/opt/f3d-clip/share/icons/hicolor/256x256/apps/f3d.png",
                "payload/usr/share/applications/f3d-clip.desktop",
                "payload/usr/share/mime/packages/f3d-clip-cad.xml",
                "payload/usr/share/thumbnailers/f3d-clip.thumbnailer",
                "payload/usr/bin/f3d-clip-thumbnailer",
            ):
                dst = fake / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                if rel.endswith("f3d.png"):
                    dst.write_bytes(b"PKGBUILD-ICON")
                else:
                    shutil.copy2(ROOT / rel, dst)
            pkgdir = tmp / "pkgdir"
            pkgdir.mkdir()
            script = 'startdir=$1; pkgdir=$2; source "$3"; package'
            result = subprocess.run(
                ["bash", "-c", script, "_", str(fake), str(pkgdir), str(ROOT / "PKGBUILD")],
                capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(
                (pkgdir / "usr/share/icons/hicolor/256x256/apps/f3d-clip.png").read_bytes(),
                b"PKGBUILD-ICON",
            )
            self.assertEqual(
                (pkgdir / "usr/share/applications/f3d-clip.desktop").read_text(encoding="utf-8"),
                DESKTOP.read_text(encoding="utf-8"),
            )
            self.assertTrue((pkgdir / "usr/share/thumbnailers/f3d-clip.thumbnailer").is_file())
            self.assertTrue((pkgdir / "usr/share/mime/packages/f3d-clip-cad.xml").is_file())
            self.assertTrue((pkgdir / "usr/bin/f3d-clip-thumbnailer").is_file())

    def test_deb_pack_layout_with_stub_dpkg_deb(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            stage = tmp / "stage"
            (stage / "opt/f3d-clip/share/icons/hicolor/256x256/apps").mkdir(parents=True)
            (stage / "opt/f3d-clip/share/icons/hicolor/256x256/apps/f3d.png").write_bytes(b"DEB-ICON")
            shutil.copytree(ROOT / "payload/usr", stage / "usr")
            f3d_clip = stage / "usr/bin/f3d-clip"
            f3d_clip.write_text("#!/bin/sh\necho fake launcher\n", encoding="utf-8")
            f3d_clip.chmod(0o755)
            out = tmp / "out"
            out.mkdir()
            fakebin = tmp / "fakebin"
            fakebin.mkdir()
            capture = tmp / "capture"
            capture.mkdir()
            stub = fakebin / "dpkg-deb"
            stub.write_text(
                "#!/bin/sh\nset -eu\n"
                'while [ "$#" -gt 2 ]; do shift; done\n'
                "src=$1; dest=$2\n"
                'rm -rf "$CAPTURE_DIR/tree"\n'
                'cp -a "$src" "$CAPTURE_DIR/tree"\n'
                ': > "$dest"\n',
                encoding="utf-8",
            )
            stub.chmod(0o755)
            env = dict(os.environ)
            env["PATH"] = f"{fakebin}:{env.get('PATH', '')}"
            env["CAPTURE_DIR"] = str(capture)
            env["PKG_VERSION"] = "0.0-test"
            result = subprocess.run(
                ["bash", str(ROOT / "deb/pack.sh"), str(stage), str(out)],
                capture_output=True, text=True, env=env, timeout=60,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            tree = capture / "tree"
            self.assertEqual(
                (tree / "usr/share/icons/hicolor/256x256/apps/f3d-clip.png").read_bytes(),
                b"DEB-ICON",
            )
            self.assertEqual(
                (tree / "usr/share/applications/f3d-clip.desktop").read_text(encoding="utf-8"),
                DESKTOP.read_text(encoding="utf-8"),
            )
            self.assertEqual(
                (tree / "usr/share/mime/packages/f3d-clip-cad.xml").read_text(encoding="utf-8"),
                MIME_XML.read_text(encoding="utf-8"),
            )
            self.assertEqual(
                (tree / "usr/share/thumbnailers/f3d-clip.thumbnailer").read_text(encoding="utf-8"),
                THUMBNAILER.read_text(encoding="utf-8"),
            )
            installed_script = tree / "usr/bin/f3d-clip-thumbnailer"
            self.assertTrue(installed_script.is_file())
            self.assertTrue(installed_script.stat().st_mode & stat.S_IXUSR)
            self.assertEqual(
                (tree / "usr/bin/f3d-clip").read_text(encoding="utf-8"),
                "#!/bin/sh\necho fake launcher\n",
            )
            self.assertTrue((tree / "usr/bin/f3d-clip").stat().st_mode & stat.S_IXUSR)
            control = (tree / "DEBIAN/control").read_text(encoding="utf-8")
            self.assertIn("Package: f3d-clip", control)
            self.assertIn("Version: 0.0-test", control)


FAKE_F3D_CLIP = r'''#!/usr/bin/env python3
import os
from pathlib import Path
import sys
import time

log = os.environ["FAKE_LOG"]
with open(log, "a", encoding="utf-8") as handle:
    for arg in sys.argv[1:]:
        handle.write(arg + "\n")
out = None
for arg in sys.argv[1:]:
    if arg.startswith("--output="):
        out = arg.split("=", 1)[1]
mode = os.environ.get("FAKE_MODE", "ok")
if mode == "ok":
    if out:
        data = b"not png" if os.environ.get("FAKE_BAD_PNG") else b"\x89PNG\r\n\x1a\nfake thumbnail"
        Path(out).write_bytes(data)
    sys.exit(0)
if mode == "fail":
    print("conversion failed", file=sys.stderr)
    sys.exit(7)
if mode == "partial":
    if out:
        Path(out).write_bytes(b"partial")
    sys.exit(1)
if mode == "sleep":
    Path(os.environ["FAKE_PIDFILE"]).write_text(str(os.getpid()), encoding="utf-8")
    time.sleep(float(os.environ.get("FAKE_SLEEP", "30")))
    sys.exit(0)
print("unknown fake mode", file=sys.stderr)
sys.exit(99)
'''


class ThumbnailerScriptTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        self.script = self.bin / "f3d-clip-thumbnailer"
        shutil.copyfile(THUMBNAIL_SCRIPT, self.script)
        self.script.chmod(0o755)
        self.fake = self.bin / "f3d-clip"
        self.fake.write_text(FAKE_F3D_CLIP, encoding="utf-8")
        self.fake.chmod(0o755)
        self.work = self.tmp / "中文 目录"
        self.work.mkdir()
        self.input = self.work / "零件 模型 A.STEP"
        self.input.write_bytes(b"ISO-10303-21;\noriginal model bytes\n")
        self.input.chmod(0o444)
        self.outdir = self.work / "输出 目录"
        self.outdir.mkdir()
        self.output = self.outdir / "缩略 图.png"
        self.tmpdir = self.tmp / "临时 目录"
        self.tmpdir.mkdir()
        self.log = self.tmp / "args.log"
        self.pidfile = self.tmp / "pid"

    def tearDown(self):
        self._tmp.cleanup()

    def run_script(self, *args, extra_env=None, timeout=20):
        env = dict(os.environ)
        env.update(
            TMPDIR=str(self.tmpdir),
            XDG_CACHE_HOME=str(self.tmp / "cache"),
            HOME=str(self.tmp / "home"),
            FAKE_LOG=str(self.log),
            FAKE_PIDFILE=str(self.pidfile),
            F3D_CLIP_THUMBNAILER_TIMEOUT="10",
        )
        if extra_env:
            env.update(extra_env)
        return subprocess.run(
            [str(self.script), *map(str, args)],
            capture_output=True,
            text=True,
            env=env,
            timeout=timeout,
        )

    def logged_args(self):
        if not self.log.exists():
            return []
        return self.log.read_text(encoding="utf-8").splitlines()

    def assert_no_temp_leftovers(self):
        self.assertEqual(list(self.tmpdir.glob("f3d-clip-thumbnail.*")), [])

    def test_success_chinese_spaces_readonly_and_flags(self):
        original = self.input.read_bytes()
        result = self.run_script(self.input, self.output, "256")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(self.output.is_file())
        self.assertTrue(self.output.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(self.input.read_bytes(), original)
        self.assertEqual(stat.S_IMODE(self.input.stat().st_mode), 0o444)
        self.assert_no_temp_leftovers()

        args = self.logged_args()
        self.assertIn(f"--input={self.input.resolve()}", args)
        self.assertIn("--config=thumbnail", args)
        self.assertIn("--load-plugins=occt", args)
        self.assertIn("--no-background", args)
        self.assertIn("--no-cache", args)
        self.assertIn("--scene-hierarchy=false", args)
        self.assertIn("--resolution=256,256", args)
        self.assertIn("--verbose=quiet", args)
        temp_outputs = [a.split("=", 1)[1] for a in args if a.startswith("--output=")]
        self.assertEqual(len(temp_outputs), 1)
        self.assertNotEqual(Path(temp_outputs[0]).resolve(), self.output.resolve())
        self.assertFalse(Path(temp_outputs[0]).exists())

    def test_size_width_height(self):
        result = self.run_script(self.input, self.output, "128x96")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("--resolution=128,96", self.logged_args())

    def test_failure_keeps_existing_output(self):
        self.output.write_bytes(b"SENTINEL")
        for mode, extra in (("fail", {}), ("partial", {}), ("ok", {"FAKE_BAD_PNG": "1"})):
            with self.subTest(mode=mode, extra=extra):
                result = self.run_script(
                    self.input, self.output, "256", extra_env={"FAKE_MODE": mode, **extra}
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.output.read_bytes(), b"SENTINEL")
                self.assert_no_temp_leftovers()

    def test_timeout_kills_and_cleans_up(self):
        self.output.write_bytes(b"SENTINEL")
        started = time.monotonic()
        result = self.run_script(
            self.input,
            self.output,
            "256",
            extra_env={
                "FAKE_MODE": "sleep",
                "FAKE_SLEEP": "30",
                "F3D_CLIP_THUMBNAILER_TIMEOUT": "1",
            },
            timeout=15,
        )
        elapsed = time.monotonic() - started
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("timed out", result.stderr)
        self.assertLess(elapsed, 8)
        self.assertEqual(self.output.read_bytes(), b"SENTINEL")
        self.assert_no_temp_leftovers()
        if self.pidfile.exists():
            pid = int(self.pidfile.read_text(encoding="utf-8"))
            for _ in range(50):
                try:
                    os.kill(pid, 0)
                except ProcessLookupError:
                    break
                time.sleep(0.1)
            else:
                self.fail("timed-out process is still running")

    def test_invalid_calls_and_input_protection(self):
        result = self.run_script(self.tmp / "missing.step", self.output, "256")
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.output.exists())

        for size in ("", "abc", "0", "256x", "256x64x2", "-1"):
            with self.subTest(size=size):
                result = self.run_script(self.input, self.output, size)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(self.output.exists())

        result = self.run_script(self.work, self.output, "256")
        self.assertNotEqual(result.returncode, 0)

        result = self.run_script(
            self.input, self.work / "missing-dir" / "out.png", "256"
        )
        self.assertNotEqual(result.returncode, 0)

        original = self.input.read_bytes()
        before = self.input.stat().st_mtime_ns
        result = self.run_script(self.input, self.input, "256")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.input.read_bytes(), original)
        self.assertEqual(self.input.stat().st_mtime_ns, before)
        self.assert_no_temp_leftovers()

    def test_output_symlink_to_input_is_rejected(self):
        link = self.outdir / "link.png"
        link.symlink_to(self.input)
        result = self.run_script(self.input, link, "256")
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(link.is_symlink())
        self.assertEqual(
            self.input.read_bytes(), b"ISO-10303-21;\noriginal model bytes\n"
        )


def main():
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(DesktopIntegrationTests)
    suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(ThumbnailerScriptTests))
    runner = unittest.TextTestRunner(verbosity=2)
    result = runner.run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main())
