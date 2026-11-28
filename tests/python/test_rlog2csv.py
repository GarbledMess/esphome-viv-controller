"""tools/rlog2csv.py against day files written by the firmware's own rlog.cpp.

20261123.rlg is RLOG v1 (older firmware); 20261123-v2.rlg is the same day rewritten as v2 by
rlog.cpp. Both must decode the same.
"""

from __future__ import annotations

import csv
import io
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "rlog2csv.py"
FIXTURES = Path(__file__).parent / "fixtures"
DAYS = [FIXTURES / "20261123.rlg", FIXTURES / "20261123-v2.rlg"]  # 10 minutes from 10:00 UTC


def run(*args: str) -> str:
    result = subprocess.run(
        [sys.executable, str(TOOL), *args], capture_output=True, text=True, check=True, env={"TZ": "UTC"}
    )
    return result.stdout


@pytest.mark.parametrize("day", DAYS, ids=["v1", "v2"])
def test_csv(tmp_path, day):
    out = tmp_path / "day.csv"
    run(str(day), "-o", str(out))
    rows = list(csv.reader(io.StringIO(out.read_text())))
    assert rows[0] == ["unix_time", "local_time", "Hot end temperature", "Hot end target", "SCRAM", "Aux 1"]
    assert len(rows) == 11
    assert rows[1] == ["1795428000", "2026-11-23 10:00:00", "30.0", "32.0", "1", "0"]
    assert rows[6][3] == ""  # a missing reading stays empty
    assert rows[10][2] == "43.5"


@pytest.mark.parametrize("day", DAYS, ids=["v1", "v2"])
def test_summary(day):
    text = run(str(day), "--summary")
    assert "10 of 1440 minutes logged" in text
    assert "30.0 .. 43.5" in text
    assert "on 5 min" in text


@pytest.mark.parametrize("day", DAYS, ids=["v1", "v2"])
def test_find(day):
    lines = run(str(day), "--find", "Hot end temperature>40").splitlines()
    assert lines == [
        "2026-11-23 10:07:00  Hot end temperature = 40.5",
        "2026-11-23 10:08:00  Hot end temperature = 42.0",
        "2026-11-23 10:09:00  Hot end temperature = 43.5",
    ]


def test_not_an_rlog_file(tmp_path):
    bad = tmp_path / "bad.rlg"
    bad.write_bytes(b"hello")
    result = subprocess.run([sys.executable, str(TOOL), str(bad)], capture_output=True, text=True, check=False)
    assert result.returncode != 0
    assert "not an RLOG file" in result.stderr
