"""tools/rlog2csv.py against a day file written by the firmware's own rlog.cpp."""

from __future__ import annotations

import csv
import io
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "rlog2csv.py"
FIXTURE = Path(__file__).parent / "fixtures" / "20261123.rlg"  # 10 minutes from 10:00 UTC


def run(*args: str) -> str:
    result = subprocess.run(
        [sys.executable, str(TOOL), *args], capture_output=True, text=True, check=True, env={"TZ": "UTC"}
    )
    return result.stdout


def test_csv(tmp_path):
    out = tmp_path / "day.csv"
    run(str(FIXTURE), "-o", str(out))
    rows = list(csv.reader(io.StringIO(out.read_text())))
    assert rows[0] == ["unix_time", "local_time", "Hot end temperature", "Hot end target", "SCRAM", "Aux 1"]
    assert len(rows) == 11
    assert rows[1] == ["1795428000", "2026-11-23 10:00:00", "30.0", "32.0", "1", "0"]
    assert rows[6][3] == ""  # a missing reading stays empty
    assert rows[10][2] == "43.5"


def test_summary():
    text = run(str(FIXTURE), "--summary")
    assert "10 of 1440 minutes logged" in text
    assert "30.0 .. 43.5" in text
    assert "on 5 min" in text


def test_find():
    lines = run(str(FIXTURE), "--find", "Hot end temperature>40").splitlines()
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
    assert "not an RLOG v1 file" in result.stderr
