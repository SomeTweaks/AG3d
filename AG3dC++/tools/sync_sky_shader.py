#!/usr/bin/env python3
"""Regenerate src/Shaders/SkyShaderSource.h from src/Shaders/AtmosphereSky.hlsl.

The editor used to keep two copies of the sky shader: the file on disk and a
C string literal embedded in a header. The two copies silently diverged, which
made it possible to "optimise" the file that was never executed while the
shader that actually ran stayed unchanged.

This script makes the on-disk file the single source of truth and regenerates
the embedded copy from it. Run it after every edit to AtmosphereSky.hlsl:

    python tools/sync_sky_shader.py

Use --check to verify that the embedded copy is up to date (exit code 1 when
it is not), which is what CI should run.
"""

from __future__ import annotations

import argparse
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "src" / "Shaders" / "AtmosphereSky.hlsl"
HEADER = ROOT / "src" / "Shaders" / "SkyShaderSource.h"

MARKER_BEGIN = "inline constexpr char kSkyShaderSource[] ="
MARKER_END = "} // namespace ag3d::editor"


def escape(text: str) -> list[str]:
    """Turn shader text into a sequence of C string literals."""
    lines: list[str] = []
    for raw in text.splitlines(keepends=True):
        escaped = (
            raw.replace("\\", "\\\\")
            .replace('"', '\\"')
            .replace("\t", "\\t")
            .replace("\r", "\\r")
        )
        if escaped.endswith("\n"):
            escaped = escaped[:-1] + "\\n"
        lines.append(f'    "{escaped}"')
    return lines


def build_header(shader_text: str) -> str:
    body = "\n".join(escape(shader_text))
    return (
        "#pragma once\n"
        "\n"
        "// GENERATED FILE - do not edit by hand.\n"
        "// Source: src/Shaders/AtmosphereSky.hlsl\n"
        "// Regenerate with: python tools/sync_sky_shader.py\n"
        "\n"
        "namespace ag3d::editor {\n"
        "\n"
        f"{MARKER_BEGIN}\n"
        f"{body};\n"
        "\n"
        f"{MARKER_END}\n"
    )


def current_embedded_text(header_text: str) -> str | None:
    """Extract the shader text currently embedded in the header."""
    start = header_text.find(MARKER_BEGIN)
    if start < 0:
        return None
    body_start = header_text.find("\n", start) + 1
    end = header_text.find("\n} // namespace ag3d::editor", body_start)
    if end < 0:
        return None
    body = header_text[body_start:end]
    out: list[str] = []
    for line in body.splitlines():
        line = line.strip()
        if not line.startswith('"'):
            continue
        # Strip the surrounding quotes and the trailing semicolon.
        if line.endswith(";"):
            line = line[:-1]
        line = line[1:-1]
        out.append(
            line.replace("\\n", "\n")
            .replace("\\t", "\t")
            .replace("\\r", "\r")
            .replace('\\"', '"')
            .replace("\\\\", "\\")
        )
    return "".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify that the embedded copy matches the shader file",
    )
    args = parser.parse_args()

    if not SOURCE.is_file():
        print(f"error: {SOURCE} not found", file=sys.stderr)
        return 2

    shader_text = SOURCE.read_text(encoding="utf-8")
    header_text = build_header(shader_text)

    if args.check:
        if not HEADER.is_file():
            print(f"error: {HEADER} not found", file=sys.stderr)
            return 1
        existing = HEADER.read_text(encoding="utf-8")
        embedded = current_embedded_text(existing)
        if embedded is None:
            print("error: could not locate the embedded shader", file=sys.stderr)
            return 1
        if embedded != shader_text:
            print(
                "error: SkyShaderSource.h is out of date; run "
                "python tools/sync_sky_shader.py",
                file=sys.stderr,
            )
            return 1
        print("SkyShaderSource.h is up to date.")
        return 0

    HEADER.parent.mkdir(parents=True, exist_ok=True)
    HEADER.write_text(header_text, encoding="utf-8", newline="\n")
    print(f"wrote {HEADER} ({len(shader_text)} bytes of shader source)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
