#!/usr/bin/env python3
"""Decode reptile thermostat RLOG v1 log files (.rlg) from the SD card.

  rlog2csv.py 20261118.rlg                  -> CSV on stdout
  rlog2csv.py logs/*.rlg -o all.csv         -> one CSV, files in date order
  rlog2csv.py logs/*.rlg --summary          -> per-day min/max table (header sectors only)
  rlog2csv.py logs/*.rlg --find "Hot end temperature>40"
                                            -> days whose max (>) or min (<) crosses the value,
                                               then the matching minutes in those days only

No dependencies beyond the Python 3 standard library.
"""

import argparse
import csv
import datetime as dt
import glob
import os
import re
import struct
import sys

HEADER = 1024
SECTOR = 512
NO_VALUE = -32768
UPTIME = 0x80000000


class Rlog:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            s0 = f.read(SECTOR)
            s1 = f.read(SECTOR)
        if len(s0) < SECTOR or s0[:4] != b"RLG1":
            raise ValueError(f"{path}: not an RLOG v1 file")
        (self.nv, self.nr, self.rs, self.interval, self.slots, self.hs, names_len, self.day) = struct.unpack_from(
            "<BBHHHHHI", s0, 4
        )
        p = 32
        (self.filled,) = struct.unpack_from("<H", s0, p)
        p += 2
        self.mn = list(struct.unpack_from(f"<{self.nv}h", s0, p))
        p += 2 * self.nv
        self.mx = list(struct.unpack_from(f"<{self.nv}h", s0, p))
        p += 2 * self.nv
        self.on_min = list(struct.unpack_from(f"<{self.nr}H", s0, p))
        names = s1[:names_len].split(b"\0")
        self.names = [n.decode("utf-8", "replace") for n in names[: self.nv + self.nr]]
        while len(self.names) < self.nv + self.nr:
            self.names.append(f"value {len(self.names) + 1}")
        self.fmt = f"<I{self.nv}hB"

    def value_names(self):
        return self.names[: self.nv]

    def relay_names(self):
        return self.names[self.nv :]

    def records(self, slots=None):
        """Yield (time, values, relay_bits). Empty slots are skipped.
        slots: optional iterable of slot numbers to read (direct seeks)."""
        with open(self.path, "rb") as f:
            if slots is not None and self.slots:
                for s in slots:
                    f.seek(self.hs + s * self.rs)
                    r = f.read(self.rs)
                    if len(r) == self.rs:
                        yield from self._decode(r)
                return
            f.seek(self.hs)
            while True:
                chunk = f.read(self.rs * 256)
                if not chunk:
                    break
                for i in range(0, len(chunk) - self.rs + 1, self.rs):
                    yield from self._decode(chunk[i : i + self.rs])

    def _decode(self, r):
        t, *rest = struct.unpack_from(self.fmt, r)
        if t == 0:
            return
        bits = rest[-1]
        vals = [None if v == NO_VALUE else v / 10 for v in rest[:-1]]
        yield t, vals, bits


def fmt_time(t):
    if t & UPTIME:
        return "", f"+{t & ~UPTIME}s since boot"
    return str(t), dt.datetime.fromtimestamp(t).strftime("%Y-%m-%d %H:%M:%S")


def expand(paths):
    out = []
    for p in paths:
        out.extend(sorted(glob.glob(p)) if any(c in p for c in "*?[") else [p])
    return sorted(set(out), key=os.path.basename)


def to_csv(files, dest):
    w = csv.writer(dest)
    header = None
    for path in files:
        lg = Rlog(path)
        h = ["unix_time", "local_time", *lg.names]
        if h != header:
            w.writerow(h)
            header = h
        for t, vals, bits in lg.records():
            w.writerow(
                list(fmt_time(t))
                + ["" if v is None else f"{v:.1f}" for v in vals]
                + [(bits >> i) & 1 for i in range(lg.nr)]
            )


def summary(files):
    for path in files:
        lg = Rlog(path)
        if not lg.slots:
            continue
        print(f"\n{os.path.basename(path)}  ({lg.filled} of {lg.slots} minutes logged)")
        for i, n in enumerate(lg.value_names()):
            a, b = lg.mn[i], lg.mx[i]
            rng = "no data" if a == NO_VALUE else f"{a / 10:.1f} .. {b / 10:.1f}"
            print(f"  {n:<34} {rng}")
        for i, n in enumerate(lg.relay_names()):
            print(f"  {n:<34} on {lg.on_min[i]} min")


def find(files, expr):
    m = re.fullmatch(r"\s*(.+?)\s*([<>])\s*(-?\d+(?:\.\d+)?)\s*", expr)
    if not m:
        sys.exit('--find needs "<name> > value" or "<name> < value"')
    name, op, val = m.group(1), m.group(2), float(m.group(3))
    hits = 0
    for path in files:
        lg = Rlog(path)
        if not lg.slots or name not in lg.value_names():
            continue
        i = lg.value_names().index(name)
        # Day summary first: skip the whole day without reading its records.
        edge = lg.mx[i] if op == ">" else lg.mn[i]
        if edge == NO_VALUE or not ((edge / 10 > val) if op == ">" else (edge / 10 < val)):
            continue
        for t, vals, _ in lg.records():
            v = vals[i]
            if v is not None and ((v > val) if op == ">" else (v < val)):
                print(f"{fmt_time(t)[1]}  {name} = {v:.1f}")
                hits += 1
    print(f"{hits} matching minutes", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+")
    ap.add_argument("-o", "--output", help="CSV file to write (default: stdout)")
    ap.add_argument("--summary", action="store_true", help="per-day min/max from the headers only")
    ap.add_argument("--find", metavar="EXPR", help='e.g. "Hot end temperature>40"')
    a = ap.parse_args()
    files = expand(a.files)
    if a.summary:
        summary(files)
    elif a.find:
        find(files, a.find)
    elif a.output:
        with open(a.output, "w", newline="") as f:
            to_csv(files, f)
    else:
        to_csv(files, sys.stdout)


if __name__ == "__main__":
    main()
