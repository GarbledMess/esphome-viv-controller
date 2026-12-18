"""The builds are checked on the oldest ESPHome the packages accept and on the newest: CI's
matrix must start at the packages' min_version, so the two can't drift apart."""

from __future__ import annotations

from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
MATRIX = re.compile(r'^\s*esphome: \["([^"]+)", latest\]', re.MULTILINE)
MIN_VERSION = re.compile(r"^\s*min_version: (\S+)", re.MULTILINE)


def test_ci_builds_on_the_oldest_esphome_the_packages_accept() -> None:
    mins = {
        p.name: m.group(1)
        for p in (ROOT / "packages").glob("*.yaml")
        if (m := MIN_VERSION.search(p.read_text()))
    }
    assert mins, "no package sets min_version"
    oldest = set(mins.values())
    assert len(oldest) == 1, f"the packages disagree on their oldest ESPHome: {mins}"
    matrices = MATRIX.findall((ROOT / ".github/workflows/ci.yml").read_text())
    assert len(matrices) == 2, "the firmware and end-to-end jobs each build on [oldest, latest]"
    assert set(matrices) == oldest
