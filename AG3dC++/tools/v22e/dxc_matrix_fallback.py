#!/usr/bin/env python3
"""AG3D v22e - standalone dxc shader matrix (fallback).

Used by tools/v22e/run_all.cmd ONLY when tools/v22/shader_matrix.py is not
present.  Enumerates every VS*/PS*/CS* entry point in src\\Shaders (recursive,
comments stripped), compiles each one with dxc, writes a log + JSON summary,
and exits 1 on any failure, 2 when dxc cannot be located.

The regex / profile logic intentionally mirrors tools/v22/shader_matrix.py.
"""

from __future__ import annotations

import json
import pathlib
import re
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
SHADER_DIR = ROOT / "src" / "Shaders"
OUT_DIR = pathlib.Path(r"F:\WinTemp\v22e_dxc_matrix")

ENTRY_RE = re.compile(
    r"^[ \t]*(?P<types>(?:[A-Za-z_][A-Za-z0-9_:<>,]*[ \t]+)+)"
    r"(?P<name>(?:VS|PS|CS)[A-Za-z0-9_]*)[ \t]*\("
)
STAGE_PROFILE = {"VS": "vs_5_0", "PS": "ps_5_0", "CS": "cs_5_0"}

DXC_CANDIDATES = [
    r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe",
    r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.22621.0\x64\dxc.exe",
    r"C:\Program Files (x86)\Windows Kits\10\bin\10.0.22000.0\x64\dxc.exe",
    r"C:\VulkanSDK\1.4.363.0\Bin\dxc.exe",
]


def find_dxc() -> pathlib.Path | None:
    for candidate in DXC_CANDIDATES:
        path = pathlib.Path(candidate)
        if path.is_file():
            return path
    kits = pathlib.Path(r"C:\Program Files (x86)\Windows Kits\10\bin")
    if kits.is_dir():
        for version in sorted(kits.iterdir(), reverse=True):
            candidate = version / "x64" / "dxc.exe"
            if candidate.is_file():
                return candidate
    on_path = shutil.which("dxc")
    return pathlib.Path(on_path) if on_path else None


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def discover_entry_points(path: pathlib.Path) -> list[str]:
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
        prefix = line[: match.start("name")]
        if "->" in prefix or "." in prefix:
            continue
        entries.append(name)
    return entries


def main() -> int:
    shader_dir = SHADER_DIR.resolve()
    out_dir = OUT_DIR.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    if not shader_dir.is_dir():
        print(f"error: shader directory not found: {shader_dir}", file=sys.stderr)
        return 2
    dxc = find_dxc()
    if dxc is None:
        print("error: dxc.exe not found", file=sys.stderr)
        return 2

    shaders = sorted(shader_dir.rglob("*.hlsl"))
    include_dirs = [shader_dir] + sorted({p.parent for p in shaders})

    results: list[dict] = []
    failures = 0
    for shader in shaders:
        relative = shader.relative_to(shader_dir).as_posix()
        for entry in discover_entry_points(shader):
            profile = STAGE_PROFILE.get(entry[:2])
            if profile is None:
                continue
            stem = f"{relative.replace('/', '_').replace('.hlsl', '')}_{entry}"
            out_file = out_dir / f"{stem}.cso"
            command = [str(dxc), "-nologo", "-Ges", "-T", profile, "-E", entry]
            for include in include_dirs:
                command += ["-I", str(include)]
            command += ["-Fo", str(out_file), str(shader)]
            started = time.perf_counter()
            result = subprocess.run(command, capture_output=True, text=True,
                                    errors="replace", check=False)
            elapsed = time.perf_counter() - started
            ok = result.returncode == 0
            output = ""
            if not ok:
                failures += 1
                output = ((result.stdout or "") + (result.stderr or "")).strip()
                for diag in output.splitlines():
                    print(f"       | {diag}")
            print(f"[{'ok  ' if ok else 'FAIL'}] {relative} [{entry}, {profile}] {elapsed:.2f}s")
            results.append({"shader": relative, "entry": entry, "profile": profile,
                            "ok": ok, "diagnostics": "" if ok else output})

    summary = {"entry_point_count": len(results), "failures": failures,
               "results": results, "dxc": str(dxc)}
    (out_dir / "shader_matrix_summary.json").write_text(json.dumps(summary, indent=2),
                                                        encoding="utf-8")
    print(f"compiled {len(results) - failures}/{len(results)} entry points, {failures} failure(s)")
    print(f"summary: {out_dir / 'shader_matrix_summary.json'}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
