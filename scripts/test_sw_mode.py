"""Exercise the SolidWorks auto/brep mode command under Xvfb."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from test_sw_conversion import ROOT, make_fixture


def main():
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        part = directory / "零件 ' A.SldPrt"
        new_part = directory / "new_part.SldPrt"
        invalid_part = directory / "invalid.SldPrt"
        make_fixture(part)
        make_fixture(new_part)
        make_fixture(invalid_part)

        log = directory / "swview-calls.log"
        real_swview = ROOT / "bin/swview"
        wrapper = directory / "swview-wrapper"
        wrapper.write_text(
            "#!/bin/sh\n"
            f"printf '%s\\n' '===CALL===' >> {shlex.quote(str(log))}\n"
            f"for arg in \"$@\"; do printf '%s\\n' \"$arg\" >> {shlex.quote(str(log))}; done\n"
            "if [ \"$1\" = \"--convert-only\" ] && [ -n \"$2\" ]; then\n"
            f"  exec {shlex.quote(str(real_swview))} --convert-only \"$2\" --mode=mesh\n"
            "fi\n"
            f"exec {shlex.quote(str(real_swview))} \"$@\"\n"
        )
        wrapper.chmod(0o755)

        env = dict(os.environ, XDG_CACHE_HOME=tmp, CTEST_OPEN_DIALOG_FILE=str(new_part),
                   SWVIEW_MODE="auto", SWVIEW_PROGRESS="0",
                   F3D_CLIP_SWVIEW=str(wrapper))

        def run(*args):
            return subprocess.run([ROOT / "bin/f3d-clip", "--resolution=720,480", *args],
                                  cwd=tmp, env=env, capture_output=True, text=True,
                                  timeout=90)

        def conversion_calls():
            if not log.exists():
                return []
            calls = []
            for block in log.read_text().split("===CALL===\n"):
                args = block.splitlines()
                if args and args[0] == "--convert-only":
                    calls.append(args)
            return calls

        def check_call(args, path, mode):
            assert args[0] == "--convert-only", args
            assert len(args) >= 2, args
            assert Path(args[1]).name == path.name, (args, path)
            recorded = Path(args[1])
            if recorded.is_absolute():
                assert recorded.resolve() == path.resolve(), (recorded, path)
            assert "swview-native" not in args[1] and ".model" not in args[1], args
            mode_args = [arg for arg in args if arg.startswith("--mode=")]
            assert all(arg in ("--mode=auto", "--mode=brep") for arg in mode_args), args
            if mode == "brep":
                assert "--mode=brep" in args, args
            else:
                assert "--mode=brep" not in args, args

        commands = (
            "sw_mode brep\n"
            "reload_current_file_group\n"
            "save_statefile brep.json\n"
            "open_file_dialog\n"
            "sw_mode brep\n"
            "sw_mode auto\n"
            "reload_current_file_group\n"
            "save_statefile after.json\n"
        )
        (directory / "commands").write_text(commands)
        result = run(part, "--command-script=commands", "--output=mode.png")
        assert result.returncode == 0, result.stderr

        calls = conversion_calls()
        # F5 calls swview again. The converter reuses the cached model.
        expected_calls = [(part, "auto"), (part, "brep"), (part, "brep"),
                          (new_part, "auto"), (new_part, "brep"),
                          (new_part, "auto"), (new_part, "auto")]
        assert len(calls) == len(expected_calls), calls
        for args, (path, mode) in zip(calls, expected_calls):
            check_call(args, path, mode)
        assert calls[0][2:] == calls[3][2:] == []
        assert calls[5][2:] == calls[6][2:] == ["--mode=auto"]
        assert len(list((directory / "swview-native").glob("*.model/sw.bin"))) == 2
        assert (directory / "mode.png").stat().st_size > 0

        for name, expected in (("brep.json", part.name), ("after.json", new_part.name)):
            state = json.loads((directory / name).read_text())
            assert [Path(f).name for f in state["files"]] == [expected], state["files"]
            assert all(Path(f).suffix.lower() == ".sldprt" for f in state["files"]), state
            assert all("swview-native" not in f and ".model" not in f
                       for f in state["files"]), state
            groups = state["file_groups"]
            assert [Path(f).name for f in
                    groups["groups"][groups["current"]]["files"]] == [expected]

        def check_rejected(result):
            assert result.returncode >= 0, result.returncode
            assert "Command: sw_mode" in result.stderr and "Ignoring." in result.stderr, result.stderr

        # The command runner stops at the first error, so isolate each rejection.
        for command in ("sw_mode nope", "sw_mode", "sw_mode brep extra"):
            before = len(conversion_calls())
            (directory / "bad-commands").write_text(command + "\n")
            result = run(invalid_part, "--command-script=bad-commands", "--output=bad.png")
            check_rejected(result)
            bad_calls = conversion_calls()[before:]
            assert len(bad_calls) == 1, bad_calls
            check_call(bad_calls[0], invalid_part, "auto")

        before = len(conversion_calls())
        (directory / "step-commands").write_text("sw_mode brep\n")
        result = run(ROOT / "testing/measurements/pair.step",
                     "--command-script=step-commands", "--output=step.png")
        check_rejected(result)
        assert len(conversion_calls()) == before

        print("SW auto/brep mode switching, reload reuse, new-file isolation and rejection passed")


if __name__ == "__main__":
    main()
