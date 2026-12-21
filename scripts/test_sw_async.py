"""Interactive async SolidWorks conversion regression (private Xvfb + xdotool).

Uses only synthetic fixtures and a temporary launcher wrapper that can delay conversion so
cancellation, replacement, failure, success and exit cleanup are deterministic. The viewer and
all window operations run on a private Xvfb display owned by this test.
"""
import json
import math
import os
from pathlib import Path
import re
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
        XDG_CONFIG_HOME=str(tmp / "config"),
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
    def __init__(self, tmp, display, wrapper, env_extra=None, args=(), command=None):
        self.tmp = tmp
        self.log_path = tmp / f"viewer-{time.time_ns()}.log"
        self.log_file = open(self.log_path, "w+")
        self.env = viewer_env(tmp, display, wrapper)
        if env_extra:
            self.env.update(env_extra)
        if command is None:
            command = [str(viewer_binary())]
            font = Path("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc")
            if font.is_file():
                command.append(f"--font-file={font}")
            command += ["--resolution=720,480", *args]
        else:
            command = list(command)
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

    def scroll(self, clicks=3):
        self.focus()
        self._xdotool("mousemove", "--window", self.window, "360", "240")
        result = self._xdotool("click", "--repeat", str(clicks), "--delay", "80", "4")
        if result.returncode != 0:
            raise AssertionError(f"xdotool scroll failed: {result.stderr}")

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
        "echo \"SW_TEST_ARGS:$1:$2\" >&2\n"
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


def load_saved_state(statefile):
    """Read a saved statefile, resolving relative file entries against its directory."""
    state = json.loads(statefile.read_text(encoding="utf-8"))
    base = statefile.parent

    def resolve(value):
        path = Path(value)
        return (path if path.is_absolute() else base / path).resolve()

    return {
        "files": [resolve(value) for value in state["files"]],
        "groups": [
            (group["key"], [resolve(value) for value in group["files"]])
            for group in state["file_groups"]["groups"]
        ],
        "current": state["file_groups"]["current"],
        "camera": state["camera"],
    }


def save_state(session, statefile):
    saved_before = session.log().count("Statefile saved to ")
    statefile.unlink(missing_ok=True)
    session.key("ctrl+shift+s")
    session.wait_log_count("Statefile saved to ", saved_before + 1)
    wait_for(lambda: statefile.is_file(), timeout=5, message="statefile on disk")
    saved = re.findall(r"Statefile saved to (.+)", session.log())[-1].strip()
    saved_path = Path(saved)
    if not saved_path.is_absolute():
        saved_path = Path(session.tmp) / saved_path
    return load_saved_state(saved_path)


def camera_from_state(state):
    camera = state["camera"]
    return {
        "position": list(camera["position"]),
        "focal_point": list(camera["focal_point"]),
        "view_up": list(camera["view_up"]),
        "view_angle": camera["view_angle"],
    }


def cameras_equal(first, second, tolerance=1e-3):
    for key in ("position", "focal_point", "view_up"):
        if any(abs(a - b) > tolerance for a, b in zip(first[key], second[key])):
            return False
    return abs(first["view_angle"] - second["view_angle"]) <= tolerance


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
    for name in ("cache", "config", "pids", "closed", "delay", "F3D"):
        path = tmp / name
        if path.is_dir():
            shutil.rmtree(path)
        else:
            path.unlink(missing_ok=True)
    for path in tmp.glob("state-*.json"):
        path.unlink(missing_ok=True)


def launcher_command(name, source, appdir, statefile):
    viewer_args = ["--resolution=720,480", f"--statefile-filename={statefile}"]
    if name == "swview":
        return [str(ROOT / "bin/swview"), str(source), *viewer_args], None
    if name == "f3d-clip":
        return [str(ROOT / "bin/f3d-clip"), str(source), *viewer_args], None
    if name == "payload-swview":
        command = [str(ROOT / "payload/usr/bin/swview"), str(source), *viewer_args]
    else:
        command = [str(ROOT / "payload/usr/bin/f3d-clip"), str(source), *viewer_args]
    return command, {"F3D_CLIP_APPDIR": str(appdir)}


def make_appdir(tmp):
    appdir = tmp / "app"
    bindir = appdir / "usr/bin"
    bindir.mkdir(parents=True, exist_ok=True)
    link = bindir / "f3d"
    if not link.exists():
        link.symlink_to(viewer_binary())
    return appdir


def wait_converting(session, filename, timeout=20.0):
    def check():
        title = session.name()
        return title if "正在转换" in title and filename in title else None

    wait_for(check, timeout=timeout, message=f"converting window title for {filename}")


def test_startup_launcher(tmp, display, wrapper, launcher, slow, other, appdir):
    statefile = tmp / f"state-{launcher}.json"
    command, env_extra = launcher_command(launcher, slow, appdir, statefile)
    (tmp / "delay").write_text("30")
    session = Session(tmp, display, wrapper, env_extra=env_extra, command=command)
    try:
        wait_converting(session, slow.name)
        session.wait_log("SW_TEST_START:30:")
        assert session.proc.poll() is None
        assert sw_cache_count(tmp) == 0
        # Conversion runs in --convert-only subprocesses, never by relaunching a viewer.
        session.wait_log("SW_TEST_ARGS:--convert-only:")
        session.key("Escape")
        session.wait_log("SolidWorks conversion cancelled")
        assert_no_children(tmp)
        assert sw_cache_count(tmp) == 0
        wait_for(session._find_window, message="window after cancelling startup conversion")
        assert "正在转换" not in session.name()
        # Retry the original CAD path in the empty window.
        (tmp / "delay").write_text("0")
        session.key("F5")
        session.wait_log_count("SW_TEST_START:", 2)
        wait_for(lambda: sw_cache_count(tmp) >= 1, message="startup retry conversion")
        wait_loaded(session, slow.name)
        title = session.name()
        assert "sw.gltf" not in title, title
        log = session.log()
        assert f"SW_TEST_START:0:{slow.resolve()}" in log, log[-2000:]
        for line in log.splitlines():
            if line.startswith("SW_TEST_ARGS:"):
                assert line.startswith("SW_TEST_ARGS:--convert-only:"), line
        # Saved sessions keep the original CAD path instead of the display cache.
        state = save_state(session, statefile)
        assert state["files"] == [slow.resolve()], state["files"]
        assert state["current"] == 0, state["current"]
        assert state["groups"][0][1] == [slow.resolve()], state["groups"]
        # F5 on a loaded model reloads through the original path and shared cache.
        before = session.log().count("SW_TEST_START:")
        session.key("F5")
        session.wait_log_count("SW_TEST_START:", before + 1)
        wait_for(lambda: not subtree_alive(tmp), message="reload conversion to exit")
        wait_loaded(session, slow.name)
        assert sw_cache_count(tmp) == 1
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        assert_no_children(tmp)
    finally:
        session.close()


def test_startup_empty_cancel_exit(tmp, display, wrapper, slow):
    command = [str(ROOT / "bin/swview"), str(slow), "--resolution=720,480"]
    (tmp / "delay").write_text("30")
    session = Session(tmp, display, wrapper, command=command)
    try:
        wait_converting(session, slow.name)
        session.wait_log("SW_TEST_START:30:")
        session.key("Escape")
        session.wait_log("SolidWorks conversion cancelled")
        assert_no_children(tmp)
        assert sw_cache_count(tmp) == 0
        wait_for(session._find_window, message="empty window after cancel")
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        assert_no_children(tmp)
    finally:
        session.close()


def test_startup_cancel_navigation(tmp, display, wrapper, slow, other):
    command = [
        str(ROOT / "bin/swview"),
        str(slow),
        str(other),
        "--resolution=720,480",
    ]
    (tmp / "delay").write_text("30")
    session = Session(tmp, display, wrapper, command=command)
    try:
        wait_converting(session, slow.name)
        session.wait_log("SW_TEST_START:30:")
        session.key("Escape")
        session.wait_log("SolidWorks conversion cancelled")
        assert_no_children(tmp)
        assert sw_cache_count(tmp) == 0
        (tmp / "delay").write_text("0")
        session.key("Down")
        session.wait_log_count("SW_TEST_START:", 2)
        wait_for(lambda: sw_cache_count(tmp) >= 1, message="navigation conversion")
        wait_loaded(session, other.name)
        assert "(2/2)" in session.name(), session.name()
        assert sw_cache_count(tmp) == 1
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        assert_no_children(tmp)
    finally:
        session.close()


def test_startup_camera(tmp, display, wrapper, slow):
    baseline_state = tmp / "state-baseline.json"
    baseline_command = [
        str(ROOT / "bin/swview"),
        str(slow),
        "--resolution=720,480",
        f"--statefile-filename={baseline_state}",
    ]
    (tmp / "delay").write_text("0")
    baseline_session = Session(tmp, display, wrapper, command=baseline_command)
    try:
        wait_loaded(baseline_session, slow.name)
        baseline_state_data = save_state(baseline_session, baseline_state)
        assert baseline_state_data["files"] == [slow.resolve()], baseline_state_data["files"]
        baseline_camera = camera_from_state(baseline_state_data)
        baseline_session.key("ctrl+q")
        assert baseline_session.wait_exit() == 0
    finally:
        baseline_session.close()
    reset_tmp(tmp)
    make_fixture(slow)

    retry_state = tmp / "state-camera.json"
    retry_command = [
        str(ROOT / "bin/swview"),
        str(slow),
        "--resolution=720,480",
        f"--statefile-filename={retry_state}",
    ]
    (tmp / "delay").write_text("30")
    session = Session(tmp, display, wrapper, command=retry_command)
    try:
        wait_converting(session, slow.name)
        session.wait_log("SW_TEST_START:30:")
        session.key("Escape")
        session.wait_log("SolidWorks conversion cancelled")
        assert_no_children(tmp)
        (tmp / "delay").write_text("0")
        session.key("F5")
        session.wait_log_count("SW_TEST_START:", 2)
        wait_for(lambda: sw_cache_count(tmp) >= 1, message="camera retry conversion")
        wait_loaded(session, slow.name)
        retry_state_data = save_state(session, retry_state)
        assert retry_state_data["files"] == [slow.resolve()], retry_state_data["files"]
        retry_camera = camera_from_state(retry_state_data)
        assert cameras_equal(retry_camera, baseline_camera), (retry_camera, baseline_camera)
        distance = math.dist(retry_camera["position"], retry_camera["focal_point"])
        assert distance > 1.0, retry_camera
        # F5 on an existing model keeps the user camera instead of re-framing.
        session.scroll(3)
        time.sleep(0.5)
        zoomed_camera = camera_from_state(save_state(session, retry_state))
        assert not cameras_equal(zoomed_camera, baseline_camera), zoomed_camera
        before = session.log().count("SW_TEST_START:")
        session.key("F5")
        session.wait_log_count("SW_TEST_START:", before + 1)
        wait_for(lambda: not subtree_alive(tmp), message="reload conversion to exit")
        time.sleep(0.5)
        wait_loaded(session, slow.name)
        reloaded_camera = camera_from_state(save_state(session, retry_state))
        assert cameras_equal(reloaded_camera, zoomed_camera), (reloaded_camera, zoomed_camera)
        session.key("ctrl+q")
        assert session.wait_exit() == 0
        assert_no_children(tmp)
    finally:
        session.close()


def test_launcher_dispatch(tmp):
    appdir = tmp / "fake-app"
    bindir = appdir / "usr/bin"
    bindir.mkdir(parents=True, exist_ok=True)
    record = tmp / "viewer-record"
    viewer = bindir / "f3d"
    viewer.write_text(
        "#!/bin/sh\n"
        "{\n"
        "  echo LAUNCH\n"
        "  for a in \"$@\"; do echo \"ARG:$a\"; done\n"
        "  echo \"ENV_MODE:${SWVIEW_MODE:-}\"\n"
        "  echo \"ENV_APPEARANCE:${SWVIEW_SOURCE_APPEARANCE:-}\"\n"
        "  echo \"ENV_ACTIVE:${F3D_SWVIEW_ACTIVE:-}\"\n"
        "  echo \"ENV_SWVIEW:${F3D_CLIP_SWVIEW:-}\"\n"
        "} >> \"$F3D_TEST_RECORD\"\n"
    )
    viewer.chmod(0o755)
    part = tmp / "测试 Model.SldPrt"
    make_fixture(part)
    env = dict(os.environ)
    env.pop("F3D_SWVIEW_ACTIVE", None)
    env.pop("F3D_CLIP_SWVIEW", None)
    env.update(F3D_CLIP_APPDIR=str(appdir), F3D_TEST_RECORD=str(record))
    for launcher, args, mode in (
        (ROOT / "payload/usr/bin/f3d-clip", ["--mode=mesh", "--resolution=720,480"], "mesh"),
        (ROOT / "payload/usr/bin/swview", ["--mode=brep"], "brep"),
    ):
        record.unlink(missing_ok=True)
        result = subprocess.run(
            [str(launcher), str(part), *args],
            cwd=tmp,
            env=env,
            capture_output=True,
            text=True,
            timeout=20,
        )
        assert result.returncode == 0, result.stderr
        lines = record.read_text().splitlines()
        assert lines.count("LAUNCH") == 1, lines
        assert f"ARG:{part.resolve()}" in lines, lines
        assert "ARG:--scene-hierarchy" in lines, lines
        assert f"ARG:{args[0]}" not in lines, lines
        assert f"ENV_MODE:{mode}" in lines, lines
        assert "ENV_APPEARANCE:1" in lines, lines
        assert "ENV_ACTIVE:1" in lines, lines
        assert str(ROOT / "payload/usr/bin/swview") in "\n".join(lines), lines


def test_swview_version_and_errors(tmp):
    part = tmp / "warm.SLDPRT"
    make_fixture(part)
    env = dict(
        os.environ,
        XDG_CACHE_HOME=str(tmp / "version-cache"),
        SWVIEW_MODE="auto",
        SWVIEW_SOURCE_APPEARANCE="1",
        SWVIEW_PROGRESS="0",
    )
    for args, expected in (
        ((), 2),
        ((str(part), "--mode=bad"), 2),
        ((str(tmp / "missing.sldprt"),), 1),
    ):
        result = subprocess.run(
            [str(ROOT / "bin/swview"), *args],
            cwd=tmp,
            env=env,
            capture_output=True,
            text=True,
            timeout=20,
        )
        assert result.returncode == expected, (args, result.returncode, result.stderr)
    drawing = tmp / "drawing.slddrw"
    make_fixture(drawing)
    result = subprocess.run(
        [str(ROOT / "bin/swview"), str(drawing)],
        cwd=tmp,
        env=env,
        capture_output=True,
        text=True,
        timeout=20,
    )
    assert result.returncode == 2 and "工程图" in result.stderr, result.stderr
    bad_appearance = subprocess.run(
        [str(ROOT / "bin/swview"), str(part)],
        cwd=tmp,
        env=dict(env, SWVIEW_SOURCE_APPEARANCE="2"),
        capture_output=True,
        text=True,
        timeout=20,
    )
    assert bad_appearance.returncode == 2, bad_appearance.stderr
    # The viewer exits on --version before loading files, so swview must still convert
    # synchronously to keep cache warm-up deterministic.
    result = subprocess.run(
        [str(ROOT / "bin/swview"), str(part), "--version"],
        cwd=tmp,
        env=env,
        capture_output=True,
        text=True,
        timeout=90,
    )
    assert result.returncode == 0, result.stderr
    assert "Version:" in result.stdout + result.stderr
    cache = tmp / "version-cache/swview-native"
    assert len(list(cache.glob("*.model/sw.bin"))) == 1, list(cache.iterdir())


def test_windows_launcher_args(tmp):
    import importlib.util

    spec = importlib.util.spec_from_file_location(
        "f3d_clip_win_test", ROOT / "packaging/windows/f3d_clip_win.py"
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    part = tmp / "win.SldAsm"
    make_fixture(part)
    converted = tmp / "win.gltf"
    converted.write_text("{}")
    calls = []
    conversions = []
    saved_argv = sys.argv
    saved_env = {
        key: os.environ.get(key)
        for key in ("SWVIEW_MODE", "SWVIEW_SOURCE_APPEARANCE", "SWVIEW_PROGRESS")
    }
    old_convert = module.convert_sw
    old_run = module.run_viewer
    try:

        def fake_convert(source, mode, appearance):
            conversions.append((source, mode, appearance))
            return converted

        def fake_run(args):
            calls.append(list(args))
            return 0

        module.convert_sw = fake_convert
        module.run_viewer = fake_run

        def invoke(args, env_extra=None):
            calls.clear()
            conversions.clear()
            for key in saved_env:
                os.environ.pop(key, None)
            if env_extra:
                os.environ.update(env_extra)
            sys.argv = ["f3d_clip_win.py", *args]
            return module.main()

        # --mode= before and after the file, with viewer options before the file.
        assert invoke(["--mode=brep", str(part)]) == 0
        assert not conversions
        assert calls[-1][0] == str(part.resolve()), calls[-1]
        assert "--scene-hierarchy" in calls[-1], calls[-1]
        assert "--mode=brep" not in calls[-1], calls[-1]
        assert os.environ["SWVIEW_MODE"] == "brep"
        assert os.environ["SWVIEW_SOURCE_APPEARANCE"] == "1"

        assert invoke([str(part), "--mode=mesh", "--resolution=720,480"]) == 0
        assert not conversions
        assert calls[-1][0] == str(part.resolve()), calls[-1]
        assert "--scene-hierarchy" in calls[-1], calls[-1]
        assert "--resolution=720,480" in calls[-1], calls[-1]
        assert "--mode=mesh" not in calls[-1], calls[-1]
        assert os.environ["SWVIEW_MODE"] == "mesh"

        leading_source, leading_mode, leading_appearance, leading_rest = module.parse_sw_args(
            ["--resolution=720,480", "--mode=auto", "--verbose=debug", str(part), "--show-grid"]
        )
        assert leading_source == part.resolve()
        assert leading_mode == "auto"
        assert leading_appearance == "1"
        assert leading_rest == ["--resolution=720,480", "--verbose=debug", "--show-grid"]
        assert invoke(
            ["--resolution=720,480", "--mode=auto", "--verbose=debug", str(part), "--show-grid"]
        ) == 0
        assert not conversions
        assert calls[-1][0] == str(part.resolve()), calls[-1]
        for option in ("--resolution=720,480", "--verbose=debug", "--show-grid"):
            assert option in calls[-1], calls[-1]
        assert "--mode=auto" not in calls[-1], calls[-1]

        # Early-exit flags before and after the file still convert synchronously.
        assert invoke(["--resolution=720,480", str(part), "--version"]) == 0
        assert conversions == [(part.resolve(), "auto", "1")], conversions
        assert calls[-1][0] == str(converted), calls[-1]
        assert "--version" in calls[-1], calls[-1]
        assert "--resolution=720,480" in calls[-1], calls[-1]

        assert invoke(["--version", "--mode=mesh", str(part)]) == 0
        assert conversions == [(part.resolve(), "mesh", "1")], conversions
        assert calls[-1][0] == str(converted), calls[-1]
        assert "--version" in calls[-1], calls[-1]

        # --convert-only accepts --mode= on both sides and viewer options before the file.
        import io

        buffer = io.BytesIO()
        stream = io.TextIOWrapper(buffer)
        saved_stdout = sys.stdout
        try:
            sys.stdout = stream
            assert invoke(
                ["--convert-only", "--resolution=720,480", str(part), "--mode=brep"]
            ) == 0
            stream.flush()
        finally:
            sys.stdout = saved_stdout
        assert conversions == [(part.resolve(), "brep", "1")], conversions
        assert buffer.getvalue() == str(converted).encode(), buffer.getvalue()
        assert not calls

        # Launching with no arguments opens an empty viewer window without converting.
        assert invoke([]) == 0
        assert not conversions
        assert calls == [[]], calls

        for bad_args, env_extra in (
            ([str(part), "--mode=bad"], None),
            (["--mode=bad", str(part)], None),
            (["--convert-only"], None),
            ([str(part)], {"SWVIEW_SOURCE_APPEARANCE": "2"}),
        ):
            try:
                invoke(bad_args, env_extra)
            except SystemExit:
                pass
            else:
                raise AssertionError(f"expected SystemExit for {bad_args}, {env_extra}")
            assert not conversions and not calls
    finally:
        sys.argv = saved_argv
        module.convert_sw = old_convert
        module.run_viewer = old_run
        for key, value in saved_env.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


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
        other = tmp / "other.sldprt"
        make_fixture(other)
        broken = tmp / "broken.sldasm"
        broken.write_bytes(b"broken")
        appdir = make_appdir(tmp)
        test_swview_version_and_errors(tmp)
        test_windows_launcher_args(tmp)
        test_launcher_dispatch(tmp)
        reset_tmp(tmp)
        startup_scenarios = tuple(
            (lambda launcher=launcher: test_startup_launcher(
                tmp, xvfb.display, wrapper, launcher, slow, other, appdir
            ))
            for launcher in ("swview", "f3d-clip", "payload-swview", "payload-f3d-clip")
        )
        scenarios = (
            *startup_scenarios,
            lambda: test_startup_empty_cancel_exit(tmp, xvfb.display, wrapper, slow),
            lambda: test_startup_cancel_navigation(tmp, xvfb.display, wrapper, slow, other),
            lambda: test_startup_camera(tmp, xvfb.display, wrapper, slow),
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
            make_fixture(other)
            scenario()
    print("SW async startup/cancel/replace/failure/success/exit passed")


if __name__ == "__main__":
    main()
