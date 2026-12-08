#!/usr/bin/env python3
"""Compile every editor shader with fxc to catch HLSL errors at build time.

The editor compiles its shaders at runtime, so a typo in an .hlsl file only
surfaces when the editor is launched - and the failure is a modal error box
behind a running window. This script runs the same compiler (fxc) over the
same entry points the editor uses and reports the failures immediately.

    python tools/validate_shaders.py

Add --fxc <path> to point at a specific fxc.exe. The script also verifies
that the embedded sky shader (SkyShaderSource.h) matches the file on disk.
"""

from __future__ import annotations

import argparse
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SHADER_DIR = ROOT / "src" / "Shaders"

# (file, entry point, target) - must match CreatePipelines() in EditorApp.cpp.
SHADERS: list[tuple[str, str, str]] = [
    ("Terrain.hlsl", "VSMain", "vs_5_0"),
    ("Terrain.hlsl", "PSMain", "ps_5_0"),
    ("Terrain.hlsl", "VSShadow", "vs_5_0"),
    ("TreeFoliage.hlsl", "VSMain", "vs_5_0"),
    ("TreeFoliage.hlsl", "PSMain", "ps_5_0"),
    ("TreeFoliage.hlsl", "VSShadow", "vs_5_0"),
    ("TreeFoliage.hlsl", "PSShadow", "ps_5_0"),
    ("RoadPBR.hlsl", "VSMain", "vs_5_0"),
    ("RoadPBR.hlsl", "PSMain", "ps_5_0"),
    ("PropPBR.hlsl", "VSMain", "vs_5_0"),
    ("PropPBR.hlsl", "PSMain", "ps_5_0"),
    ("BuildingPBR.hlsl", "VSMain", "vs_5_0"),
    ("BuildingPBR.hlsl", "PSMain", "ps_5_0"),
    ("ProceduralWater.hlsl", "VSMain", "vs_5_0"),
    ("ProceduralWater.hlsl", "PSMain", "ps_5_0"),
    ("WaterSimulation.hlsl", "VSMain", "vs_5_0"),
    ("WaterSimulation.hlsl", "PSMain", "ps_5_0"),
    ("TerrainSandSimulation.hlsl", "VSMain", "vs_5_0"),
    ("TerrainSandSimulation.hlsl", "PSMain", "ps_5_0"),
    ("AtmosphereSky.hlsl", "VSMain", "vs_5_0"),
    ("AtmosphereSky.hlsl", "PSMain", "ps_5_0"),
    ("AtmosphereSky.hlsl", "PSCloud", "ps_5_0"),
    ("CloudComposite.hlsl", "VSMain", "vs_5_0"),
    ("CloudComposite.hlsl", "PSMain", "ps_5_0"),
    ("Overlay.hlsl", "VSMain", "vs_5_0"),
    ("Overlay.hlsl", "PSMain", "ps_5_0"),
    ("ReHumanSkin.hlsl", "VSMain", "vs_5_0"),
    ("ReHumanSkin.hlsl", "PSMain", "ps_5_0"),
    ("ReHumanEye.hlsl", "VSMain", "vs_5_0"),
    ("ReHumanEye.hlsl", "PSMain", "ps_5_0"),
    ("ReHumanHair.hlsl", "VSMain", "vs_5_0"),
    ("ReHumanHair.hlsl", "PSMain", "ps_5_0"),
    ("ReHumanCloth.hlsl", "VSMain", "vs_5_0"),
    ("ReHumanCloth.hlsl", "PSMain", "ps_5_0"),
    ("PostProcess.hlsl", "VSFullscreen", "vs_5_0"),
    ("PostProcess.hlsl", "PSBright", "ps_5_0"),
    ("PostProcess.hlsl", "PSDownsample", "ps_5_0"),
    ("PostProcess.hlsl", "PSUpsample", "ps_5_0"),
    ("PostProcess.hlsl", "PSComposite", "ps_5_0"),
    ("PostProcess.hlsl", "PSFxaa", "ps_5_0"),
]

# Shaders compiled with an extra define.
DEFINED_SHADERS: list[tuple[str, str, str, str, str]] = [
    ("ReHumanSkin.hlsl", "VSMain", "vs_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanSkin.hlsl", "PSMain", "ps_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanEye.hlsl", "VSMain", "vs_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanEye.hlsl", "PSMain", "ps_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanHair.hlsl", "VSMain", "vs_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanHair.hlsl", "PSMain", "ps_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanCloth.hlsl", "VSMain", "vs_5_0", "REHUMAN_SKINNED", "1"),
    ("ReHumanCloth.hlsl", "PSMain", "ps_5_0", "REHUMAN_SKINNED", "1"),
    ("Overlay.hlsl", "PSMain", "ps_5_0", "OVERLAY_DISPLAY_SPACE", "1"),
]


def find_fxc(explicit: str | None) -> pathlib.Path | None:
    if explicit:
        path = pathlib.Path(explicit)
        return path if path.is_file() else None
    roots = [
        pathlib.Path(r"C:\Program Files (x86)\Windows Kits\10\bin"),
        pathlib.Path(r"C:\Program Files\Windows Kits\10\bin"),
    ]
    candidates: list[pathlib.Path] = []
    for root in roots:
        if not root.is_dir():
            continue
        for version in sorted(root.iterdir(), reverse=True):
            fxc = version / "x64" / "fxc.exe"
            if fxc.is_file():
                candidates.append(fxc)
    return candidates[0] if candidates else None


def compile_shader(
    fxc: pathlib.Path,
    file: str,
    entry: str,
    target: str,
    define: tuple[str, str] | None = None,
) -> tuple[bool, str]:
    path = SHADER_DIR / file
    command = [
        str(fxc),
        "/nologo",
        "/T",
        target,
        "/E",
        entry,
        "/Ges",
        "/WX",
        "/I",
        str(SHADER_DIR),
    ]
    if define:
        command += [f"/D{define[0]}={define[1]}"]
    command += [str(path)]
    result = subprocess.run(
        command, capture_output=True, text=True, errors="replace", check=False
    )
    output = (result.stdout or "") + (result.stderr or "")
    return result.returncode == 0, output.strip()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fxc", help="path to fxc.exe")
    args = parser.parse_args()

    fxc = find_fxc(args.fxc)
    if fxc is None:
        print("error: fxc.exe not found (install the Windows SDK or pass --fxc)",
              file=sys.stderr)
        return 2

    failures = 0
    checked = 0
    for file, entry, target in SHADERS:
        checked += 1
        ok, output = compile_shader(fxc, file, entry, target)
        status = "ok  " if ok else "FAIL"
        print(f"[{status}] {file} [{entry}, {target}]")
        if not ok:
            failures += 1
            print(output, file=sys.stderr)

    for file, entry, target, name, value in DEFINED_SHADERS:
        checked += 1
        ok, output = compile_shader(fxc, file, entry, target, (name, value))
        status = "ok  " if ok else "FAIL"
        print(f"[{status}] {file} [{entry}, {target}] [{name}={value}]")
        if not ok:
            failures += 1
            print(output, file=sys.stderr)

    # The embedded sky shader must match the file on disk.
    sync = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "sync_sky_shader.py"), "--check"],
        capture_output=True,
        text=True,
        check=False,
    )
    if sync.returncode != 0:
        failures += 1
        print("[FAIL] SkyShaderSource.h is out of date", file=sys.stderr)
        print(sync.stderr.strip(), file=sys.stderr)
    else:
        print("[ok  ] SkyShaderSource.h matches AtmosphereSky.hlsl")

    print(f"\n{checked} shader entry points checked, {failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
