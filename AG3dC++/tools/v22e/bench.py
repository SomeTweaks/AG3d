#!/usr/bin/env python3
"""AG3D v22 benchmark harness (tools/v22e/bench.py).

Runs the headless AG3D editor N times against a shipped Release\\vXX directory
and turns ``editor_log.txt`` into a machine-readable + human-readable report.

Environment injected for every run (AG3D_DEMO_CITY=1, AG3D_QUIT_AFTER=600,
AG3D_RAYTEST=1); AG3D_QUIT_AFTER can be overridden with ``--quit-after``.

Parsed per run:
  * ``RENDER fps=... cpu=...ms gpu=...ms shadow=... sky=... terrain=...``
    ``grass=... trees=... models=... copy=... water=... parts=... cloud=...``
    ``over=...``          - frame rate + per-pass GPU milliseconds
  * ``CPUTIM ui=...ms submit=...ms frame=...ms``  - per-frame CPU breakdown
  * ``RAYTEST ... maxErr=...px``                  - picking ray round-trip error
  * any line containing ``ERROR``                 - error scan

Frame-time source per sample (best available, first wins per run pool):
  1. CPUTIM ``frame=`` samples   (actual per-frame wall time, ms)
  2. RENDER ``fps`` inverted     (1000/fps ms per frame; paced fps!)
Frame budget: mean AND p95 frame ms; WARN when either exceeds ``--budget-ms``
(default 33.3 ms).  The report is always written, whether or not the budget is
exceeded, whether or not individual runs failed, and whether or not ERROR
lines were seen.

Outputs (defaults, always written together):
  F:\\WinTemp\\bench_v22.json
  F:\\WinTemp\\bench_v22.md
Per-run raw logs are saved under ``--log-dir`` (default F:\\WinTemp\\v22e_bench).

Exit code 0 whenever both report files were written; non-zero only when the
report itself could not be produced (e.g. --exe-dir does not exist).

CLI:
    python bench.py --exe-dir F:\\AG3D\\Release\\v21 --runs 3
"""

from __future__ import annotations

import argparse
import json
import math
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

# ---------------------------------------------------------------------------
# Constants (mirror tools/v22e/benchlib.h)
# ---------------------------------------------------------------------------

DEFAULT_BUDGET_MS = 33.3          # kDefaultBudgetMs
P95 = 0.95                        # kP95
K_PERCENTILE_METHOD = "linear interpolation, inclusive (type 7 / numpy default)"

EXE_NAME = "ag3d_editor.exe"
LOG_NAME = "editor_log.txt"

# Real log location hard-coded in src/Editor/Main/EditorMain.cpp LogOpen():
RELEASE_ROOT = pathlib.Path(r"F:\AG3D\Release")
RELEASE_LOG = RELEASE_ROOT / LOG_NAME

RENDER_PASS_NAMES = [
    "shadow", "sky", "terrain", "grass", "trees", "models",
    "copy", "water", "parts", "cloud", "over",
]

DEFAULT_OUT_JSON = pathlib.Path(r"F:\WinTemp\bench_v22.json")
DEFAULT_OUT_MD = pathlib.Path(r"F:\WinTemp\bench_v22.md")
DEFAULT_LOG_DIR = pathlib.Path(r"F:\WinTemp\v22e_bench")

NUM = r"(-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)"


def _num_pattern(key: str) -> re.Pattern[str]:
    return re.compile(r"\b" + re.escape(key) + r"\s*=\s*" + NUM)


def _extract_number(line: str, key: str) -> float | None:
    m = _num_pattern(key).search(line)
    if not m:
        return None
    try:
        return float(m.group(1))
    except ValueError:
        return None


# ---------------------------------------------------------------------------
# Math (mirror benchlib.h; tested against the C++ test in v22e_bench_tests.cpp)
# ---------------------------------------------------------------------------

def percentile(values: list[float], p: float) -> float:
    """Percentile with linear interpolation; p in [0,1]; empty -> 0.0."""
    if not values:
        return 0.0
    if p is None or (isinstance(p, float) and math.isnan(p)):
        return 0.0
    p = max(0.0, min(1.0, p))
    ordered = sorted(values)
    k = (len(ordered) - 1) * p
    lo = int(math.floor(k))
    hi = int(math.ceil(k))
    frac = k - lo
    return ordered[lo] + (ordered[hi] - ordered[lo]) * frac


def mean(values: list[float]) -> float:
    """Arithmetic mean; empty -> 0.0."""
    if not values:
        return 0.0
    return sum(values) / len(values)


def summarize(values: list[float]) -> dict:
    """Full summary; empty -> zeros."""
    if not values:
        return {"samples": 0, "mean": 0.0, "p95": 0.0, "p50": 0.0,
                "min": 0.0, "max": 0.0}
    return {
        "samples": len(values),
        "mean": mean(values),
        "p95": percentile(values, P95),
        "p50": percentile(values, 0.50),
        "min": min(values),
        "max": max(values),
    }


def over_budget(value_ms: float, budget_ms: float = DEFAULT_BUDGET_MS) -> bool:
    """Strictly greater than budget counts as over budget."""
    return value_ms > budget_ms


def fps_to_frame_ms(fps: float) -> float:
    """fps > 0 -> 1000/fps ms per frame, else 0."""
    return 1000.0 / fps if fps > 0.0 else 0.0


# ---------------------------------------------------------------------------
# Parsing (mirror benchlib.h)
# ---------------------------------------------------------------------------

def parse_render_line(line: str) -> dict | None:
    """Parse one RENDER stats line; None when not a match / fps missing."""
    if "RENDER" not in line:
        return None
    if "fps=" not in line:
        return None
    fps = _extract_number(line, "fps")
    if fps is None:
        return None
    sample: dict = {"fps": fps, "passes": {}}
    cpu = _extract_number(line, "cpu")
    if cpu is not None:
        sample["cpuMs"] = cpu
    gpu = _extract_number(line, "gpu")
    if gpu is not None:
        sample["gpuMs"] = gpu
    for name in RENDER_PASS_NAMES:
        v = _extract_number(line, name)
        if v is not None:
            sample["passes"][name] = v
    return sample


def parse_raytest_max_err(line: str) -> float | None:
    """Extract maxErr=...px from a RAYTEST line; None when absent."""
    if "RAYTEST" not in line:
        return None
    return _extract_number(line, "maxErr")


def parse_cputim(line: str) -> dict | None:
    """Parse CPUTIM ui/submit/frame (ms); None when incomplete."""
    if "CPUTIM" not in line:
        return None
    ui = _extract_number(line, "ui")
    submit = _extract_number(line, "submit")
    frame = _extract_number(line, "frame")
    if ui is None or submit is None or frame is None:
        return None
    return {"ui": ui, "submit": submit, "frame": frame}


def is_error_line(line: str) -> bool:
    """Any line containing 'ERROR' (case-sensitive)."""
    return "ERROR" in line


def parse_log(text: str) -> dict:
    """Parse a full editor_log.txt body into sample pools."""
    render: list[dict] = []
    render_frame_ms: list[float] = []
    cpu_frame_ms: list[float] = []
    cpu_tim: list[dict] = []
    raytest_max_err: list[float] = []
    error_lines: list[str] = []
    cpu_ms: list[float] = []
    gpu_ms: list[float] = []
    fps: list[float] = []
    passes: dict[str, list[float]] = {name: [] for name in RENDER_PASS_NAMES}
    extra_passes: dict[str, list[float]] = {}

    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        render_sample = parse_render_line(line)
        if render_sample is not None:
            render.append(render_sample)
            if render_sample["fps"] > 0.0:
                render_frame_ms.append(fps_to_frame_ms(render_sample["fps"]))
            fps.append(render_sample["fps"])
            if "cpuMs" in render_sample:
                cpu_ms.append(render_sample["cpuMs"])
            if "gpuMs" in render_sample:
                gpu_ms.append(render_sample["gpuMs"])
            for key, value in render_sample["passes"].items():
                if key in passes:
                    passes[key].append(value)
                else:
                    extra_passes.setdefault(key, []).append(value)
        tim = parse_cputim(line)
        if tim is not None:
            cpu_tim.append(tim)
            cpu_frame_ms.append(tim["frame"])
        err = parse_raytest_max_err(line)
        if err is not None:
            raytest_max_err.append(err)
        if is_error_line(line):
            error_lines.append(line)

    return {
        "render": render,
        "render_frame_ms": render_frame_ms,
        "cpu_frame_ms": cpu_frame_ms,
        "cpu_tim": cpu_tim,
        "raytest_max_err": raytest_max_err,
        "error_lines": error_lines,
        "cpu_ms": cpu_ms,
        "gpu_ms": gpu_ms,
        "fps": fps,
        "passes": passes,
        "extra_passes": extra_passes,
    }


# ---------------------------------------------------------------------------
# Log discovery
# ---------------------------------------------------------------------------

def find_log(exe_dir: pathlib.Path, run_marker_time: float | None = None) -> pathlib.Path | None:
    """Locate the editor log for a run.

    The shipped editor hard-codes F:\\AG3D\\Release\\editor_log.txt; some builds
    may write beside the executable.  ``exe_dir/editor_log.txt`` wins when it
    exists, otherwise F:\\AG3D\\Release\\editor_log.txt, otherwise
    ``exe_dir.parent/editor_log.txt``.
    """
    candidates = [
        exe_dir / LOG_NAME,
        RELEASE_LOG,
        exe_dir.parent / LOG_NAME,
    ]
    seen: set[pathlib.Path] = set()
    for candidate in candidates:
        key = candidate.resolve() if candidate.exists() else candidate.absolute()
        if key in seen:
            continue
        seen.add(key)
        if candidate.is_file():
            return candidate
    return None


def clear_logs(exe_dir: pathlib.Path) -> None:
    """Remove stale logs so a failed run cannot be read as fresh output."""
    for candidate in (exe_dir / LOG_NAME, RELEASE_LOG, exe_dir.parent / LOG_NAME):
        try:
            if candidate.is_file():
                candidate.unlink()
        except OSError:
            pass


# ---------------------------------------------------------------------------
# Runs
# ---------------------------------------------------------------------------

def run_once(
    exe: pathlib.Path,
    exe_dir: pathlib.Path,
    run_index: int,
    runs: int,
    quit_after: int,
    timeout: float,
    log_dir: pathlib.Path,
    extra_env: dict[str, str] | None = None,
) -> dict:
    """Run the editor once; return a per-run record.  Never raises."""
    run_log = log_dir / f"run_{run_index + 1:02d}_editor_log.txt"
    run: dict = {
        "run": run_index + 1,
        "runs": runs,
        "ok": False,
        "returncode": None,
        "timed_out": False,
        "duration_seconds": 0.0,
        "error": None,
        "log_source": None,
        "log_saved": None,
        "render_samples": 0,
        "frame_ms_mean": 0.0,
        "frame_ms_p95": 0.0,
        "frame_ms_source": "none",
        "fps_mean": 0.0,
        "fps_min": 0.0,
        "gpu_ms_mean": 0.0,
        "cpu_ms_mean": 0.0,
        "per_pass_gpu_ms_mean": {},
        "raytest_max_err": None,
        "raytest_max_err_values": [],
        "error_count": 0,
        "error_lines": [],
        "cpu_tim_mean": {},
    }

    env = os.environ.copy()
    env["AG3D_DEMO_CITY"] = "1"
    env["AG3D_QUIT_AFTER"] = str(quit_after)
    env["AG3D_RAYTEST"] = "1"
    if extra_env:
        env.update(extra_env)

    clear_logs(exe_dir)

    started = time.perf_counter()
    try:
        result = subprocess.run(
            [str(exe)],
            cwd=str(exe_dir),
            env=env,
            timeout=timeout,
            check=False,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        run["returncode"] = result.returncode
    except subprocess.TimeoutExpired:
        run["timed_out"] = True
        run["error"] = f"timed out after {timeout}s"
    except OSError as exc:
        run["error"] = f"failed to launch: {exc}"
    except Exception as exc:  # noqa: BLE001 - a bench run must never abort the report
        run["error"] = f"unexpected: {exc}"
    run["duration_seconds"] = round(time.perf_counter() - started, 3)

    log_path = find_log(exe_dir)
    run["log_source"] = str(log_path) if log_path else None
    text = ""
    if log_path is not None:
        try:
            text = log_path.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            run["error"] = (run["error"] or "") + f"; log read failed: {exc}"
        try:
            shutil.copyfile(log_path, run_log)
            run["log_saved"] = str(run_log)
        except OSError:
            pass
    else:
        run["error"] = (run["error"] + "; " if run["error"] else "") + "no editor_log.txt found"

    parsed = parse_log(text)

    if parsed["cpu_frame_ms"]:
        frame_ms = parsed["cpu_frame_ms"]
        run["frame_ms_source"] = "CPUTIM.frame"
    elif parsed["render_frame_ms"]:
        frame_ms = parsed["render_frame_ms"]
        run["frame_ms_source"] = "RENDER.fps(1000/fps)"
    else:
        frame_ms = []

    run["render_samples"] = len(parsed["render"])
    run["frame_ms_mean"] = round(mean(frame_ms), 4)
    run["frame_ms_p95"] = round(percentile(frame_ms, P95), 4)
    run["fps_mean"] = round(mean(parsed["fps"]), 3)
    run["fps_min"] = round(min(parsed["fps"]), 3) if parsed["fps"] else 0.0
    run["gpu_ms_mean"] = round(mean(parsed["gpu_ms"]), 4)
    run["cpu_ms_mean"] = round(mean(parsed["cpu_ms"]), 4)
    run["per_pass_gpu_ms_mean"] = {
        name: round(mean(values), 4) for name, values in parsed["passes"].items() if values
    }
    run["raytest_max_err_values"] = [round(v, 6) for v in parsed["raytest_max_err"]]
    run["raytest_max_err"] = (
        round(max(parsed["raytest_max_err"]), 6) if parsed["raytest_max_err"] else None
    )
    run["error_count"] = len(parsed["error_lines"])
    run["error_lines"] = parsed["error_lines"][:50]
    if parsed["cpu_tim"]:
        n = len(parsed["cpu_tim"])
        run["cpu_tim_mean"] = {
            key: round(sum(t[key] for t in parsed["cpu_tim"]) / n, 4)
            for key in ("ui", "submit", "frame")
        }

    run["_parsed"] = parsed   # internal; stripped before JSON output
    run["ok"] = (
        run["error"] is None
        and run["returncode"] == 0
        and run["render_samples"] > 0
    )
    return run


# ---------------------------------------------------------------------------
# Aggregation + reports
# ---------------------------------------------------------------------------

def aggregate(runs: list[dict], exe_dir: pathlib.Path, exe: pathlib.Path,
              runs_requested: int, quit_after: int, budget_ms: float,
              duration_seconds: float) -> dict:
    render_total = sum(len(r["_parsed"]["render"]) for r in runs)
    pools = parse_merged(runs)

    frame_ms = pools["frame_ms"]
    frame_ms_source = pools["frame_ms_source"]

    per_pass = pools["passes"]
    per_pass_stats = {
        name: summarize(values) for name, values in sorted(per_pass.items()) if values
    }

    frame_stats = summarize(frame_ms)
    render_frame_stats = summarize(pools["render_frame_ms"])

    warnings: list[str] = []
    if frame_stats["samples"] == 0:
        warnings.append("no frame-time samples found in editor_log.txt "
                        "(no CPUTIM frame= / RENDER fps= lines)")
    else:
        if over_budget(frame_stats["mean"], budget_ms):
            warnings.append(
                f"mean frame ms {frame_stats['mean']:.3f} > budget {budget_ms:.3f} ms")
        if over_budget(frame_stats["p95"], budget_ms):
            warnings.append(
                f"p95 frame ms {frame_stats['p95']:.3f} > budget {budget_ms:.3f} ms")

    error_lines_all = [line for r in runs for line in r["_parsed"]["error_lines"]]
    error_count = sum(len(r["_parsed"]["error_lines"]) for r in runs)
    if error_count:
        warnings.append(f"{error_count} ERROR line(s) in editor_log.txt")

    raytest_all = [v for r in runs for v in r["_parsed"]["raytest_max_err"]]
    runs_failed = sum(1 for r in runs if not r["ok"])
    runs_with_returncode_fail = sum(
        1 for r in runs if r.get("returncode") not in (0, None) or r.get("timed_out"))

    # Clean public per-run records (drop internals).
    public_runs = []
    for r in runs:
        cleaned = {k: v for k, v in r.items() if not k.startswith("_")}
        public_runs.append(cleaned)

    report = {
        "tool": "tools/v22e/bench.py",
        "generated": time.strftime("%Y-%m-%d %H:%M:%S"),
        "exe_dir": str(exe_dir),
        "exe": str(exe),
        "runs_requested": runs_requested,
        "runs_completed": len(runs),
        "runs_ok": len(runs) - runs_failed,
        "runs_failed": runs_failed,
        "runs_nonzero_exit_or_timeout": runs_with_returncode_fail,
        "quit_after_frames": quit_after,
        "env": {"AG3D_DEMO_CITY": "1", "AG3D_QUIT_AFTER": str(quit_after),
                "AG3D_RAYTEST": "1"},
        "duration_seconds": round(duration_seconds, 3),
        "budget_ms": budget_ms,
        "budget_rule": "warn when mean frame ms > budget or p95 frame ms > budget",
        "over_budget": over_budget(frame_stats["mean"], budget_ms)
        or over_budget(frame_stats["p95"], budget_ms),
        "frame_ms": frame_stats,
        "mean_frame_ms": frame_stats["mean"],
        "p95_frame_ms": frame_stats["p95"],
        "frame_ms_source": frame_ms_source or "none",
        "render_fps_inverted_frame_ms": render_frame_stats,
        "cpu_tim_frame_ms": summarize(pools["cpu_frame_ms"]),
        "render_fps": summarize(pools["fps"]),
        "render_cpu_ms": summarize(pools["cpu_ms"]),
        "render_gpu_ms": summarize(pools["gpu_ms"]),
        "render_samples": render_total,
        "per_pass_gpu_ms": per_pass_stats,
        "percentile_method": K_PERCENTILE_METHOD,
        "raytest": {
            "samples": len(raytest_all),
            "maxErr_max": round(max(raytest_all), 6) if raytest_all else None,
            "maxErr_mean": round(mean(raytest_all), 6) if raytest_all else None,
            "maxErr_p95": round(percentile(raytest_all, P95), 6) if raytest_all else None,
            "maxErr_min": round(min(raytest_all), 6) if raytest_all else None,
            "maxErr_values": [round(v, 6) for v in raytest_all],
            "key": "RAYTEST ... maxErr=<n>px",
        },
        "errors": {
            "count": error_count,
            "lines": error_lines_all[:200],
            "key": "any line containing 'ERROR'",
        },
        "warnings": warnings,
        "runs_detail": public_runs,
    }
    return report


def parse_merged(runs: list[dict]) -> dict:
    """Merge per-run pools across runs, choosing frame source across the pool.

    Frame source choice mirrors run_once but is made once for the whole report:
    CPUTIM frame= samples (all runs) if any run has them, else RENDER fps
    inversion, else empty.  Prefer per-run mixed pools only when a run has no
    CPUTIM but others do - keep it simple and merge per source.
    """
    cpu_frame_ms: list[float] = []
    render_frame_ms: list[float] = []
    render_fps_frame_ms_runs: list[float] = []   # legacy name
    fps_all: list[float] = []
    cpu_ms: list[float] = []
    gpu_ms: list[float] = []
    passes: dict[str, list[float]] = {name: [] for name in RENDER_PASS_NAMES}
    extra_passes: dict[str, list[float]] = {}

    for r in runs:
        parsed = r["_parsed"]
        cpu_frame_ms.extend(parsed["cpu_frame_ms"])
        render_frame_ms.extend(parsed["render_frame_ms"])
        fps_all.extend(parsed["fps"])
        cpu_ms.extend(parsed["cpu_ms"])
        gpu_ms.extend(parsed["gpu_ms"])
        for key, value in parsed["passes"].items():
            passes.setdefault(key, []).extend(value)
        for key, value in parsed["extra_passes"].items():
            extra_passes.setdefault(key, []).extend(value)

    merged_passes = passes
    merged_passes.update(extra_passes)

    if cpu_frame_ms:
        frame_ms = cpu_frame_ms
        source = "CPUTIM.frame"
    elif render_frame_ms:
        frame_ms = render_frame_ms
        source = "RENDER.fps(1000/fps)"
    else:
        frame_ms = []
        source = ""

    return {
        "frame_ms": frame_ms,
        "frame_ms_source": source,
        "render_frame_ms": render_frame_ms,
        "cpu_frame_ms": cpu_frame_ms,
        "fps": fps_all,
        "cpu_ms": cpu_ms,
        "gpu_ms": gpu_ms,
        "passes": merged_passes,
    }


def fmt(value: float, digits: int = 3) -> str:
    return f"{value:.{digits}f}"


def render_markdown(report: dict) -> str:
    budget = report["budget_ms"]
    frame = report["frame_ms"]
    lines: list[str] = []
    lines.append("# AG3D v22 benchmark report")
    lines.append("")
    lines.append(f"- generated      : {report['generated']}")
    lines.append(f"- exe_dir        : `{report['exe_dir']}`")
    lines.append(f"- exe            : `{report['exe']}`")
    lines.append(f"- runs           : {report['runs_completed']} / {report['runs_requested']} "
                 f"(ok={report['runs_ok']}, failed={report['runs_failed']})")
    lines.append(f"- env            : AG3D_DEMO_CITY=1 AG3D_QUIT_AFTER={report['quit_after_frames']} AG3D_RAYTEST=1")
    lines.append(f"- frame source   : {report['frame_ms_source']}")
    lines.append(f"- budget         : {fmt(budget)} ms/frame; "
                 + ("**OVER BUDGET**" if report["over_budget"] else "within budget"))
    lines.append(f"- duration       : {report['duration_seconds']} s total")
    lines.append("")
    lines.append("## Frame time (ms)")
    lines.append("")
    lines.append("| metric | value |")
    lines.append("|---|---:|")
    lines.append(f"| mean frame ms | {fmt(frame['mean'])} |")
    lines.append(f"| p95 frame ms  | {fmt(frame['p95'])} |")
    lines.append(f"| p50 frame ms  | {fmt(frame['p50'])} |")
    lines.append(f"| min frame ms  | {fmt(frame['min'])} |")
    lines.append(f"| max frame ms  | {fmt(frame['max'])} |")
    lines.append(f"| samples       | {frame['samples']} |")
    lines.append("")
    lines.append(f"Budget check: warn when mean > {fmt(budget)} ms or p95 > {fmt(budget)} ms.")
    lines.append("")
    fps = report["render_fps"]
    if fps["samples"]:
        lines.append(f"RENDER fps: mean={fmt(fps['mean'],1)} min={fmt(fps['min'],1)} "
                     f"max={fmt(fps['max'],1)} p95={fmt(fps['p95'],1)} (samples={fps['samples']})")
        lines.append("")
    if report["render_gpu_ms"]["samples"]:
        lines.append(f"RENDER gpu total: mean={fmt(report['render_gpu_ms']['mean'])} ms "
                     f"p95={fmt(report['render_gpu_ms']['p95'])} ms; "
                     f"cpu total mean={fmt(report['render_cpu_ms']['mean'])} ms")
        lines.append("")

    lines.append("## Per-pass GPU time (ms)")
    lines.append("")
    if report["per_pass_gpu_ms"]:
        lines.append("| pass | mean | p95 | max | samples |")
        lines.append("|---|---:|---:|---:|---:|")
        for name, stats in report["per_pass_gpu_ms"].items():
            lines.append(f"| {name} | {fmt(stats['mean'])} | {fmt(stats['p95'])} | "
                         f"{fmt(stats['max'])} | {stats['samples']} |")
    else:
        lines.append("(no per-pass GPU timings found)")
    lines.append("")

    ray = report["raytest"]
    lines.append("## RAYTEST (picking ray round-trip)")
    lines.append("")
    if ray["samples"]:
        lines.append(f"- samples : {ray['samples']}")
        lines.append(f"- maxErr  : max={fmt(ray['maxErr_max'])}px mean={fmt(ray['maxErr_mean'])}px "
                     f"p95={fmt(ray['maxErr_p95'])}px min={fmt(ray['maxErr_min'])}px")
    else:
        lines.append("(no RAYTEST maxErr= lines found)")
    lines.append("")

    lines.append("## ERROR scan")
    lines.append("")
    lines.append(f"- lines containing 'ERROR': {report['errors']['count']}")
    if report["errors"]["lines"]:
        lines.append("")
        lines.append("```")
        for line in report["errors"]["lines"][:50]:
            lines.append(line)
        lines.append("```")
    lines.append("")

    lines.append("## Warnings")
    lines.append("")
    if report["warnings"]:
        for w in report["warnings"]:
            lines.append(f"- **WARN** {w}")
    else:
        lines.append("- none")
    lines.append("")

    lines.append("## Per-run")
    lines.append("")
    lines.append("| run | ok | rc | frames logged | frame mean ms | frame p95 ms | "
                 "fps mean | maxErr px | ERRORs | duration s | notes |")
    lines.append("|---:|:---|---:|---:|---:|---:|---:|---:|---:|---:|---|")
    for r in report["runs_detail"]:
        note = (r.get("error") or "").replace("|", "\\|")
        maxerr = "" if r.get("raytest_max_err") is None else fmt(r["raytest_max_err"])
        lines.append(
            f"| {r.get('run', '')} | {'PASS' if r.get('ok') else 'FAIL'} "
            f"| {'' if r.get('returncode') is None else r.get('returncode')} "
            f"| {r.get('render_samples', 0)} | {fmt(r.get('frame_ms_mean', 0.0))} "
            f"| {fmt(r.get('frame_ms_p95', 0.0))} "
            f"| {fmt(r.get('fps_mean', 0.0),1)} | {maxerr} | {r.get('error_count', 0)} "
            f"| {r.get('duration_seconds', 0.0)} | {note} |")
    lines.append("")
    if report["runs_detail"]:
        saved = [r["log_saved"] for r in report["runs_detail"] if r.get("log_saved")]
        if saved:
            lines.append("Raw per-run logs:")
            for path in saved:
                lines.append(f"- `{path}`")
            lines.append("")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def build_report(exe_dir: pathlib.Path, runs: int, quit_after: int,
                 budget_ms: float, timeout: float, log_dir: pathlib.Path,
                 extra_env: dict[str, str] | None = None) -> dict:
    exe = exe_dir / EXE_NAME
    started = time.perf_counter()
    run_records: list[dict] = []

    if not exe.is_file():
        run_records = []
    else:
        log_dir.mkdir(parents=True, exist_ok=True)
        for i in range(runs):
            print(f"[bench] run {i + 1}/{runs}: {exe}", flush=True)
            record = run_once(exe, exe_dir, i, runs, quit_after, timeout, log_dir, extra_env)
            run_records.append(record)
            status = "ok" if record["ok"] else "FAILED"
            print(f"[bench] run {i + 1}/{runs} {status}: "
                  f"frame mean={record['frame_ms_mean']} p95={record['frame_ms_p95']} "
                  f"render_samples={record['render_samples']} errors={record['error_count']} "
                  f"rc={record['returncode']}"
                  + (f" error={record['error']}" if record["error"] else ""),
                  flush=True)

    report = aggregate(run_records, exe_dir, exe, runs, quit_after, budget_ms,
                       time.perf_counter() - started)

    if not exe.is_file():
        report["warnings"].insert(0, f"executable not found: {exe}")
        report["error"] = f"executable not found: {exe}"
        report["runs_failed"] = runs
        report["runs_ok"] = 0

    if report["warnings"]:
        for warning in report["warnings"]:
            print(f"[bench] WARNING: {warning}", flush=True)
    if report["over_budget"]:
        print(f"[bench] WARNING: frame time over budget {budget_ms} ms "
              f"(mean={report['mean_frame_ms']} p95={report['p95_frame_ms']})", flush=True)
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe-dir", required=True, type=pathlib.Path,
                        help=r"Release\vXX directory containing ag3d_editor.exe, e.g. F:\AG3D\Release\v21")
    parser.add_argument("--runs", type=int, default=3,
                        help="number of headless runs (default 3)")
    parser.add_argument("--quit-after", type=int, default=600,
                        help="AG3D_QUIT_AFTER frames per run (default 600)")
    parser.add_argument("--budget-ms", type=float, default=DEFAULT_BUDGET_MS,
                        help="frame-time budget in ms (default 33.3)")
    parser.add_argument("--timeout", type=float, default=300.0,
                        help="per-run timeout in seconds (default 300)")
    parser.add_argument("--out-json", type=pathlib.Path, default=DEFAULT_OUT_JSON,
                        help=r"JSON report path (default F:\WinTemp\bench_v22.json)")
    parser.add_argument("--out-md", type=pathlib.Path, default=DEFAULT_OUT_MD,
                        help=r"Markdown report path (default F:\WinTemp\bench_v22.md)")
    parser.add_argument("--log-dir", type=pathlib.Path, default=DEFAULT_LOG_DIR,
                        help=r"scratch folder for per-run logs (default F:\WinTemp\v22e_bench)")
    args = parser.parse_args(argv)

    exe_dir = args.exe_dir.resolve()
    runs = max(1, args.runs)

    report = build_report(
        exe_dir=exe_dir,
        runs=runs,
        quit_after=max(1, args.quit_after),
        budget_ms=args.budget_ms,
        timeout=max(1.0, args.timeout),
        log_dir=args.log_dir,
    )

    out_json: pathlib.Path = args.out_json
    out_md: pathlib.Path = args.out_md
    try:
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_md.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(report, indent=2), encoding="utf-8")
        out_md.write_text(render_markdown(report), encoding="utf-8")
    except OSError as exc:
        print(f"[bench] ERROR: could not write report: {exc}", file=sys.stderr)
        return 1

    print(f"[bench] json report : {out_json}")
    print(f"[bench] md   report : {out_md}")
    print(f"[bench] frame ms    : mean={report['mean_frame_ms']} p95={report['p95_frame_ms']} "
          f"budget={report['budget_ms']} over_budget={report['over_budget']} "
          f"source={report['frame_ms_source']}")
    print(f"[bench] raytest maxErr max={report['raytest']['maxErr_max']} "
          f"samples={report['raytest']['samples']}; ERROR lines={report['errors']['count']}; "
          f"runs_failed={report['runs_failed']}")

    if report.get("error"):
        print(f"[bench] WARNING: {report['error']}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
