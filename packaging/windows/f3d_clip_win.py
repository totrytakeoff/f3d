#!/usr/bin/env python3
"""Windows entry point for F3D-Clip: viewer, STEP and SolidWorks dispatch."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback

ROOT = Path(__file__).resolve().parents[2]
SHARE = ROOT / "share" / "f3d-clip"
BIN = ROOT / "bin"
F3D = BIN / "f3d.exe"
TESS = BIN / "f3d-step-tess.exe"
CACHE = Path(os.environ.get("LOCALAPPDATA") or (Path.home() / "AppData" / "Local")) / "f3d-clip"
LOG = CACHE / "launcher.log"


def cache_dir() -> Path:
    CACHE.mkdir(parents=True, exist_ok=True)
    return CACHE


def log(*parts) -> None:
    try:
        cache_dir()
        with LOG.open("a", encoding="utf-8") as f:
            print(*parts, file=f)
    except OSError:
        pass


def find_font() -> Path | None:
    bundled = SHARE / "NotoSansCJK-Regular.ttc"
    if bundled.is_file():
        return bundled
    windir = Path(os.environ.get("WINDIR", r"C:\Windows"))
    for name in ("msyh.ttc", "msyhbd.ttc", "simsun.ttc"):
        candidate = windir / "Fonts" / name
        if candidate.is_file():
            return candidate
    return None


def viewer_args(args):
    if any(a.startswith("--font-file") for a in args):
        return list(args)
    font = find_font()
    return ([f"--font-file={font}"] + list(args)) if font else list(args)


def run_viewer(args) -> int:
    return subprocess.call([str(F3D)] + viewer_args(args))


def scene_key(source: Path, converter: Path, mode: str, appearance: str) -> str:
    digest = hashlib.sha256()
    digest.update(b"native-v1")
    digest.update(str(source).encode())
    digest.update(source.read_bytes())
    if source.suffix.casefold() == ".sldasm":
        for part in sorted(source.parent.rglob("*")):
            if part.is_file() and part.suffix.casefold() in (".sldprt", ".sldasm"):
                stat = part.stat()
                record = (str(part.relative_to(source.parent)), stat.st_size, stat.st_mtime_ns)
                digest.update(repr(record).encode())
    digest.update(converter.read_bytes())
    app_mod = converter.with_name("sw_appearance.py")
    if app_mod.is_file():
        digest.update(app_mod.read_bytes())
    native_lib = BIN / "f3d_sw_mesh.dll"
    try:
        if native_lib.is_file():
            digest.update(native_lib.read_bytes())
    except OSError:
        pass
    if mode in ("auto", "brep") and TESS:
        try:
            tess_path = Path(TESS)
            if tess_path.is_file():
                tess_bytes = tess_path.read_bytes()
                digest.update(b"\0f3d-step-tess\0")
                digest.update(tess_bytes)
        except OSError:
            pass
    digest.update(mode.encode())
    digest.update(appearance.encode())
    return digest.hexdigest()


def lock_file(path: Path):
    import msvcrt

    handle = path.open("a+b")
    handle.seek(0, os.SEEK_END)
    if handle.tell() == 0:
        handle.write(b"0")
        handle.flush()
    handle.seek(0)
    while True:
        try:
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            return handle
        except OSError:
            time.sleep(1)


def unlock_file(handle) -> None:
    import msvcrt

    try:
        handle.seek(0)
        msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
    finally:
        handle.close()


def convert_sw(source: Path, mode: str, appearance: str) -> Path:
    converter = SHARE / "sw_convert.py"
    if not converter.is_file():
        raise RuntimeError(f"缺少转换器：{converter}")
    if not TESS.is_file():
        raise RuntimeError(f"缺少 f3d-step-tess：{TESS}")

    key = scene_key(source, converter, mode, appearance)
    model = cache_dir() / key
    gltf = model / "sw.gltf"
    lock = lock_file(cache_dir() / f"{key}.lock")
    try:
        stale = (
            not gltf.is_file()
            or not (model / "sw.bin").is_file()
            or source.stat().st_mtime_ns > gltf.stat().st_mtime_ns
            or (appearance == "1" and not (model / "sw.appearance.json").is_file())
        )
        if stale:
            tmp = cache_dir() / f"{key}.tmp"
            shutil.rmtree(tmp, ignore_errors=True)
            shutil.rmtree(model, ignore_errors=True)
            tmp.mkdir(parents=True)
            sys.path.insert(0, str(SHARE))
            import sw_convert

            old_argv = sys.argv
            sys.argv = [
                "sw_convert",
                str(source),
                str(tmp / "sw.gltf"),
                f"--mode={mode}",
                f"--appearance={appearance}",
                f"--tess={TESS}",
            ]
            try:
                sw_convert.main()
            except BaseException:
                shutil.rmtree(tmp, ignore_errors=True)
                raise
            finally:
                sys.argv = old_argv
            os.replace(tmp, model)
    finally:
        unlock_file(lock)
    return gltf


def convert_step(source: Path) -> Path:
    key = hashlib.sha1(source.read_bytes()).hexdigest()
    out = cache_dir() / "step" / f"{key}.step"
    out.parent.mkdir(parents=True, exist_ok=True)
    if not out.is_file() or source.stat().st_mtime_ns > out.stat().st_mtime_ns:
        sys.path.insert(0, str(SHARE))
        import transcode_step

        old_argv = sys.argv
        sys.argv = ["transcode_step.py", str(source), str(out)]
        try:
            rc = transcode_step.main()
        finally:
            sys.argv = old_argv
        if rc != 0:
            raise RuntimeError(f"STEP 转码失败：{source}")
    return out


def split_file_args(args):
    file = None
    rest = []
    index = 0
    while index < len(args):
        arg = args[index]
        if file is None:
            file = arg
            index += 1
            continue
        rest = args[index:]
        break
    return file, rest


def parse_sw_args(args):
    mode = os.environ.get("SWVIEW_MODE", "auto")
    appearance = os.environ.get("SWVIEW_SOURCE_APPEARANCE", "1")
    file = None
    leading = []
    rest = []
    for arg in args:
        if arg.startswith("--mode="):
            mode = arg.split("=", 1)[1]
        elif file is None and arg.startswith("-"):
            leading.append(arg)
        elif file is None:
            file = arg
        else:
            rest.append(arg)
    if file is None:
        raise SystemExit(
            "用法：f3d-clip <零件.sldprt|装配体.sldasm> [--mode=auto|mesh|brep] [查看器选项]"
        )
    if mode not in ("auto", "mesh", "brep"):
        raise SystemExit(f"模式必须为 auto、mesh 或 brep（当前：{mode}）")
    if appearance not in ("0", "1"):
        raise SystemExit("SWVIEW_SOURCE_APPEARANCE 必须为 0 或 1")
    return Path(file).resolve(), mode, appearance, leading + rest


def first_positional(args):
    for arg in args:
        if not arg.startswith("-"):
            return arg
    return None


EARLY_EXIT_VIEWER_FLAGS = frozenset(
    (
        "--version",
        "--help",
        "-h",
        "--list-readers",
        "--scan-plugins",
        "--list-rendering-backends",
        "--list-video-encoders",
    )
)


def main() -> int:
    args = sys.argv[1:]
    if args[:1] == ["--convert-only"]:
        from contextlib import redirect_stdout
        if os.environ.get("SWVIEW_PROGRESS", "auto") in ("", "auto"):
            os.environ["SWVIEW_PROGRESS"] = "pipe"
        source, mode, appearance, _ = parse_sw_args(args[1:])
        with redirect_stdout(sys.stderr):
            gltf = convert_sw(source, mode, appearance)
        sys.stdout.buffer.write(str(gltf).encode("utf-8"))
        return 0

    target = first_positional(args)
    extension = Path(target).suffix.casefold() if target else ""

    if extension in (".sldprt", ".sldasm"):
        source, mode, appearance, rest = parse_sw_args(args)
        if not source.is_file():
            raise SystemExit(f"找不到文件：{source}")
        if any(arg in EARLY_EXIT_VIEWER_FLAGS for arg in rest):
            gltf = convert_sw(source, mode, appearance)
            return run_viewer([str(gltf), "--scene-hierarchy"] + rest)
        # Show the window first; F3D decides interactive vs offline handling and converts
        # SolidWorks files asynchronously in its embedded conversion process.
        os.environ["SWVIEW_MODE"] = mode
        os.environ["SWVIEW_SOURCE_APPEARANCE"] = appearance
        return run_viewer([str(source), "--scene-hierarchy"] + rest)

    if extension in (".step", ".stp"):
        source, rest = split_file_args(args)
        source = Path(source).resolve()
        if not source.is_file():
            raise SystemExit(f"找不到文件：{source}")
        normalized = convert_step(source)
        return run_viewer([str(normalized), "--scene-hierarchy"] + rest)

    return run_viewer(args)


def report(message: str) -> None:
    log(traceback.format_exc())
    try:
        import ctypes

        ctypes.windll.user32.MessageBoxW(0, message, "F3D-Clip", 0x10)
    except Exception:
        pass


if __name__ == "__main__":
    cache_dir()
    stream = LOG.open("a", encoding="utf-8")
    if sys.stdout is None:
        sys.stdout = stream
    if sys.stderr is None:
        sys.stderr = stream
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except BaseException as error:
        if sys.argv[1:2] == ["--convert-only"]:
            traceback.print_exc()
            raise SystemExit(1)
        report(f"{type(error).__name__}: {error}\n\n详细日志：{LOG}")
        raise SystemExit(1)
