"""A stand-in for the controller's web API, serving the real page from components/.

Run it on its own to work on the page:  python tests/web/mock_device.py [port]
"""

from __future__ import annotations

import ast
import datetime
import gzip
import http.server
import json
import math
from pathlib import Path
import re
import sys
import threading
import time
import urllib.parse

COMPONENT = Path(__file__).resolve().parents[2] / "components" / "viv_schedule"
WEB = COMPONENT / "web"


def firmware_content_types() -> dict[str, str]:
    """CONTENT_TYPES from the component's __init__.py: the file types the firmware embeds."""
    tree = ast.parse((COMPONENT / "__init__.py").read_text(encoding="utf-8"))
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) and any(getattr(t, "id", None) == "CONTENT_TYPES" for t in node.targets):
            return ast.literal_eval(node.value)
    raise LookupError("CONTENT_TYPES not found in components/viv_schedule/__init__.py")


def embedded_assets() -> dict[str, tuple[str, bytes]]:
    """The page as the firmware serves it (_add_web_assets in __init__.py): only the files it
    embeds, at exact paths, gzip-compressed. URL path -> (content type, gzip bytes)."""
    types = firmware_content_types()
    assets = {}
    for f in sorted(p for p in WEB.iterdir() if p.suffix in types):
        path = "/" if f.name == "index.html" else f"/ui/{f.name}"
        assets[path] = (types[f.suffix], gzip.compress(f.read_bytes(), mtime=0))
    return assets


NOW = int(time.time())
TODAY = NOW // 86400
ZONES = ["Hot end", "Cool end", "Basking"]
NAMES = [f"{z} {what}" for z in ZONES for what in ("temperature", "humidity", "target")]
NAMES += [f"Lamp {i} output" for i in range(1, 5)]
PROBE_COLUMNS = len(NAMES)
LOGGED_PROBES = [2, 8]  # those of a zone with several
NAMES += [f"Probe {a} {what}" for a in LOGGED_PROBES for what in ("temperature", "humidity")]
NV = len(NAMES)
RELAYS = ["SCRAM", "Relay 1", "Relay 2", "Relay 3", "Relay 4"]


def value(t: int, i: int) -> float:
    """A believable logged value i at unix time t."""
    if i >= PROBE_COLUMNS:
        k = i - PROBE_COLUMNS
        return round(value(t, k % 2) - 2.5 * (k // 2), 1)
    m = (t % 86400) / 60
    day = t // 86400
    base = 24 + 9 * max(0.0, math.sin((m - 420) / 1440 * 2 * math.pi))
    if i % 3 == 0:
        spike = 3 if day % 17 == 0 and 700 < m < 760 else 0
        return round(base + (i // 3) * 2 + math.sin(t / 900) * 0.6 + spike, 1)
    if i % 3 == 1:
        return round(55 + 10 * math.sin(t / 7200), 1)
    if i < 9:
        return round(base + (i // 3) * 2, 1)
    return round(max(0.0, 60 * math.sin(t / 3000)), 1)


def summary(day: int) -> dict:
    rows = [[value(day * 86400 + s * 60, i) for i in range(NV)] for s in range(0, 1440, 10)]
    return {
        "min": [min(r[i] for r in rows) for i in range(NV)],
        "max": [max(r[i] for r in rows) for i in range(NV)],
    }


def ymd(day: int) -> str:
    return (datetime.date(1970, 1, 1) + datetime.timedelta(days=day)).strftime("%Y%m%d")


def day_number(text: str) -> int:
    d = datetime.date(int(text[:4]), int(text[4:6]), int(text[6:8]))
    return (d - datetime.date(1970, 1, 1)).days


MAX_ZONES = 16
MAX_JOBS = 32


def initial_jobs() -> list[dict]:
    """The jobs, by id: ids are stable, so they needn't be 1, 2, 3…"""
    return [
        {
            "id": 1,
            "name": "Lights",
            "def": "name=Lights;run=window;from=08:00;to=20:00;do=aux1",
            "en": True,
            "on": True,
            "status": "Running 412 min",
        },
        {
            "id": 2,
            "name": "Fogger",
            "def": (
                "name=Fogger;run=when;if=z1h<08:00=70,20:00=85;hys=5;for=45s;rest=20;do=ha;entity=switch.viv1_fogger"
            ),
            "en": True,
            "on": False,
            "status": "Resting, 12 min left",
        },
        {
            "id": 3,
            "name": "Alert",
            "def": (
                "name=Alert;run=when;if=alarm;do=ha;start=notify.mobile_app_jack;"
                "data=title=Reptiles&message=Alarm: {name}"
            ),
            "en": True,
            "on": False,
            "status": "Idle",
        },
        {
            "id": 5,
            "name": "Job 5",
            "def": "run=when;if=z9t>3;do=relay1",
            "en": False,
            "on": False,
            "status": "Error: if: e.g. z1h<60, z2t>32, alarm, !job2, ha:sensor.room_temperature<18",
        },
    ]


def job_name(text: str, job_id: int) -> str:
    found = re.search(r"(?:^|;)\s*name=([^;]*)", text)
    return found.group(1).strip() if found and found.group(1).strip() else f"Job {job_id}"


def zone_probe(address: int, temp: float | None = 30.1) -> dict:
    return {"address": address, "name": "", "temp": temp, "humidity": None if temp is None else 60.0}


def addresses(zone: dict) -> list[int]:
    return [p["address"] for p in zone["probes"]]


def initial_zones() -> list[dict]:
    return [
        {
            "id": n,
            "name": z,
            "probes": [zone_probe(n + 1)],  # 1 is where new probes arrive: never a zone's
            "heat_on": "hottest",
            "scram_on": "hottest",
            "lost": "stand_in",
            "gap": 5,
            "standing_in": False,
            "fresh": True,
            "temp": 30.1,
            "humidity": 60.0,
            "target": 31,
            "min": 20,
            "max": 42,
            "schedule": "07:30=34/ease-in/90;19:30=24/smooth/90",
            "points": [
                {"m": 450, "t": 34, "s": "ease-in", "r": 90},
                {"m": 1170, "t": 24, "s": "smooth", "r": 90},
            ],
        }
        for n, z in enumerate(ZONES, 1)
    ]


def num(value: float, lo: float, hi: float, step: float, uom: str) -> dict:
    """A number entity's JSON. ESPHome sends a number's value, min, max and step as strings."""
    return {"value": f"{value:g}", "min_value": f"{lo:g}", "max_value": f"{hi:g}", "step": f"{step:g}", "uom": uom}


def sel(value: str, *options: str) -> dict:
    return {"value": value, "option": list(options)}


def _dimmer_entities(n: int) -> dict[tuple[str, str], dict]:
    return {
        ("sensor", f"Dimmer {n} output"): {"value": 40.0, "uom": "%"},
        ("select", f"Dimmer {n} mode"): sel("Auto", "Auto", "Manual", "Off"),
        ("number", f"Dimmer {n} manual output"): num(0, 0, 100, 1, "%"),
        ("select", f"Dimmer {n} regulates on"): sel("Hottest linked zone", "Hottest linked zone", "Average"),
        ("sensor", f"Dimmer {n} regulated temperature"): {"value": 30.1, "uom": "°C"},
        ("number", f"Dimmer {n} PID Kp"): num(8, 0, 100, 0.1, ""),
        ("number", f"Dimmer {n} PID Ki"): num(0.02, 0, 1, 0.001, ""),
        ("binary_sensor", f"Dimmer {n} autotune running"): {"value": False},
        ("binary_sensor", f"Dimmer {n} lamp or channel fault"): {"value": False},
        ("binary_sensor", f"Dimmer {n} can't reach target"): {"value": False},
        ("binary_sensor", f"Dimmer {n} has no zone linked"): {"value": False},
        ("button", f"Dimmer {n} retune now"): {},
    }


def _relay_entities(n: int) -> dict[tuple[str, str], dict]:
    return {
        ("select", f"Relay {n} mode"): sel("Jobs", "Jobs", "On", "Off"),
        ("binary_sensor", f"Relay {n} state"): {"value": False},
    }


def relay_state(name: str) -> dict:
    """/api/state's relay: a relay's entities by name (the controller is told them at build)."""
    mine = [n for _, n in _relay_entities(int(name[6:]))] if name.startswith("Relay ") else []
    return {
        "name": name,
        "label": name,
        "entity": name,
        "entities": mine,
        "on": name == "SCRAM",
        "count": 3,
        "hours": 120.5,
    }


def grouped_entities() -> dict[tuple[str, str], dict]:
    """The device's entities in the sections of ESPHome's page (sorting groups), as the page gets
    them from /events. Includes the ones in initial_entities(), which carry their values."""
    groups: dict[str, dict[tuple[str, str], dict]] = {
        "Status": {
            ("binary_sensor", "SCRAM tripped"): {},
            ("text_sensor", "SCRAM reason"): {},
            ("text_sensor", "Alarms"): {},
            ("button", "SCRAM reset"): {},
            ("button", "Silence buzzer"): {},
            ("binary_sensor", "Any alarm"): {"value": False},
        },
        **{f"Dimmer {n}": _dimmer_entities(n) for n in range(1, 5)},
        "Relays": {k: v for n in range(1, 5) for k, v in _relay_entities(n).items()},
        "Settings": {
            ("number", "SCRAM margin above zone max"): num(3, 1, 10, 0.5, "°C"),
            ("switch", "Buzzer"): {"value": True},
            ("number", "Buzzer volume"): num(60, 0, 100, 5, "%"),
            ("switch", "Automatic PID tuning"): {"value": True},
            ("select", "Lost probe response"): {},
        },
        "Self-tests and logging": {
            ("text_sensor", "Self-test"): {},
            ("button", "Run self-test"): {},
            ("switch", "Independent watcher fitted"): {},
            ("number", "Watcher box cut-off"): {},
            ("binary_sensor", "Watcher allows heating"): {},
        },
        "": {
            ("sensor", "WiFi signal"): {"value": -61.0, "uom": "dBm"},
            ("text_sensor", "Firmware version"): {"value": "2026.12.17"},
            ("button", "Restart"): {},
        },
    }
    found = {}
    for g, (group, members) in enumerate(groups.items()):
        for w, (key, e) in enumerate(members.items(), 1):
            info = {"sorting_group": group, "sorting_weight": float(w)} if group else {}
            found[key] = {**e, **info, "group_weight": g}
    return found


def initial_entities() -> dict[tuple[str, str], dict]:
    """The device's own entities the page reads through ESPHome's web server (/<domain>/<name>)."""
    return {
        ("binary_sensor", "SCRAM tripped"): {"value": False},
        ("text_sensor", "SCRAM reason"): {"value": "Normal"},
        ("text_sensor", "Alarms"): {"value": "None"},  # as the controller says it
        ("text_sensor", "Self-test"): {"value": "All OK"},
        ("binary_sensor", "SCRAM relay fault"): {"value": False},
        ("binary_sensor", "Clock battery fault"): {"value": False},
        ("select", "Manual relay test"): {
            "value": "Automatic",
            "option": ["Automatic", "Hold SCRAM relay open", "Hold SCRAM relay closed (outputs at 0)"],
        },
        ("binary_sensor", "Output power (SCRAM closed)"): {"value": True},
        ("sensor", "Dimmer mains (zero-cross)"): {"value": 100},
        ("select", "Welded SCRAM relay"): {
            "value": "Keep heating, raise an alarm",
            "option": ["Keep heating, raise an alarm", "Stop dimmers and relays, raise an alarm"],
        },
        ("switch", "Lamp check"): {"value": True},
        ("number", "Lamp check: full power for"): num(20, 5, 120, 1, "min"),
        ("number", "Lamp check: under target by"): num(1, 0.5, 3, 0.5, "°C"),
        ("number", "Lamp check: off for"): num(5, 2, 15, 1, "min"),
        ("number", "Lamp check: at most every"): num(2, 1, 24, 1, "h"),
        ("number", "Stuck-on check: dimmers off for"): num(5, 2, 30, 1, "min"),
        ("number", "Stuck-on check: rise of"): num(2, 1, 5, 0.5, "°C"),
        ("number", "Stuck probe check: unchanged for"): num(60, 15, 240, 5, "min"),
        ("number", "Lost probe: respond after"): num(5, 1, 30, 1, "min"),
        ("select", "Lost probe response"): {
            "value": "SCRAM (everything off)",
            "option": [
                "SCRAM (everything off)",
                "Stepped (its dimmers off, SCRAM if unconfirmed)",
                "Only its own dimmers off",
            ],
        },
        ("switch", "Independent watcher fitted"): {"value": True},
        ("number", "Watcher box cut-off"): num(65, 40, 70, 0.5, "°C"),
        ("binary_sensor", "Watcher allows heating"): {"value": True},
        ("button", "Run self-test"): {},
        ("button", "SCRAM reset"): {},
    }


def entity_json(domain: str, name: str, e: dict, detail: bool) -> dict:
    """An entity as ESPHome's web server sends it; `detail` adds what detail=all adds."""
    found = {k: v for k, v in e.items() if k != "group_weight"}
    if not detail:
        found = {k: v for k, v in found.items() if k not in ("sorting_group", "sorting_weight")}
    found["id"] = f"{domain}/{name}"
    if detail:
        found |= {"domain": domain, "name": name}
    return found


def ungrouped(e: dict) -> dict:
    """An entity without ESPHome's section (as from ESPHome 2026.12)."""
    return {k: v for k, v in e.items() if k not in ("sorting_group", "sorting_weight")}


def sections_json(device: Device) -> list[dict]:
    """GET /api/sections: the page's sections and their entities' names, in page order (the
    firmware records them at build)."""
    order: dict[str, tuple[int, list]] = {}
    for (_, name), e in device.entities.items():
        group = e.get("sorting_group")
        if group:
            order.setdefault(group, (e["group_weight"], []))[1].append((e.get("sorting_weight", 0), name))
    return [
        {"name": g, "entities": [n for _, n in sorted(members)]}
        for g, (_, members) in sorted(order.items(), key=lambda kv: kv[1][0])
    ]


def event(kind: str, data) -> str:
    text = data if isinstance(data, str) else json.dumps(data)
    return f"event: {kind}\ndata: {text}\n\n"


ESC = "\x1b"
LOG_LINES = [
    f"{ESC}[0;32m[I][app:100]: ESPHome version 2026.11.0 compiled on Dec 17 2026{ESC}[0m",
    f"{ESC}[0;35m[C][viv_schedule:201]: Viv schedule:{ESC}[0m",
    f"{ESC}[0;33m[W][modbus:098]: Stop waiting for response from 1 208651us after last send{ESC}[0m",
    f"{ESC}[0;33m[W][modbus:1276]: Clearing buffer of 2 bytes - timeout after partial response{ESC}[0m",
    f"{ESC}[0;32m[I][viv_schedule:390]: Event: Relay check OK again{ESC}[0m",
    f"{ESC}[1;31m[20:33:15][E][viv_control:430]: SELF-TEST FAULT: SCRAM relay stuck closed{ESC}[0m",
    f"{ESC}[0;36m[D][sensor:131]: 'Dimmer 1 regulated temperature' >> 30.1 °C{ESC}[0m",
]


def merge(grouped: dict, plain: dict) -> dict:
    """Every entity, with the values from initial_entities() and the sections from grouped_entities()."""
    found = {key: dict(e) for key, e in grouped.items()}
    tests = next(e for e in grouped.values() if e.get("sorting_group") == "Self-tests and logging")
    for w, (key, e) in enumerate(plain.items(), 100):
        found.setdefault(
            key,
            {
                "sorting_group": tests["sorting_group"],
                "sorting_weight": float(w),
                "group_weight": tests["group_weight"],
            },
        ).update(e)
    return found


def set_entity(device: Device, domain: str, name: str, action: str, q: dict) -> int:
    """POST /<domain>/<name>/<action>, as ESPHome's web server takes them; returns the status."""
    e = device.entities.get((domain, name))
    if e is None:
        return 404
    if domain == "number" and action == "set":
        v = float(q.get("value", "nan"))
        if not float(e["min_value"]) <= v <= float(e["max_value"]):
            return 400
        e["value"] = f"{v:g}"
    elif domain == "select" and action == "set":
        if q.get("option") not in e["option"]:
            return 400
        e["value"] = q["option"]
    elif domain == "switch" and action in ("turn_on", "turn_off"):
        e["value"] = action == "turn_on"
    elif domain == "text" and action == "set":
        e["value"] = q.get("value", "")
    elif not (domain == "button" and action == "press"):
        return 404
    return 200


class Device:
    """What the mock device holds; tests read `posts` to see what the page sent."""

    def __init__(self) -> None:
        self.jobs = initial_jobs()
        self.entities = merge(grouped_entities(), initial_entities())
        self.posts: list[tuple[str, dict]] = []
        self.next_zone = len(ZONES) + 1
        self.next_job = 6
        self.state = {
            "valid": True,
            "now": (NOW % 86400) / 60,
            "styles": ["step", "linear", "smooth", "ease-in", "ease-out"],
            "zones": initial_zones(),
            "max_zones": MAX_ZONES,
            "warning_read": True,  # most tests aren't about it
            # Home Assistant's per-zone and per-job entities, made at build time: behind once the
            # lists change (the controller compares their fingerprint with the build's).
            "ha": {"items": True, "behind": False},
            "heaters": [
                {
                    "name": f"Dimmer {i}",
                    "label": f"Lamp {i}",
                    "entity": f"Dimmer {i}",
                    "entities": [name for _, name in _dimmer_entities(i)],
                    "output": 40.0,
                    "links": [i] if i <= len(ZONES) else [],
                }
                for i in range(1, 5)
            ],
            "relays": [relay_state(r) for r in RELAYS],
            "sd": {"present": True, "free_mb": 29800, "total_mb": 30436, "dropped": 0},
            "events": ["2026-11-18 08:00:00,Controller started"],
            "self_test": "0 12 * * *",
        }
        # The independent watcher: how it last said it was; its zones are worked out per request.
        self.watcher = {
            "fitted": True,
            "sync": "in_step",
            "wire": "ok",
            "wifi": False,
            "behind": False,
            "state": "Allowing heating",
            "tripped": False,
            "held": [],
            "box": None,
        }
        self.watch_cuts: dict[int, float] = {}  # zone id -> its own cut-off
        # The probe bus: what Find probes would find (address -> reading), and the last scan.
        self.bus = {2: (30.1, 60.0), 3: (30.1, 60.0), 4: (30.1, 60.0), 7: (24.5, 71.0)}
        self.probes = {"available": True, "scanning": False, "at": 0, "max": PROBE_ADDRESS_MAX, "found": []}
        self.probes["readdress"] = {"state": "idle", "from": 0, "to": 0}
        # Addresses kept for probes that aren't plugged in ("had": a probe has answered there).
        self.probes["kept"] = []
        self.offsets: dict[int, tuple[float, float]] = {}  # address -> what's added to its readings
        self.probe_names: dict[int, str] = {}  # names given to probes, by address


WATCH_CUT_MIN = 25.0
WATCH_CUT_MAX = 58.0
SCRAM_MARGIN = 10.0  # the controller's default


def default_cut_off(zone_max: float) -> float:
    """watch_config.cpp default_cut_off(): 2 °C above the zone's SCRAM point, 25 to 58 °C."""
    return max(WATCH_CUT_MIN, min(WATCH_CUT_MAX, min(zone_max + SCRAM_MARGIN, 58.0) + 2))


def watcher_zone(device: Device, z: dict) -> dict:
    own = device.watch_cuts.get(z["id"])
    cut = own if own is not None else default_cut_off(z["max"])
    probes = [
        {"address": p["address"], "temp": p["temp"], "applied": p["temp"] and cut, "age": p["temp"] and 3}
        for p in z["probes"]
    ]
    return {
        "id": z["id"],
        "name": z["name"],
        "probes": probes,
        "cut_off": cut,
        "default": default_cut_off(z["max"]),
        "own": own is not None,
        "max": z["max"],
    }


def watcher_state(device: Device) -> dict:
    """/api/state "watcher": the probes of zones a dimmer heats (watcher_glue.cpp)."""
    heated = {i for h in device.state["heaters"] for i in h["links"]}
    zones = [watcher_zone(device, z) for z in device.state["zones"] if z["id"] in heated]
    return {**device.watcher, "zones": zones, "cut_off_min": WATCH_CUT_MIN, "cut_off_max": WATCH_CUT_MAX}


def watch_cut_problem(zone: dict, cut: float) -> str:
    """zone_list.cpp check_watch_cut(), roughly."""
    if not WATCH_CUT_MIN <= cut <= WATCH_CUT_MAX:
        return "the watcher cut-off must be 25–58 °C"
    if cut <= zone["max"]:
        return f"the watcher cut-off must be above the zone's max ({zone['max']:.1f} °C)"
    return ""


PROBE_ADDRESS_MAX = 247


def corrected(device: Device, p: dict) -> dict:
    """A probe's readings with its correction added, and as it reads them (calibration.h)."""
    temp, rh = device.offsets.get(p["address"], (0.0, 0.0))
    return {
        "temp": round(p["temp"] + temp, 1),
        "rh": round(min(100.0, max(0.0, p["rh"] + rh)), 1),
        "raw_temp": p["temp"],
        "raw_rh": p["rh"],
        "offset_temp": temp,
        "offset_rh": rh,
    }


def calibrate(device: Device, q: dict) -> tuple[dict, int]:
    """op=calibrate (from, temp, rh): added to everything the probe reads."""
    temp, rh = float(q["temp"]), float(q["rh"])
    if abs(temp) > 20 or abs(rh) > 50:
        return {"error": "the temperature correction must be within 20 °C either way"}, 400
    device.offsets[int(q["from"])] = (temp, rh)
    return {"ok": True}, 200


def probes_json(device: Device) -> dict:
    """GET /api/probes: the last scan's finds, with the zone using each."""
    zones = {a: z["name"] for z in device.state["zones"] for a in addresses(z)}
    found = [
        {
            "answering": True,
            **p,
            **corrected(device, p),
            "zone": zones.get(p["address"]),
            "name": device.probe_names.get(p["address"]),
        }
        for p in device.probes["found"]
    ]
    used = set(zones) | {p["address"] for p in found} | {k["address"] for k in device.probes["kept"]}
    nxt = next((a for a in range(2, PROBE_ADDRESS_MAX + 1) if a not in used), 0)
    return {**device.probes, "found": found, "next": nxt}


def finish_scan(device: Device) -> None:
    """What a finished scan finds (the mock doesn't take 45 seconds)."""
    device.probes["scanning"] = False
    device.probes["at"] = PROBE_ADDRESS_MAX
    device.probes["found"] = [{"address": a, "temp": t, "rh": rh} for a, (t, rh) in sorted(device.bus.items())]


def readdress_problem(device: Device, q: dict) -> str:
    """probes_glue.cpp readdress_problem_() (and, for op=move, the zone it needs)."""
    src, dst = int(q.get("from", 0)), int(q.get("to", 0))
    zones = {a for z in device.state["zones"] for a in addresses(z)}
    problems = [
        (not 1 <= dst <= PROBE_ADDRESS_MAX or src == dst, "addresses are 1 to 247"),
        (dst == 1, "address 1 is where new probes arrive"),
        (
            dst in {k["address"] for k in device.probes["kept"]},
            f"address {dst} is kept for another probe. If that probe is gone for good, free the address first",
        ),
        (dst in zones, f"a zone already uses probe {dst}"),
        (q["op"] == "move" and src not in zones, f"no zone uses probe {src}"),
    ]
    return next((text for bad, text in problems if bad), "")


def post_probes(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/probes: op=scan; op=readdress (from, to): the probe takes the address at once here
    (a real XY-MD02 needs a power cycle); op=move: the same, and the zone using it follows; op=free
    (from): an address kept for a probe that isn't plugged in is free again."""
    if q.get("op") == "scan":
        device.probes.update(scanning=True, at=0, found=[])
        return {"ok": True}, 200
    if q.get("op") == "free":
        address = int(q.get("from", 0))
        if any(address in addresses(z) for z in device.state["zones"]):
            return {"error": f"a zone uses probe {address}"}, 400
        device.probes["kept"] = [k for k in device.probes["kept"] if k["address"] != address]
        return {"ok": True}, 200
    if q.get("op") not in ("readdress", "move"):
        return {"error": "op must be scan, readdress, move, free or calibrate"}, 400
    if problem := readdress_problem(device, q):
        return {"error": problem}, 400
    src, dst = int(q["from"]), int(q["to"])
    for z in device.state["zones"]:
        for p in z["probes"]:
            if q["op"] == "move" and p["address"] == src:
                p["address"] = dst
    device.bus[dst] = device.bus.pop(src)
    device.probes["readdress"] = {"state": "done", "from": src, "to": dst}
    finish_scan(device)
    return {"ok": True}, 200


def post_names(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/names: kind=dimmer|relay (n 1-based) or probe (n its address), name ("" resets)."""
    kind, n, name = q.get("kind"), int(q.get("n") or 0), q.get("name", "").strip()
    if len(name) > 24:
        return {"error": "the name must be 1–24 ordinary characters"}, 400
    if kind == "probe":
        if n == 1:
            return {"error": "a new probe is named once it has an address of its own"}, 400
        if name:
            device.probe_names[n] = name
        else:
            device.probe_names.pop(n, None)
        return {"ok": True}, 200
    items = device.state.get({"dimmer": "heaters", "relay": "relays"}.get(kind, ""), [])
    if not 1 <= n <= len(items):
        return {"error": f"there's no such {kind}"}, 400
    items[n - 1]["label"] = name or items[n - 1]["name"]
    device.state["ha"]["behind"] = True  # Home Assistant's entities are named at the next build
    return {"ok": True}, 200


def post_warning(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/warning: read=1."""
    if q.get("read") != "1":
        return {"error": "read must be 1"}, 400
    device.state["warning_read"] = True
    return {"ok": True}, 200


def post_watcher(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/watcher: op=cut (zone, cut; "" for the default) or op=reset."""
    if q.get("op") == "reset":
        if not device.watcher["fitted"]:
            return {"error": "the watcher isn't fitted (or there's no link to it in this build)"}, 400
        device.watcher.update(tripped=False, state="Allowing heating")
        return {"ok": True}, 200
    zone = next((z for z in device.state["zones"] if str(z["id"]) == q.get("zone")), None)
    problem = "there's no such zone" if zone is None else ""
    if zone is not None and q.get("cut", "") != "":
        problem = watch_cut_problem(zone, float(q["cut"]))
    if problem:
        return {"error": problem}, 400
    if q.get("cut", "") == "":
        device.watch_cuts.pop(zone["id"], None)
    else:
        device.watch_cuts[zone["id"]] = float(q["cut"])
    return {"ok": True}, 200


def history(device: Device) -> dict:
    """The last 24 h: each zone in the list's temperature and target, then the dimmers."""
    zones = len(device.state["zones"])
    rows = [
        [t]
        + [x for z in range(zones) for x in (value(t, (z % 3) * 3), value(t, (z % 3) * 3 + 2))]
        + [value(t, 9 + h) for h in range(4)]
        + [value(t, PROBE_COLUMNS + 2 * i) for i in range(len(LOGGED_PROBES))]
        for t in range(NOW - 86400, NOW, 300)
    ]
    return {"names": [], "probes": LOGGED_PROBES, "rows": rows}


def log_files() -> dict:
    files = [{"name": ymd(d) + ".rlg", "size": 47104} for d in range(TODAY - 3, TODAY + 1)]
    names = ["20261120-1.rlg", "undated.rlg", "events-202611.txt", "events-202612.txt", "events.txt", "photo.jpg"]
    return {"files": [*files, *({"name": n, "size": 12000} for n in names)]}


def day_range(q: dict) -> range:
    days = int(q.get("days", 1))
    first = day_number(q["from"]) if "from" in q else TODAY - days + 1
    return range(first, min(first + days, TODAY + 1))


def log_data(q: dict) -> dict:
    days = day_range(q)
    step = max(int(q.get("step", 1)), (len(days) * 1440 + 1999) // 2000)
    out = []
    for d in days:
        rows = [
            [d * 86400 + s * 60] + [value(d * 86400 + s * 60, i) for i in range(NV)] + [3]
            for s in range(0, 1440, step)
            if d * 86400 + s * 60 <= NOW
        ]
        entry = {"date": ymd(d), "rows": rows}
        if not out:
            entry.update(names=NAMES + RELAYS, nv=NV)
        out.append(entry)
    return {"step": step, "days": out}


def log_summary(q: dict) -> dict:
    out = []
    for d in day_range(q):
        entry = {"date": ymd(d), "filled": 1440, **summary(d), "on": [1440, 600, 0, 0, 0]}
        if not out:
            entry.update(names=NAMES + RELAYS, nv=NV)
        out.append(entry)
    return {"days": out}


SELF_TEST_CRON = re.compile(r"^\d{1,2} \S+ \S+ \S+ \S+$")


def post_self_test(device: Device, q: dict) -> tuple[dict, str, int]:
    """POST /api/selftest: the controller refuses text it can't parse (here, roughly: 5 fields,
    a plain minute)."""
    if not SELF_TEST_CRON.match(q.get("s", "")):
        return {"error": "the minute must be a single number (at most one test an hour)"}, "application/json", 400
    device.state["self_test"] = q["s"]
    return {"ok": True}, "application/json", 200


def job_limits(device: Device) -> dict:
    zones = [{"id": z["id"], "name": z["name"]} for z in device.state["zones"]]
    return {"zones": zones, "heaters": 4, "aux": 4, "max_jobs": MAX_JOBS}


def lists(device: Device) -> dict:
    """GET /api/lists: what a build reads to make the zones' and jobs' Home Assistant entities."""
    return {
        "fingerprint": 1,
        "zones": [{"id": z["id"], "name": z["name"]} for z in device.state["zones"]],
        "jobs": [{"id": j["id"], "name": j["name"]} for j in device.jobs],
    }


def job_text_problem(text: str) -> str:
    """Roughly what the controller refuses."""
    if not text.strip():
        return "the job is empty"
    if "run=every" in text and "for=" not in text:
        return "every: needs for= (how long each run lasts)"
    return ""


def add_job(device: Device, q: dict) -> tuple[dict, int]:
    if len(device.jobs) >= MAX_JOBS:
        return {"error": "there are already 32 jobs, the most there can be"}, 400
    problem = job_text_problem(q.get("def", ""))
    if problem:
        return {"error": problem}, 400
    job_id = device.next_job
    device.next_job += 1
    device.jobs.append(
        {"id": job_id, "name": job_name(q["def"], job_id), "def": q["def"], "en": q.get("en") == "1", "on": False}
        | {"status": "Idle"}
    )
    return {"ok": True}, 200


def edit_job(job: dict, q: dict) -> tuple[dict, int]:
    if "def" in q:
        problem = job_text_problem(q["def"])
        if problem:
            return {"error": problem}, 400
        job["def"] = q["def"]
        job["name"] = job_name(q["def"], job["id"])
        job["status"] = "Idle"
    if "en" in q:
        job["en"] = q["en"] == "1"
    if q.get("run") == "1":
        job["on"] = True
        job["status"] = "Running, 300 s left"
    return {"ok": True}, 200


def post_job(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/jobs: op=add (def, en), op=edit (id; def, en, run) or op=remove (id)."""
    if q.get("op") == "add":
        return add_job(device, q)
    job = next((j for j in device.jobs if str(j["id"]) == q.get("id")), None)
    if job is None:
        return {"error": "there's no such job"}, 400
    if q.get("op") == "remove":
        users = [j["name"] for j in device.jobs if f"job{job['id']}" in j["def"] and j is not job]
        if users:
            return {"error": f"{users[0]} uses it: change that job first"}, 400
        device.jobs.remove(job)
        return {"ok": True}, 200
    return edit_job(job, q)


NEW_ADDRESS_REFUSED = (
    "address 1 is where new probes arrive (the controller gives each one an address of its own): "
    "pick the probe's own address"
)


def zone_problem(device: Device, q: dict, self_id: int) -> str:
    """What the controller would refuse in a zone (zone_list.cpp, zones_glue.cpp), roughly."""
    others = [z for z in device.state["zones"] if z["id"] != self_id]
    name = q.get("name", "").strip()
    wanted = [int(a) for a in q.get("probes", "").split(",") if a]
    owner = next(((z, a) for z in others for a in wanted if a in addresses(z)), None)
    problems = [
        (not name, "a zone needs a name"),
        (any(z["name"].lower() == name.lower() for z in others), f"there's already a zone called {name}"),
        (not wanted, "a zone needs a probe"),
        (any(not 1 <= a <= 247 for a in wanted), "the probe address must be 1–247"),
        (1 in wanted, NEW_ADDRESS_REFUSED),
        (owner is not None, f"probe {owner[1]} is already {owner[0]['name']}'s" if owner else ""),
        (float(q.get("max") or 0) - float(q.get("min") or 0) < 1, "max must be at least 1 °C above min"),
    ]
    return next((text for bad, text in problems if bad), "")


def add_zone(device: Device, q: dict) -> tuple[dict, int]:
    zones = device.state["zones"]
    problem = "there are already 16 zones, the most there can be" if len(zones) >= MAX_ZONES else ""
    problem = problem or zone_problem(device, q, 0)
    if problem:
        return {"error": problem}, 400
    first = zones[0] if zones else initial_zones()[0]
    zone = {
        **first,
        "id": device.next_zone,
        "name": q["name"].strip(),
        "probes": [zone_probe(int(a), None) for a in q["probes"].split(",")],
        "min": float(q["min"]),
        "max": float(q["max"]),
        "fresh": False,
        "temp": None,
        "humidity": None,
    }
    device.next_zone += 1
    zones.append(zone)
    return {"ok": True}, 200


def post_zone(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/zones: op=add (name, probes, min, max), op=edit (id and those) or op=remove (id)."""
    if q.get("op") == "add":
        return add_zone(device, q)
    zone = next((z for z in device.state["zones"] if str(z["id"]) == q.get("id")), None)
    if zone is None:
        return {"error": "there's no such zone"}, 400
    if q.get("op") == "remove":
        device.state["zones"].remove(zone)
        for heater in device.state["heaters"]:
            heater["links"] = [i for i in heater["links"] if i != zone["id"]]
        return {"ok": True}, 200
    problem = zone_problem(device, q, zone["id"])
    if problem:
        return {"error": problem}, 400
    had = {p["address"]: p for p in zone["probes"]}
    zone["probes"] = [had.get(int(a), zone_probe(int(a))) for a in q["probes"].split(",")]
    zone.update(name=q["name"].strip(), min=float(q["min"]), max=float(q["max"]))
    zone.update({k: q[k] for k in ("heat_on", "scram_on", "lost") if k in q}, gap=float(q.get("gap", 5)))
    return {"ok": True}, 200


def post_links(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/links: heater=N (1-based) & zones=id,id."""
    heaters = device.state["heaters"]
    n = int(q.get("heater", 0))
    ids = [int(x) for x in q.get("zones", "").split(",") if x]
    known = {z["id"] for z in device.state["zones"]}
    if not 1 <= n <= len(heaters) or not set(ids) <= known:
        return {"error": "there's no such dimmer or zone"}, 400
    heaters[n - 1]["links"] = ids
    return {"ok": True}, 200


class Handler(http.server.BaseHTTPRequestHandler):
    """The mock's HTTP handler; make_handler() binds it to a Device."""

    device: Device

    def log_message(self, *args):  # quiet
        pass

    def send(self, body, content_type="application/json", code=200):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        # As the ESP-IDF: a name without "=" isn't there at all.
        q = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
        if url.path == "/schedule":
            return self.redirect("/")
        if url.path == "/events":
            return self.serve_events()
        if url.path == "/" and "entities" in q:
            return self.send(b"ESPHome entities", "text/plain")
        if url.path == "/" or url.path.startswith("/ui/"):
            return self.serve_file(url.path)
        route = {
            "/api/state": lambda: {**self.device.state, "watcher": watcher_state(self.device)},
            "/api/history": lambda: history(self.device),
            "/api/logs": log_files,
            "/api/jobs": lambda: {"jobs": self.device.jobs, "limits": job_limits(self.device)},
            "/api/lists": lambda: lists(self.device),
            "/api/probes": lambda: probes_json(self.device),
            "/api/sections": lambda: sections_json(self.device),
            "/api/logdata": lambda: log_data(q),
            "/api/logsummary": lambda: log_summary(q),
        }.get(url.path)
        if route is None:
            return self.get_entity(url.path, q)
        return self.send(route())

    def get_entity(self, path: str, q: dict):
        parts = [urllib.parse.unquote(p) for p in path.split("/")[1:]]
        e = self.device.entities.get(tuple(parts)) if len(parts) == 2 else None
        if e is None:
            return self.send({"error": "not found"}, code=404)
        return self.send(entity_json(parts[0], parts[1], e, q.get("detail") == "all"))

    def serve_events(self):
        """ESPHome's event stream, as the device sends it to a new client: the config, every
        entity in full, then log lines. The mock then closes it, asking the browser not to
        reconnect for an hour. As from ESPHome 2026.12 there are no sections (sorting groups):
        the page gets them from /api/sections."""
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        out = ["retry: 3600000\n\n", event("ping", {"title": "viv-controller", "log": True, "lang": "en"})]
        out += [event("state", ungrouped(entity_json(d, n, e, True))) for (d, n), e in self.device.entities.items()]
        out += [event("log", line) for line in LOG_LINES]
        self.wfile.write("".join(out).encode())

    def redirect(self, location: str):
        """As the device: /schedule, the page's old address, goes to /."""
        self.send_response(302)
        self.send_header("Location", location)
        self.end_headers()

    def serve_file(self, path: str):
        """Only what the firmware embeds, read fresh so edits show on reload."""
        asset = embedded_assets().get(path)
        if asset is None:
            return self.send({"error": "not found"}, code=404)
        content_type, data = asset
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
        return None

    def do_POST(self):
        url = urllib.parse.urlparse(self.path)
        length = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(length).decode()
        q = {k: v[0] for k, v in urllib.parse.parse_qs(body, keep_blank_values=True).items()}
        self.device.posts.append((url.path, q))
        posts = {
            "/api/jobs": post_job,
            "/api/zones": post_zone,
            "/api/links": post_links,
            "/api/watcher": post_watcher,
            "/api/probes": lambda device, q: (calibrate if q.get("op") == "calibrate" else post_probes)(device, q),
            "/api/names": post_names,
            "/api/warning": post_warning,
        }
        if url.path in posts:
            reply, code = posts[url.path](self.device, q)
            if code == 200 and url.path in ("/api/jobs", "/api/zones"):
                self.device.state["ha"]["behind"] = True
            return self.send(reply, code=code)
        if url.path == "/api/schedule":
            return self.send({"ok": True})
        if url.path == "/api/selftest":
            return self.send(*post_self_test(self.device, q))
        parts = [urllib.parse.unquote(p) for p in url.path.split("/")[1:]]
        if len(parts) == 3:
            query = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
            self.device.posts.append((url.path, query))
            code = set_entity(self.device, *parts, query)
            return self.send(b"", "text/plain", code)
        return self.send({"error": "not found"}, code=404)


def make_handler(device: Device) -> type[Handler]:
    return type("BoundHandler", (Handler,), {"device": device})


def serve(port: int = 0) -> tuple[http.server.ThreadingHTTPServer, Device]:
    """Starts the mock in a background thread; returns the server and its state."""
    device = Device()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), make_handler(device))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, device


if __name__ == "__main__":
    srv, _ = serve(int(sys.argv[1]) if len(sys.argv) > 1 else 8790)
    print(f"http://127.0.0.1:{srv.server_address[1]}/")
    threading.Event().wait()
