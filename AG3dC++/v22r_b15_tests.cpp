#!/usr/bin/env python3
"""AG3D v22 - shader entry-point matrix.

Enumerates EVERY VS*/PS* entry point in ``src\\Shaders`` (recursively, so
``src\\Shaders\\v22\\`` and ``src\\Shaders\\v22fx\\`` are covered automatically)
and compiles each one with dxc into a scratch directory.  A log and a JSON
summary are written next to the compiled artifacts.

    python tools/v22/shader_matrix.py
    python tools/v22/shader_matrix.py --out-dir F:\\WinTemp\\dxc_matrix
    python tools/v22/shader_matrix.py --dxc "C:\\...\\dxc.exe"

The compile targets mirror what the editor and ``tools/v22_verify.cmd`` use:
``vs_5_0`` for VS* entry points, ``ps_5_0`` for PS* entry points and
``cs_5_0`` for CS* entry points (the optional compute shader in the v22FX
set).  dxc promotes the 5.0 profiles to 6.0 and says so in a warning; that
warning is informational, not a failure.

Exit code 0 = every discovered entry point compiled, 1 = at least one failed,
2 = dxc could not be located.
"""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
DEFAULT_SHADER_DIR = ROOT / "src" / "Shaders"
DEFAULT_OUT_DIR = pathlib.Path(r"F:\WinTemp\dxc_matrix")

# A function definition whose name starts with VS/PS/CS.  The type prefix is
# required so that calls such as "return VSMain(x);" are not mistaken for
# definitions, and the leading "return" is rejected explicitly.
ENTRY_RE = re.compile(
    r"^[ \t]*(?P<types>(?:[A-Za-z_][A-Za-z0-9_:<>,]*[ \t]+)+)"
    r"(?P<name>(?:VS|PS|CS)[A-Za-z0-9_]*)[ \t]*\("
)

STAGE_PROFILE = {"VS": "vs_5_0", "PS": "ps_5_0", "CS": "cs_5_0"}

# dxc locations, most preferred first.
DXC_CANDIDATES = [
    r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe",
    r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.22621.0\x64\dxc.exe",
    r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.22000.0\x64\dxc.exe",
    r"C:\VulkanSDK\1.4.363.0\Bin\dxc.exe",
]


def find_dxc(explicit: str | None) -> pathlib.Path | None:
    """Locate dxc.exe: explicit path first, then the known SDK installs."""
    if explicit:
        path = pathlib.Path(explicit)
        if path.is_file():
            return path
        return None

    for candidate in DXC_CANDIDATES:
        path = pathlib.Path(candidate)
        if path.is_file():
            return path

    # Fall back to any Windows Kits dxc, newest version first.
    kits = pathlib.Path(r"C:\Program Files (x86)\Windows Kits\10\bin")
    if kits.is_dir():
        found: list[pathlib.Path] = []
        for version in sorted(kits.iterdir(), reverse=True):
            candidate = version / "x64" / "dxc.exe"
            if candidate.is_file():
                found.append(candidate)
        if found:
            return found[0]

    on_path = shutil.which("dxc")
    if on_path:
        return pathlib.Path(on_path)
    return None


def stage_of(entry: str) -> str:
    return entry[:2]


def strip_comments(text: str) -> str:
    """Remove // and /* */ comments so commented-out code is not parsed."""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def discover_entry_points(path: pathlib.Path) -> list[str]:
    """Return the VS*/PS*/CS* entry points defined in one HLSL file."""
    source = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
    entries: list[str] = []
    for line in source.splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith(("return", "//", "/*", "*")):
            continue
        match = ENTRY_RE.match(line)
        if not match:
            continue
        name = match.group("name")
        if name in entries:
            continue
        # A definition must not be preceded by a member access or an arrow.
        prefix = line[: match.start("name")]
        if "->" in prefix or "." in prefix:
            continue
        entries.append(name)
    return entries


def compile_entry(
    dxc: pathlib.Path,
    shader: pathlib.Path,
    entry: str,
    out_file: pathlib.Path,
    include_dirs: list[pathlib.Path],
    defines: dict[str, str] | None = None,
) -> tuple[bool, str, float]:
    """Compile one entry point. Returns (ok, combined output, seconds)."""
    profile = STAGE_PROFILE.get(stage_of(entry))
    if profile is None:
        return False, f"unknown stage for entry point '{entry}'", 0.0

    command = [str(dxc), "-nologo", "-Ges", "-T", profile, "-E", entry]
    for include in include_dirs:
        command += ["-I", str(include)]
    for name, value in (defines or {}).items():
        command += [f"-D{name}={value}"]
    command += ["-Fo", str(out_file), str(shader)]

    started = time.perf_counter()
    result = subprocess.run(command, capture_output=True, text=True,
                            errors="replace", check=False)
    elapsed = time.perf_counter() - started
    output = ((result.stdout or "") + (result.stderr or "")).strip()
    return result.returncode == 0, output, elapsed


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--shader-dir", default=str(DEFAULT_SHADER_DIR),
                        help="root folder holding the HLSL sources")
    parser.add_argument("--out-dir", default=str(DEFAULT_OUT_DIR),
                        help="scratch folder for the compiled objects and logs")
    parser.add_argument("--dxc", help="explicit path to dxc.exe")
    parser.add_argument("--quiet", action="store_true",
                        help="only print the summary")
    args = parser.parse_args()

    shader_dir = pathlib.Path(args.shader_dir).resolve()
    out_dir = pathlib.Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    if not shader_dir.is_dir():
        print(f"error: shader directory not found: {shader_dir}", file=sys.stderr)
        return 2

    dxc = find_dxc(args.dxc)
    if dxc is None:
        print("error: dxc.exe not found (install the Windows SDK or pass --dxc)",
              file=sys.stderr)
        return 2

    shaders = sorted(shader_dir.rglob("*.hlsl"))
    include_dirs = [shader_dir] + sorted({p.parent for p in shaders})

    entries: list[dict] = []
    no_entry: list[str] = []
    for shader in shaders:
        found = discover_entry_points(shader)
        relative = shader.relative_to(shader_dir).as_posix()
        if not found:
            no_entry.append(relative)
        for entry in found:
            entries.append({
                "shader": relative,
                "path": str(shader),
                "entry": entry,
                "profile": STAGE_PROFILE[stage_of(entry)],
            })

    log_path = out_dir / "shader_matrix.log"
    summary_path = out_dir / "shader_matrix_summary.json"

    lines: list[str] = []
    lines.append("AG3D v22 shader matrix")
    lines.append(f"date        : {time.strftime('%Y-%m-%d %H:%M:%S')}")
    lines.append(f"shader dir  : {shader_dir}")
    lines.append(f"out dir     : {out_dir}")
    lines.append(f"dxc         : {dxc}")
    lines.append(f"shaders     : {len(shaders)}")
    lines.append(f"entry points: {len(entries)}")
    lines.append("")

    results: list[dict] = []
    failures = 0
    total_time = 0.0

    for item in entries:
        shader = pathlib.Path(item["path"])
        entry = item["entry"]
        stem = f"{item['shader'].replace('/', '_').replace('.hlsl', '')}_{entry}"
        out_file = out_dir / f"{stem}.cso"

        ok, output, elapsed = compile_entry(dxc, shader, entry, out_file, include_dirs)
        total_time += elapsed
        status = "ok  " if ok else "FAIL"
        if not ok:
            failures += 1

        record = {
            "shader": item["shader"],
            "entry": entry,
            "profile": item["profile"],
            "ok": ok,
            "seconds": round(elapsed, 3),
            "output": f"{stem}.cso" if ok else "",
            "diagnostics": "" if ok else output,
        }
        results.append(record)

        lines.append(f"[{status}] {item['shader']} [{entry}, {item['profile']}] "
                     f"{elapsed:.2f}s")
        if not ok and output:
            for diagnostic_line in output.splitlines():
                lines.append(f"       | {diagnostic_line}")

    lines.append("")
    lines.append(f"compiled {len(entries) - failures}/{len(entries)} entry points "
                 f"in {total_time:.1f}s, {failures} failure(s)")
    if no_entry:
        lines.append("")
        lines.append("files without a VS*/PS*/CS* entry point (helper libraries):")
        for relative in no_entry:
            lines.append(f"  - {relative}")

    log_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    summary = {
        "generated": time.strftime("%Y-%m-%d %H:%M:%S"),
        "dxc": str(dxc),
        "shader_dir": str(shader_dir),
        "out_dir": str(out_dir),
        "shader_count": len(shaders),
        "entry_point_count": len(entries),
        "failures": failures,
        "total_seconds": round(total_time, 2),
        "files_without_entry_point": no_entry,
        "results": results,
    }
    summary_path.write_text(json.dumps(summary, indent=2), encoding="utf-8")

    if not args.quiet:
        for line in lines:
            print(line)
    else:
        print(f"{len(entries) - failures}/{len(entries)} entry points compiled, "
              f"{failures} failure(s)")

    print(f"log    : {log_path}")
    print(f"summary: {summary_path}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
