#!/usr/bin/env python3
"""Fails if a C++ file tests an ESPHome define before it includes esphome/core/defines.h.

ESPHome sets defines such as USE_API and this repo's VIV_SD and VIV_ZERO_CROSS in
esphome/core/defines.h. When the precompiled header is on, that file is pulled into every
translation unit first, so a missing include goes unnoticed. With it off (every Windows build,
and CI, which sets ESPHOME_PCH_ENABLE=0), the #ifdef reads false: code silently drops out of
one file while another still uses it.

Each file that tests a VIV_* or USE_* define must include esphome/core/defines.h itself,
above the first such test.
Usage: check_defines_first.py [files...]  (default: every .h and .cpp under components/)
"""

from __future__ import annotations

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
GUARD = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif)\b.*\b(VIV|USE)_[A-Z0-9_]+")
DEFINES = re.compile(r'^\s*#\s*include\s+"esphome/core/defines\.h"')


def first_line(lines: list[str], pattern: re.Pattern[str]) -> int | None:
    """1-based number of the first line matching the pattern, or None."""
    return next((n for n, line in enumerate(lines, 1) if pattern.search(line)), None)


def problem(path: Path) -> str | None:
    lines = path.read_text(encoding="utf-8").splitlines()
    guard = first_line(lines, GUARD)
    if guard is None:
        return None
    include = first_line(lines, DEFINES)
    if include is not None and include < guard:
        return None
    return f'{path}:{guard}: tests a define before #include "esphome/core/defines.h"'


def files_to_check(args: list[str]) -> list[Path]:
    if args:
        return [Path(a) for a in args if a.endswith((".h", ".cpp"))]
    return sorted(p for p in (ROOT / "components").rglob("*") if p.suffix in (".h", ".cpp"))


def main(args: list[str]) -> int:
    problems = [msg for path in files_to_check(args) if (msg := problem(path))]
    for msg in problems:
        print(msg)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
