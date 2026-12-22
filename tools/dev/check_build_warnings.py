#!/usr/bin/env python3
"""Fail if a firmware build's log has a compiler warning in this repository's own components.

    esphome compile device.yaml 2>&1 | tee build.log
    python3 tools/dev/check_build_warnings.py build.log

Warnings from ESPHome, ESP-IDF and other libraries aren't ours to fix: they stay in the log, and
docs/development.md lists the ones every build prints.
"""

from pathlib import Path
import re
import sys

COLOURS = re.compile(r"\x1b\[[0-9;]*[mK]")
OURS = re.compile(r"components/viv_\w+/[^:\s]+:\d+(:\d+)?: (warning|error): ")


def our_warnings(text):
    """Each different warning in our components, in the order they came."""
    lines = (COLOURS.sub("", line).strip() for line in text.splitlines())
    return list(dict.fromkeys(line for line in lines if OURS.search(line)))


def main(paths):
    found = [w for p in paths for w in our_warnings(Path(p).read_text(encoding="utf-8", errors="replace"))]
    for warning in found:
        print(warning)
    print(f"{len(found)} compiler warnings in our components")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
