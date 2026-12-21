#!/usr/bin/env python3
"""Benchmark CAD loading, rotation rendering and picking with bin/f3d-clip.

Each invocation of this script uses an isolated temporary cache, config and
working directory.  Input CAD files are only read; their hashes and metadata
are verified before and after the run.  The f3d-clip ``benchmark_cad`` command
is only executed when this script (or the user) explicitly asks for it.

This is a batch/offline CPU wall-clock benchmark, not an interactive frame-rate
measurement and not an exact GPU timer.
"""

import argparse
import hashlib
import json
import math
import os
import platform
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

MARKER_FIRST_FRAME = "BENCHMARK_CAD_FIRST_FRAME"
MARKER_RESULT = "BENCHMARK_CAD "
ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

NOTES = [
    "帧时间为从命令脚本中逐帧调用 Window.render() 的 CPU steady_clock 墙钟毫秒；"
    "包含场景更新、渲染提交与可能的缓冲交换/垂直同步，不是精确 GPU 时间。",
    "脚本通过离屏/窗口批处理方式运行，不能当作真实交互操作（鼠标拖动、事件循环）的帧率实测。",
    "startup_to_first_frame_ms 从 Popen 启动到读取到 BENCHMARK_CAD_FIRST_FRAME 日志行，"
    "包含进程启动、模型加载/转换、首帧渲染以及日志与管道调度延迟，近似误差约几十毫秒量级。",
    "硬件渲染与软件渲染（如 Mesa llvmpipe）差异很大，renderer 字段记录环境信息供区分，"
    "不同渲染环境的数值不应直接比较。",
    "拾取计时来自 PickModelActor 的 CPU 墙钟时间；cold 首次拾取包含定位器/缓存建立，"
    "warm 复用缓存。未命中可能因网格点落在背景或空白区域。",
]


class BenchmarkError(RuntimeError):
    pass


def percentile(values, pct):
    if not values:
        return None
    ordered = sorted(values)
    if len(ordered) == 1:
        return ordered[0]
    rank = (len(ordered) - 1) * pct / 100.0
    low = math.floor(rank)
    high = math.ceil(rank)
    if low == high:
        return ordered[low]
    return ordered[low] + (ordered[high] - ordered[low]) * (rank - low)


def stats(values):
    values = [v for v in values if v is not None]
    if not values:
        return {"count": 0}
    return {
        "count": len(values),
        "min": min(values),
        "p50": percentile(values, 50),
        "p95": percentile(values, 95),
        "max": max(values),
        "mean": statistics.fmean(values),
    }


def parse_resolution(text):
    parts = [p for p in re.split(r"[xX,\s]+", text.strip()) if p]
    if len(parts) != 2:
        raise BenchmarkError(f"--resolution 需要 WxH 或 W,H：{text!r}")
    try:
        width, height = int(parts[0]), int(parts[1])
    except ValueError as exc:
        raise BenchmarkError(f"--resolution 需要整数：{text!r}") from exc
    if width <= 0 or height <= 0:
        raise BenchmarkError(f"--resolution 必须为正数：{text!r}")
    return width, height


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def cad_snapshot(model):
    files = [model]
    if model.suffix.casefold() == ".sldasm":
        files = sorted(
            p for p in model.parent.rglob("*")
            if p.is_file() and p.suffix.casefold() in (".sldprt", ".sldasm")
        )
    snapshot = {}
    for path in files:
        stat = path.stat()
        snapshot[str(path)] = {
            "size": stat.st_size,
            "mtime_ns": stat.st_mtime_ns,
            "sha256": sha256_file(path),
        }
    return snapshot


def sw_model_dirs(cache_root):
    native = cache_root / "swview-native"
    if not native.is_dir():
        return []
    return sorted(p for p in native.glob("*.model") if p.is_dir())


def sw_model_snapshot(cache_root):
    """Snapshot only the model files under swview-native/*.model/.

    Lock files live beside those directories and Mesa/F3D caches share
    XDG_CACHE_HOME; any viewer launch may touch them, so they are excluded.
    """
    snapshot = {}
    for model_dir in sw_model_dirs(cache_root):
        for path in sorted(model_dir.rglob("*")):
            if not path.is_file():
                continue
            stat = path.stat()
            snapshot[f"{model_dir.name}/{path.relative_to(model_dir)}"] = {
                "size": stat.st_size,
                "mtime_ns": stat.st_mtime_ns,
                "sha256": sha256_file(path),
            }
    return snapshot


def require_sw_model(cache_root, context):
    model_dirs = sw_model_dirs(cache_root)
    if len(model_dirs) != 1:
        raise BenchmarkError(
            f"{context}：swview-native/*.model 应恰好有 1 个，实际 {len(model_dirs)} 个"
        )
    model_dir = model_dirs[0]
    for name in ("sw.gltf", "sw.bin"):
        path = model_dir / name
        if not path.is_file() or path.stat().st_size <= 0:
            raise BenchmarkError(f"{context}：{name} 缺失或为空")
    return model_dir


def strip_ansi(text):
    return ANSI_RE.sub("", text)


def parse_result_line(lines):
    for raw in lines:
        line = strip_ansi(raw)
        idx = line.find(MARKER_RESULT)
        if idx < 0:
            continue
        payload = line[idx + len(MARKER_RESULT):].strip()
        try:
            return json.loads(payload)
        except json.JSONDecodeError:
            continue
    return None


def run_with_first_frame(cmd, env, timeout):
    start = time.perf_counter()
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        bufsize=1,
        env=env,
        start_new_session=True,
    )
    lines = []
    first_frame_ms = None

    def reader():
        nonlocal first_frame_ms
        try:
            for line in proc.stdout:
                now = time.perf_counter()
                lines.append(line)
                if first_frame_ms is None and MARKER_FIRST_FRAME in strip_ansi(line):
                    first_frame_ms = (now - start) * 1000.0
        except Exception as exc:  # pragma: no cover - defensive reader
            lines.append(f"[reader error] {exc}\n")

    thread = threading.Thread(target=reader, daemon=True)
    thread.start()
    timed_out = False
    try:
        code = proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        timed_out = True
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        code = proc.wait()
    total_ms = (time.perf_counter() - start) * 1000.0
    thread.join(timeout=5.0)
    return {
        "exit_code": code,
        "timed_out": timed_out,
        "total_ms": total_ms,
        "startup_to_first_frame_ms": first_frame_ms,
        "lines": lines,
        "text": "".join(lines),
    }


def run_simple(cmd, env, timeout):
    start = time.perf_counter()
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        errors="replace",
        env=env,
        start_new_session=True,
    )
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.communicate()
        raise BenchmarkError(f"命令超时（{timeout} 秒）：{' '.join(map(str, cmd))}") from exc
    elapsed_ms = (time.perf_counter() - start) * 1000.0
    return {
        "exit_code": proc.returncode,
        "ms": elapsed_ms,
        "stdout": stdout,
        "stderr": stderr,
    }


def find_swview(viewer, root):
    candidates = [
        os.environ.get("F3D_CLIP_SWVIEW"),
        str(viewer.parent / "swview"),
        str(root / "bin" / "swview"),
        shutil.which("swview"),
    ]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    return None


def summarize_benchmark(bench):
    frames = bench.get("frames_ms", [])
    picking = bench.get("picking", {})
    cold = picking.get("cold", [])
    warm = picking.get("warm", [])
    warm_ms = [p["time_ms"] for p in warm]
    cold_ms = [p["time_ms"] for p in cold]
    warm_hit_ms = [p["time_ms"] for p in warm if p.get("hit")]
    warm_miss_ms = [p["time_ms"] for p in warm if not p.get("hit")]
    frame_total = sum(frames)
    return {
        "frames_count": len(frames),
        "frame_ms": stats(frames),
        "render_fps_from_sum": (len(frames) * 1000.0 / frame_total) if frame_total > 0 else None,
        "fps_from_p50": (1000.0 / percentile(frames, 50)) if frames else None,
        "fps_from_p95": (1000.0 / percentile(frames, 95)) if frames else None,
        "first_pick_ms": picking.get("first_pick", {}).get("time_ms"),
        "first_pick_hit": picking.get("first_pick", {}).get("hit"),
        "cold_hits": picking.get("cold_hits"),
        "cold_misses": picking.get("cold_misses"),
        "warm_hits": picking.get("warm_hits"),
        "warm_misses": picking.get("warm_misses"),
        "cold_pick_ms": stats(cold_ms),
        "warm_pick_ms": stats(warm_ms),
        "warm_hit_pick_ms": stats(warm_hit_ms),
        "warm_miss_pick_ms": stats(warm_miss_ms),
    }


def collect_environment():
    cpu_model = ""
    try:
        for line in Path("/proc/cpuinfo").read_text(errors="replace").splitlines():
            if line.lower().startswith("model name"):
                cpu_model = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    mem_total_kb = None
    try:
        for line in Path("/proc/meminfo").read_text(errors="replace").splitlines():
            if line.startswith("MemTotal:"):
                mem_total_kb = int(line.split()[1])
                break
    except (OSError, ValueError):
        pass
    return {
        "platform": platform.platform(),
        "machine": platform.machine(),
        "cpu_count": os.cpu_count(),
        "cpu_model": cpu_model,
        "mem_total_kb": mem_total_kb,
        "python": sys.version.split()[0],
        "DISPLAY": os.environ.get("DISPLAY"),
        "WAYLAND_DISPLAY": os.environ.get("WAYLAND_DISPLAY"),
        "XDG_SESSION_TYPE": os.environ.get("XDG_SESSION_TYPE"),
    }


def classify_renderer(capabilities):
    renderer_line = ""
    renderer_value = ""
    for raw in (capabilities or "").splitlines():
        line = raw.strip()
        if not line:
            continue
        # Anchor at the start of the line so GLX extension or vendor lines
        # containing "renderer" as a substring are not mistaken for it.
        match = re.match(r"^OpenGL\s+renderer\s+string\s*:\s*(.*)$", line, re.IGNORECASE)
        if match is None:
            match = re.match(r"^Renderer\s*:\s*(.*)$", line, re.IGNORECASE)
        if match is not None and match.group(1).strip():
            renderer_value = match.group(1).strip()
            renderer_line = line
            break
    software_tokens = ("llvmpipe", "softpipe", "swrast", "swiftshader", "software rasterizer")
    if not renderer_value:
        kind = "unknown"
    elif any(token in renderer_value.lower() for token in software_tokens):
        kind = "software"
    else:
        kind = "hardware_or_vendor"
    return {"kind_heuristic": kind, "summary_line": renderer_line[:300]}


def group_summary(trials):
    groups = {}
    for trial in trials:
        key = trial["group"]
        groups.setdefault(key, []).append(trial)
    summary = {}
    for key, items in groups.items():
        summary[key] = {
            "runs": len(items),
            "cache_hits": sum(1 for t in items if t.get("cache_hit") is True),
            "cache_misses": sum(1 for t in items if t.get("cache_hit") is False),
            "total_ms": stats([t["total_ms"] for t in items]),
            "startup_to_first_frame_ms": stats(
                [t["startup_to_first_frame_ms"] for t in items]
            ),
            "render_fps_from_sum": stats(
                [t["summary"]["render_fps_from_sum"] for t in items]
            ),
            "frame_ms": stats(
                [p for t in items for p in t["benchmark"].get("frames_ms", [])]
            ),
            "warm_pick_ms": stats(
                [
                    p["time_ms"]
                    for t in items
                    for p in t["benchmark"].get("picking", {}).get("warm", [])
                ]
            ),
            "first_pick_ms": stats([t["summary"]["first_pick_ms"] for t in items]),
            "warm_hits": sum(t["summary"]["warm_hits"] or 0 for t in items),
            "warm_misses": sum(t["summary"]["warm_misses"] or 0 for t in items),
            "cold_hits": sum(t["summary"]["cold_hits"] or 0 for t in items),
            "cold_misses": sum(t["summary"]["cold_misses"] or 0 for t in items),
        }
    return summary


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(
        description="Benchmark f3d-clip CAD loading, rotation rendering and picking in a temp cache."
    )
    parser.add_argument("model", help="STEP / SolidWorks / glTF model file (read-only input)")
    parser.add_argument("--viewer", default=str(root / "bin" / "f3d-clip"))
    parser.add_argument("--output", help="directory to keep trials.json, summary.json and logs")
    parser.add_argument("--runs", type=int, default=3, help="repetitions per model (default 3)")
    parser.add_argument("--frames", type=int, default=60, help="measured frames per run (1..240)")
    parser.add_argument("--grid", type=int, default=8, help="picking grid edge count (1..32)")
    parser.add_argument("--warmup", type=int, default=2, help="unrecorded warmup frames (0..30)")
    parser.add_argument("--angle", type=float, default=3.0, help="rotation degrees per frame")
    parser.add_argument("--resolution", default="1600,1000", help="WxH or W,H (default 1600,1000)")
    parser.add_argument("--timeout", type=float, default=180.0, help="per-process timeout seconds")
    parser.add_argument("--sw-mode", choices=("auto", "mesh", "brep"), default="auto")
    args = parser.parse_args()

    if args.runs < 1:
        raise BenchmarkError("--runs 必须 >= 1")
    if not 1 <= args.frames <= 240:
        raise BenchmarkError("--frames 必须在 1..240")
    if not 1 <= args.grid <= 32:
        raise BenchmarkError("--grid 必须在 1..32")
    if not 0 <= args.warmup <= 30:
        raise BenchmarkError("--warmup 必须在 0..30")
    if not math.isfinite(args.angle) or not -90 <= args.angle <= 90:
        raise BenchmarkError("--angle 必须在 -90..90 度")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        raise BenchmarkError("--timeout 必须为有限正数")
    width, height = parse_resolution(args.resolution)

    model = Path(args.model).resolve()
    if not model.is_file():
        raise BenchmarkError(f"找不到模型：{model}")
    viewer = Path(args.viewer).resolve()
    if not viewer.is_file():
        raise BenchmarkError(f"找不到查看器：{viewer}")

    is_sw = model.suffix.casefold() in (".sldprt", ".sldasm")
    swview = find_swview(viewer, root) if is_sw else None
    if is_sw and not swview:
        raise BenchmarkError("模型为 SolidWorks 文件，但找不到 swview")

    cad_before = cad_snapshot(model)
    env_info = collect_environment()

    out_dir = Path(args.output).resolve() if args.output else None
    if out_dir:
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / "logs").mkdir(exist_ok=True)

    temp_root = Path(tempfile.mkdtemp(prefix="f3d-benchmark-"))
    trials = []
    conversion_trials = {}
    result_payload = None
    try:
        cache_root = temp_root / "cache"
        config_root = temp_root / "config"
        work_root = temp_root / "work"
        for path in (cache_root, config_root, work_root):
            path.mkdir(parents=True, exist_ok=True)

        base_env = os.environ.copy()
        base_env["XDG_CACHE_HOME"] = str(cache_root)
        base_env["XDG_CONFIG_HOME"] = str(config_root)
        base_env["PYTHONDONTWRITEBYTECODE"] = "1"
        if is_sw:
            base_env["SWVIEW_MODE"] = args.sw_mode

        # For SolidWorks, time conversion alone with swview --convert-only first
        # in a separate isolated cache to separate cold/hit conversion costs.
        if is_sw:
            conv_cache = temp_root / "convert-cache"
            conv_cache.mkdir()
            conv_env = base_env.copy()
            conv_env["XDG_CACHE_HOME"] = str(conv_cache)
            convert_cmd = [str(swview), "--convert-only", str(model)]
            cold = run_simple(convert_cmd, conv_env, args.timeout)
            if cold["exit_code"] != 0:
                raise BenchmarkError(
                    f"SW 冷转换失败（exit {cold['exit_code']}）：{cold['stderr'][-500:]}"
                )
            cold_model_dir = require_sw_model(conv_cache, "SW 冷转换")
            gltf_path = Path(cold["stdout"].strip()).resolve()
            if gltf_path != (cold_model_dir / "sw.gltf").resolve():
                raise BenchmarkError(f"SW 冷转换输出的 glTF 路径与缓存模型不一致：{gltf_path}")
            cold_snapshot = sw_model_snapshot(conv_cache)
            warm = run_simple(convert_cmd, conv_env, args.timeout)
            if warm["exit_code"] != 0:
                raise BenchmarkError(
                    f"SW 缓存转换失败（exit {warm['exit_code']}）：{warm['stderr'][-500:]}"
                )
            warm_model_dir = require_sw_model(conv_cache, "SW 缓存转换")
            warm_path = Path(warm["stdout"].strip()).resolve()
            if warm_path != gltf_path or warm_model_dir != cold_model_dir:
                raise BenchmarkError("SW 缓存命中的 glTF 路径或缓存目录不一致")
            if sw_model_snapshot(conv_cache) != cold_snapshot:
                raise BenchmarkError("SW 缓存命中运行却修改了模型缓存文件")
            conversion_trials = {
                "cold_ms": cold["ms"],
                "hit_ms": warm["ms"],
                "gltf_path": str(gltf_path),
                "cache_key_files": len(cold_snapshot),
                "hit_cache_unchanged": True,
                "verified": True,
            }
            if out_dir:
                (out_dir / "sw_conversion_cold.log").write_text(
                    cold["stdout"] + cold["stderr"]
                )
                (out_dir / "sw_conversion_hit.log").write_text(
                    warm["stdout"] + warm["stderr"]
                )

        cache_state = sw_model_snapshot(cache_root) if is_sw else {}
        for index in range(args.runs):
            script = work_root / f"benchmark-{index}.txt"
            script.write_text(
                f"benchmark_cad {args.frames} {args.grid} {args.warmup} {args.angle}\n"
            )
            output_png = work_root / f"frame-{index}.png"
            cmd = [
                str(viewer),
                str(model),
                f"--resolution={width},{height}",
                "--grid=false",
                "--filename=false",
                "--loading-progress=false",
                f"--command-script={script}",
                f"--output={output_png}",
            ]
            run = run_with_first_frame(cmd, base_env, args.timeout)
            if out_dir:
                log_path = out_dir / "logs" / f"run-{index}.log"
                log_path.write_text(run["text"])
                trial_log = str(log_path)
            else:
                trial_log = None

            if run["timed_out"]:
                raise BenchmarkError(f"第 {index + 1} 次运行超时（{args.timeout} 秒）")
            if run["exit_code"] != 0:
                raise BenchmarkError(
                    f"第 {index + 1} 次运行失败（exit {run['exit_code']}）：{run['text'][-500:]}"
                )
            bench = parse_result_line(run["lines"])
            if bench is None:
                raise BenchmarkError(
                    f"第 {index + 1} 次运行未产生 BENCHMARK_CAD 结果（可能模型无数据或参数非法）："
                    f"{run['text'][-500:]}"
                )
            if run["startup_to_first_frame_ms"] is None:
                raise BenchmarkError(f"第 {index + 1} 次运行未出现首帧完成标志")

            cache_hit = None
            cache_verified = None
            if is_sw:
                cache_after = sw_model_snapshot(cache_root)
                require_sw_model(cache_root, f"第 {index + 1} 次运行")
                if index == 0:
                    if cache_state:
                        raise BenchmarkError("独立缓存目录在首次 SW 运行前已有模型缓存")
                    if cache_after == cache_state:
                        raise BenchmarkError("冷启动运行未写入 SW 模型缓存")
                    cache_hit = False
                else:
                    if not cache_state or cache_after != cache_state:
                        raise BenchmarkError(
                            f"第 {index + 1} 次运行声明命中缓存但 SW 模型文件发生了变化"
                        )
                    cache_hit = True
                cache_verified = True
                cache_state = cache_after
            summary = summarize_benchmark(bench)
            env_renderer = classify_renderer(bench.get("renderer", {}).get("capabilities", ""))
            trial = {
                "index": index,
                "group": ("sw_cold" if cache_hit is False else "sw_cache_hit")
                if is_sw else "model",
                "model": str(model),
                "is_solidworks": is_sw,
                "cache_hit": cache_hit,
                "cache_verified": cache_verified,
                "total_ms": run["total_ms"],
                "startup_to_first_frame_ms": run["startup_to_first_frame_ms"],
                "startup_to_first_frame_note": "近似值：读到首帧日志行的墙钟时间，含管道/调度延迟",
                "exit_code": run["exit_code"],
                "log": trial_log,
                "renderer_environment": env_renderer,
                "summary": summary,
                "benchmark": bench,
            }
            trials.append(trial)

        cad_after = cad_snapshot(model)
        if cad_before != cad_after:
            raise BenchmarkError("输入 CAD 文件或引用文件在基准运行期间发生变化")

        result_payload = {
            "schema": "benchmark_cad_report_v1",
            "model": str(model),
            "viewer": str(viewer),
            "resolution": [width, height],
            "runs": args.runs,
            "frames": args.frames,
            "grid": args.grid,
            "warmup": args.warmup,
            "angle_deg": args.angle,
            "timeout_seconds": args.timeout,
            "isolated_cache": True,
            "input_cad": {
                "unchanged": True,
                "files": {
                    "count": len(cad_before),
                    "snapshot": cad_before,
                },
            },
            "environment": env_info,
            "sw_conversion": conversion_trials if is_sw else None,
            "notes": NOTES,
            "trials": trials,
            "summary": group_summary(trials),
        }
    finally:
        shutil.rmtree(temp_root, ignore_errors=True)

    text = json.dumps(result_payload, ensure_ascii=False, indent=2)
    if out_dir:
        (out_dir / "trials.json").write_text(
            json.dumps(trials, ensure_ascii=False, indent=2) + "\n"
        )
        (out_dir / "summary.json").write_text(text + "\n")
    print(text)


if __name__ == "__main__":
    try:
        main()
    except BenchmarkError as exc:
        print(f"benchmark_cad: 错误：{exc}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("benchmark_cad: 已中断", file=sys.stderr)
        sys.exit(130)
