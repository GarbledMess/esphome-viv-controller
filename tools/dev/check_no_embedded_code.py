#!/usr/bin/env python3
"""Fails if one language is embedded in another: C++ lambdas in YAML, HTML/CSS/JS or JSON
written as strings in C++, HTML strings in JavaScript, or inline styles in HTML.

Each language lives in its own files; this keeps it that way.
Usage: check_no_embedded_code.py [files...]  (default: the whole repository)
"""

from __future__ import annotations

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
SKIP_DIRS = {".git", ".esphome", "node_modules", "build", "docs"}
SKIP_FILES = {"eslint.config.js"}  # names the patterns it forbids

RULES: dict[str, list[tuple[re.Pattern[str], str]]] = {
    ".yaml": [
        (re.compile(r"^\s*(-\s*)?lambda\s*:"), "C++ lambda in YAML: put the logic in a component"),
        (re.compile(r"!lambda"), "C++ lambda in YAML: put the logic in a component"),
    ],
    ".cpp": [
        (re.compile(r'R"[A-Za-z]*\('), "raw string literal: keep other languages in their own files"),
        (re.compile(r'"\s*<(!DOCTYPE|html|div|script|style|table)\b', re.I), "HTML in a C++ string"),
        (re.compile(r'"\{\\"'), "JSON written by hand: build it with ArduinoJson"),
    ],
    ".js": [
        (re.compile(r"\.(innerHTML|outerHTML)\b|insertAdjacentHTML"), "HTML strings in JavaScript: use dom.js h()"),
        (re.compile(r"[`'\"]\s*<[a-z]+[\s>]"), "HTML in a JavaScript string: use dom.js h()"),
    ],
    ".html": [
        (re.compile(r"\sstyle\s*="), "inline style: use a class in style.css"),
        (re.compile(r"<script>(?!</script>)"), "inline script: use a module file"),
        (re.compile(r"<style>"), "inline <style>: use style.css"),
        (re.compile(r"\son[a-z]+\s*="), "inline event handler: attach it in JavaScript"),
    ],
}
RULES[".h"] = RULES[".cpp"]


def files(args: list[str]) -> list[Path]:
    if args:
        return [Path(a) for a in args]
    return [p for p in ROOT.rglob("*") if p.is_file() and not (SKIP_DIRS & set(p.relative_to(ROOT).parts))]


def main(argv: list[str]) -> int:
    problems = 0
    for path in files(argv):
        rules = RULES.get(path.suffix)
        if not rules or path.name.startswith("sandbox-") or path.name in SKIP_FILES:
            continue
        for n, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            for pattern, why in rules:
                if pattern.search(line):
                    print(f"{path}:{n}: {why}")
                    problems += 1
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
