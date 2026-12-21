"""Interactive async SolidWorks conversion regression (private Xvfb + xdotool).

Uses only synthetic fixtures and a temporary launcher wrapper that can delay conversion so
cancellation, replacement, failure, success and exit cleanup are deterministic. The viewer and
all window operations run on a private Xvfb display owned by this test.
"""
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time

from test_sw_conversion import ROOT, make_fixture


def skip_reason():
    if not sys.platform.startswith("linux"):
        return "Linux only"
    if not shutil.which("xdotool"):
        return "xdotool is not available"
    if not shutil.which("Xvfb"):
        return "Xvfb is not available"
    return None


def viewer_binary():
    binary = ROOT / "payload/opt/f3d-clip/bin/f3d"
    if not binary.is_file():
        raise RuntimeError(f"viewer binary not found: {binary}")
    return binary


def viewer_env(tmp, display, wrapper):
    env = dict(os.environ)
    env.pop("CTEST_OPEN_DIALOG_FILE", None)
    lib_dirs = [
        ROOT / "payload/opt/f3d-clip/lib",
        ROOT / "vendor/usr/lib",
    ]
    old_ld_path = env.get("LD_LIBRARY_PATH")
    env["LD_LIBRARY_PATH"] = ":".join(
        [str(path) for path in lib_dirs] + ([old_ld_path] if old_ld_path else [])
    )
    env.update(
        DISPLAY=display,
        XDG_CACHE_HOME=str(tmp / "cache"),
        F3D_CLIP_SWVIEW=str(wrapper),
        SW_TEST_REAL=real_swview(),
        SW_TEST_DELAY_FILE=str(tmp / "delay"),
        SW_TEST_PIDS=str(tmp / "pids"),
        SW_TEST_CLOSED=str(tmp / "closed"),
        SWVIEW_MODE="auto",
        SWVIEW_PROGRESS="0",
    )
    return env


def real_swview():
    for fallback in (ROOT / "bin/swview", ROOT / "payload/usr/bin/swview"):
        if fallback.is_file():
            return str(fallback.resolve())
    candidate = os.environ.get("F3D_CLIP_SWVIEW")
    if candidate and Path(candidate).is_file():
        return str(Path(candidate).resolve())
    if Path("/usr/bin/swview").is_file():
        return str(Path("/usr/bin/swview").resolve())
    raise RuntimeError("swview launcher not found")


def wait_for(predicate, timeout=20.0, interval=0.05, message="condition"):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    raise AssertionError(f"timed out waiting for {message}")


def proc_stat_fields(pid):
    content = Path(f"/proc/{pid}/stat").read_text()
    closing = content.rfind(")")
    if closing < 0 or closing + 2 >= len(content):
        return None
    return content[closing + 2 :].split()


def pid_alive(pid):
    if pid <= 1:
        return False
    try:
        fields = proc_stat_fields(pid)
    except (FileNotFoundError, ProcessLookupError):
        return False
    except PermissionError:
        return True
    if fields is None:
        return True
    # State follows the executable name, which may itself contain spaces or parentheses.
    return fields[0] not in ("Z", "X", "x")


def process_group_alive(pgid):
    own_group = os.getpgrp()
    if pgid <= 1 or pgid == own_group:
        return False
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            fields = proc_stat_fields(entry.name)
        except OSError:
            continue
        if fields is None or len(fields) < 3:
            continue
        state, process_group = fields[0], fields[2]
        if state not in ("Z", "X", "x") and process_group == str(pgid):
            return True
    return False


def subtree_alive(tmp):
    return any(pid_alive(pid) or process_group_alive(pid) for pid in read_pids(tmp))


class PrivateXvfb:
    def __enter__(self):
        read_fd, write_fd = os.pipe()
        try:
            self.proc = subprocess.Popen(
                [
                    shutil.which("Xvfb"),
                    "-displayfd",
                    str(write_fd),
                    "-screen",
                    "0",
                    "1024x768x24",
                    "-nolisten",
                    "tcp",
                ],
                pass_fds=(write_fd,),
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        finally:
            os.close(write_fd)
        try:
            with os.fdopen(read_fd) as stream:
                number = stream.readline().strip()
        except OSError:
            number = ""
        if not number:
            self.__exit__(None, None, None)
            raise RuntimeError("could not start private Xvfb display")
        self.display = ":" + number
        return self

    def __exit__(self, exc_type, exc, tb):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        return False


class Session:
    def __init__(self, tmp, display, wrapper, env_extra=None, args=()):
        self.tmp = tmp
        self.log_path = tmp / f"viewer-{time.time_ns()}.log"
        self.log_file = open(self.log_path, "w+")
        self.env = viewer_env(tmp, display, wrapper)
        if env_extra:
            self.env.update(env_extra)
        command = [str(viewer_binary())]
        font = Path("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc")
        if font.is_file():
            command.append(f"--font-file={font}")
        command += ["--resolution=720,480", *args]
        self.proc = subprocess.Popen(
            command,
            cwd=str(tmp),
            env=self.env,
            stdout=self.log_file,
            stderr=subprocess.STDOUT,
        )
        try:
            self.window = wait_for(self._find_window, message="viewer window")
        except Exception:
            code = self.proc.poll()
            log = self.log()
            debug = self._xdotool("search", "--pid", str(self.proc.pid))
            visible = self._xdotool("search", "--onlyvisible", "--pid", str(self.proc.pid))
            names = self._xdotool("search", "--name", "f3d")
            self.close()
            raise AssertionError(
                f"viewer window not found (exit={code}); "
                f"search pid={debug.stdout!r} visible={visible.stdout!r} "
                f"names={names.stdout!r}; log tail:\n{log[-2000:]}"
            )

    def _xdotool(self, *args):
        return subprocess.run(
            ["xdotool", *args], env=self.env, capture_output=True, text=True, timeout=10
        )

    def _find_window(self):
        # The private Xvfb display contains only this viewer. VTK does not always publish
        # _NET_WM_PID, so fall back to a name search scoped to this display environment.
        for search_args in (
            ("search", "--onlyvisible", "--pid", str(self.proc.pid)),
            ("search", "--onlyvisible", "--name", "f3d"),
        ):
            result = self._xdotool(*search_args)
            ids = [line for line in result.stdout.splitlines() if line.strip()]
            if ids:
                return ids[-1].strip()
        return None

    def focus(self):
        self._xdotool("windowfocus", self.window)

    def key(self, key):
        self.focus()
        result = self._xdotool("key", "--clearmodifiers", key)
        if result.returncode != 0:
            raise AssertionError(f"xdotool key {key} failed: {result.stderr}")

    def name(self):
        result = self._xdotool("getwindowname", self.window)
        return result.stdout.strip() if result.returncode == 0 else ""

    def log(self):
        if not self.log_file.closed:
            self.log_file.flush()
        return self.log_path.read_text(errors="replace")

    def wait_log(self, text, timeout=20.0):
        def check():
            log = self.log()
            return text if text in log else None

        wait_for(check, timeout=timeout, message=f"log line {text!r}")

    def wait_log_count(self, text, count, timeout=20.0):
        def check():
            return self.log().count(text) >= count

        wait_for(check, timeout=timeout, message=f"{count} occurrences of {text!r}")

    def wait_exit(self, timeout=15.0):
        code = self.proc.wait(timeout=timeout)
        if not self.log_file.closed:
            self.log_file.flush()
            self.log_file.close()
        return code

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=10)
        if not self.log_file.closed:
            self.log_file.flush()
            self.log_file.close()
        cleanup_subtree(self.tmp)


def make_wrapper(path):
    path.write_text(
        "#!/bin/sh\n"
        "echo $$ >> \"$SW_TEST_PIDS\"\n"
        "delay=$(cat \"$SW_TEST_DELAY_FILE\" 2>/dev/null || echo 0)\n"
        "echo \"SW_TEST_START:$delay:$2\" >&2\n"
        "case \"$delay\" in\n"
        "  close:*)\n"
        "    sleep \"${delay#close:}\" >/dev/null 2>&1 &\n"
        "    child=$!\n"
        "    echo $child >> \"$SW_TEST_PIDS\"\n"
        "    exec 1>&- 2>&-\n"
        "    : > \"$SW_TEST_CLOSED\"\n"
        "    wait $child\n"
        "    exit 1\n"
        "    ;;\n"
        "  0) ;;\n"
        "  *)\n"
        "    sleep \"$delay\" >/dev/null 2>&1 &\n"
        "    child=$!\n"
        "    echo $child >> \"$SW_TEST_PIDS\"\n"
        "    wait $child\n"
        "    ;;\n"
        "esac\n"
        "exec \"$SW_TEST_REAL\" \"$@\"\n"
    )
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def read_pids(tmp):
    path = tmp / "pids"
    if not path.exists():
        return []
    return [int(line) for line in path.read_text().split() if line.strip().isdigit()]


def owns_process(pid, tmp):
    if pid <= 1 or pid == os.getpid() or not pid_alive(pid):
        return False
    try:
        cwd = os.readlink(f"/proc/{pid}/cwd")
    except OSError:
        return False
    return cwd == os.path.realpath(tmp)


def cleanup_subtree(tmp):
    for _ in range(2):
        # Only consider processes this test recorded and confirmed still owned via cwd.
        owned = [pid for pid in read_pids(tmp) if owns_process(pid, tmp)]
        if not owned:
            return
        for pid in owned:
            try:
                os.kill(pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError):
                pass


def assert_no_children(tmp, timeout=10.0):
    wait_for(
        lambda: not subtree_alive(tmp),
        timeout=timeout,
        message="conversion subprocesses to exit",
    )


def sw_cache_count(tmp):
    return len(list((tmp / "cache/swview-native").glob("*.model/sw.bin")))


def wait_loaded(session, filename, timeout=20.0):
    def check():
        title = session.name()
        return title if title.startswith("(") and filename in title else None

    wait_for(
        check,
        timeout=timeout,
        message=f"loaded title starting with ( and containing {filename}",
    )


def test_cancel_and_reopen(tmp, display, wrapper, slow, pair):
    session = Session(
        tmp,
        display,
        wrapper,
        env_extra={"CTEST_OPEN_DIALOG_FILE": str(slow)},
    )
    try:
        (tmp / "delay").write_text("30")
        session.key("ctrl+o")
        session.wait_log("SW_TEST_START:30:")
        marker_count = session.log().count("SW_TEST_START:")
        session.key("Escape")
        session.wait_log("SolidWorks conversion cancelled")
        assert_no_children(tmp)
        assert sw_cache_count(tmp) == 0
        # Reopen in the same (empty) window after cancelling; the second conversion succeeds.
        (tmp / "delay").write_text("0")
        session.key("ctrl+o")
        session.wait_log_count("SW_TEST_START:", marker_count + 1)
        wait_for(lambda: sw_cache_count(tmp) >= 1, message="converted cache after reopen")
        wait_loaded(session, "slow.sldprt")
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        assert_no_children(tmp)
        assert "SolidWorks conversion failed" not in session.log()
    finally:
        session.close()


def test_replace(tmp, display, wrapper, slow, pair):
    session = Session(
        tmp,
        display,
        wrapper,
        args=[str(pair)],
        env_extra={"CTEST_OPEN_DIALOG_FILE": str(slow)},
    )
    try:
        (tmp / "delay").write_text("30")
        session.key("ctrl+o")
        session.wait_log("SW_TEST_START:30:")
        (tmp / "delay").write_text("0")
        session.key("ctrl+o")
        session.wait_log_count("SW_TEST_START:", 2)
        wait_for(lambda: sw_cache_count(tmp) >= 1, message="replacement conversion")
        wait_loaded(session, "slow.sldprt")
        assert_no_children(tmp)
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        log = session.log()
        assert "SolidWorks conversion cancelled" not in log, log
        assert "SolidWorks conversion failed" not in log, log
    finally:
        session.close()


def test_failure(tmp, display, wrapper, pair, broken):
    session = Session(
        tmp,
        display,
        wrapper,
        args=[str(pair)],
        env_extra={"CTEST_OPEN_DIALOG_FILE": str(broken)},
    )
    try:
        (tmp / "delay").write_text("0")
        session.key("ctrl+o")
        session.wait_log("SolidWorks conversion failed:", timeout=30)
        # The failure notification is raised before the previous title is restored.
        wait_loaded(session, "pair.step")
        assert_no_children(tmp)
        assert sw_cache_count(tmp) == 0
        session.key("ctrl+q")
        assert session.wait_exit() == 0
    finally:
        session.close()


def test_exit_during_conversion(tmp, display, wrapper, pair, slow):
    session = Session(
        tmp,
        display,
        wrapper,
        args=[str(pair)],
        env_extra={"CTEST_OPEN_DIALOG_FILE": str(slow)},
    )
    try:
        (tmp / "delay").write_text("30")
        session.key("ctrl+o")
        session.wait_log("SW_TEST_START:30:")
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        assert_no_children(tmp)
        assert sw_cache_count(tmp) == 0
    finally:
        session.close()


def start_closed_pipe_conversion(session, tmp):
    delay_file = tmp / "delay"
    closed = tmp / "closed"
    closed.unlink(missing_ok=True)
    delay_file.write_text("close:30")
    session.key("ctrl+o")
    session.wait_log("SW_TEST_START:close:30:")
    wait_for(lambda: closed.exists(), timeout=10, message="converter closing its pipes")
    # Give the monitor thread time to observe EOF and enter its child-reaping wait.
    time.sleep(0.3)


def test_cancel_after_pipes_close(tmp, display, wrapper, pair, slow):
    session = Session(
        tmp,
        display,
        wrapper,
        args=[str(pair)],
        env_extra={"CTEST_OPEN_DIALOG_FILE": str(slow)},
    )
    try:
        start_closed_pipe_conversion(session, tmp)
        started = time.monotonic()
        session.key("Escape")
        session.wait_log("SolidWorks conversion cancelled", timeout=2.0)
        assert time.monotonic() - started < 2.0
        assert_no_children(tmp, timeout=5)
        assert sw_cache_count(tmp) == 0
        session.key("ctrl+q")
        assert session.wait_exit() == 0
    finally:
        session.close()


def test_exit_after_pipes_close(tmp, display, wrapper, pair, slow):
    session = Session(
        tmp,
        display,
        wrapper,
        args=[str(pair)],
        env_extra={"CTEST_OPEN_DIALOG_FILE": str(slow)},
    )
    try:
        start_closed_pipe_conversion(session, tmp)
        started = time.monotonic()
        session.key("ctrl+q")
        assert session.wait_exit(timeout=3.0) == 0
        assert time.monotonic() - started < 2.0
        assert_no_children(tmp, timeout=5)
        assert sw_cache_count(tmp) == 0
    finally:
        session.close()


def reset_tmp(tmp):
    for name in ("cache", "pids", "closed", "delay"):
        path = tmp / name
        if path.is_dir():
            shutil.rmtree(path)
        else:
            path.unlink(missing_ok=True)


def main():
    reason = skip_reason()
    if reason:
        print(f"SKIPPED: {reason}")
        return
    with tempfile.TemporaryDirectory() as tmp_name, PrivateXvfb() as xvfb:
        tmp = Path(tmp_name)
        wrapper = tmp / "slow-swview"
        make_wrapper(wrapper)
        pair = ROOT / "testing/measurements/pair.step"
        assert pair.is_file(), pair
        slow = tmp / "slow.sldprt"
        make_fixture(slow)
        broken = tmp / "broken.sldasm"
        broken.write_bytes(b"broken")
        scenarios = (
            lambda: test_cancel_and_reopen(tmp, xvfb.display, wrapper, slow, pair),
            lambda: test_replace(tmp, xvfb.display, wrapper, slow, pair),
            lambda: test_failure(tmp, xvfb.display, wrapper, pair, broken),
            lambda: test_exit_during_conversion(tmp, xvfb.display, wrapper, pair, slow),
            lambda: test_cancel_after_pipes_close(tmp, xvfb.display, wrapper, pair, slow),
            lambda: test_exit_after_pipes_close(tmp, xvfb.display, wrapper, pair, slow),
        )
        for scenario in scenarios:
            reset_tmp(tmp)
            make_fixture(slow)
            scenario()
    print("SW async cancel/replace/failure/success/exit passed")


if __name__ == "__main__":
    main()
