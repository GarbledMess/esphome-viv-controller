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
NV = len(NAMES)
RELAYS = ["SCRAM", "Aux 1", "Aux 2", "Aux 3", "Aux 4"]


def value(t: int, i: int) -> float:
    """A believable logged value i at unix time t."""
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


def initial_jobs() -> list[dict]:
    return [
        {
            "def": "name=Lights;run=window;from=08:00;to=20:00;do=aux1",
            "en": True,
            "on": True,
            "status": "Running 412 min",
        },
        {
            "def": (
                "name=Fogger;run=when;if=z1h<08:00=70,20:00=85;hys=5;for=45s;rest=20;do=ha;entity=switch.viv1_fogger"
            ),
            "en": True,
            "on": False,
            "status": "Resting, 12 min left",
        },
        {
            "def": (
                "name=Alert;run=when;if=alarm;do=ha;start=notify.mobile_app_jack;"
                "data=title=Reptiles&message=Alarm: {name}"
            ),
            "en": True,
            "on": False,
            "status": "Idle",
        },
        {"def": "run=when;if=z9t>3;do=aux1", "en": False, "on": False, "status": "Error: if: unknown source z9t"},
    ] + [{"def": "", "en": False, "on": False, "status": "Unused"} for _ in range(4)]


def num(value: float, lo: float, hi: float, step: float, uom: str) -> dict:
    """A number entity's JSON. ESPHome sends a number's value, min, max and step as strings."""
    return {"value": f"{value:g}", "min_value": f"{lo:g}", "max_value": f"{hi:g}", "step": f"{step:g}", "uom": uom}


def sel(value: str, *options: str) -> dict:
    return {"value": value, "option": list(options)}


def _zone_entities(n: int, name: str) -> dict[tuple[str, str], dict]:
    return {
        ("sensor", f"Zone {n} temperature"): {"value": 30.1, "uom": "°C"},
        ("sensor", f"Zone {n} humidity"): {"value": 60.0, "uom": "%"},
        ("number", f"Zone {n} min temperature"): num(20, 5, 40, 0.5, "°C"),
        ("number", f"Zone {n} max temperature"): num(42, 20, 60, 0.5, "°C"),
        ("sensor", f"Zone {n} current target"): {"value": 31.0, "uom": "°C"},
        ("text_sensor", f"Zone {n} schedule"): {"value": f"{name}: 07:30=34/ease-in/90;19:30=24/smooth/90"},
        ("binary_sensor", f"Zone {n} probe fault"): {"value": False},
        ("binary_sensor", f"Zone {n} below min"): {"value": False},
        ("binary_sensor", f"Zone {n} at max limit"): {"value": False},
    }


def _heater_entities(n: int) -> dict[tuple[str, str], dict]:
    found = {
        ("sensor", f"Heater {n} output"): {"value": 40.0, "uom": "%"},
        ("select", f"Heater {n} mode"): sel("Auto", "Auto", "Manual", "Off"),
        ("number", f"Heater {n} manual output"): num(0, 0, 100, 1, "%"),
        ("select", f"Heater {n} regulates on"): sel("Hottest linked zone", "Hottest linked zone", "Average"),
        ("sensor", f"Heater {n} regulated temperature"): {"value": 30.1, "uom": "°C"},
        ("number", f"Heater {n} PID Kp"): num(8, 0, 100, 0.1, ""),
        ("number", f"Heater {n} PID Ki"): num(0.02, 0, 1, 0.001, ""),
        ("binary_sensor", f"Heater {n} autotune running"): {"value": False},
        ("binary_sensor", f"Heater {n} lamp or dimmer fault"): {"value": False},
        ("binary_sensor", f"Heater {n} can't reach target"): {"value": False},
        ("binary_sensor", f"Heater {n} has no zone linked"): {"value": False},
        ("button", f"Heater {n} retune now"): {},
    }
    for z in range(1, len(ZONES) + 1):
        found["switch", f"Heater {n} linked to zone {z}"] = {"value": z == min(n, len(ZONES))}
    return found


def _aux_entities(n: int) -> dict[tuple[str, str], dict]:
    return {
        ("select", f"Aux {n} mode"): sel("Jobs", "Jobs", "On", "Off"),
        ("switch", f"Aux {n} relay"): {"value": False},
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
        **{f"Zone {n}": _zone_entities(n, z) for n, z in enumerate(ZONES, 1)},
        **{f"Heater {n}": _heater_entities(n) for n in range(1, 5)},
        "Aux relays": {k: v for n in range(1, 5) for k, v in _aux_entities(n).items()},
        "Jobs": {("text", "Job 1"): {"value": ""}, ("switch", "Job 1 enabled"): {"value": True}},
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
        ("text_sensor", "Alarms"): {"value": ""},
        ("text_sensor", "Self-test"): {"value": "All OK"},
        ("binary_sensor", "SCRAM relay fault"): {"value": False},
        ("binary_sensor", "Clock battery fault"): {"value": False},
        ("select", "Welded SCRAM relay"): {
            "value": "Keep heating, raise an alarm",
            "option": ["Keep heating, raise an alarm", "Stop heating and aux, raise an alarm"],
        },
        ("switch", "Lamp check"): {"value": True},
        ("number", "Lamp check: full power for"): num(20, 5, 120, 1, "min"),
        ("number", "Lamp check: under target by"): num(1, 0.5, 3, 0.5, "°C"),
        ("number", "Lamp check: off for"): num(5, 2, 15, 1, "min"),
        ("number", "Lamp check: at most every"): num(2, 1, 24, 1, "h"),
        ("number", "Stuck-on check: heaters off for"): num(5, 2, 30, 1, "min"),
        ("number", "Stuck-on check: rise of"): num(2, 1, 5, 0.5, "°C"),
        ("number", "Stuck probe check: unchanged for"): num(60, 15, 240, 5, "min"),
        ("number", "Lost probe: respond after"): num(5, 1, 30, 1, "min"),
        ("select", "Lost probe response"): {
            "value": "SCRAM (all heaters off)",
            "option": [
                "SCRAM (all heaters off)",
                "Stepped (its heaters off, SCRAM if unconfirmed)",
                "Only its own heaters off",
            ],
        },
        ("switch", "Independent watcher fitted"): {"value": False},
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
    f"{ESC}[0;36m[D][sensor:131]: 'Zone 1 temperature' >> 30.1 °C{ESC}[0m",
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
        self.state = {
            "valid": True,
            "now": (NOW % 86400) / 60,
            "styles": ["step", "linear", "smooth", "ease-in", "ease-out"],
            "zones": [
                {
                    "name": z,
                    "temp": 30.1,
                    "target": 31,
                    "min": 20,
                    "max": 42,
                    "schedule": "07:30=34/ease-in/90;19:30=24/smooth/90",
                    "points": [
                        {"m": 450, "t": 34, "s": "ease-in", "r": 90},
                        {"m": 1170, "t": 24, "s": "smooth", "r": 90},
                    ],
                }
                for z in ZONES
            ],
            "heaters": [{"name": f"Lamp {i}", "output": 40.0} for i in range(1, 5)],
            "relays": [{"name": r, "on": r == "SCRAM", "count": 3, "hours": 120.5} for r in RELAYS],
            "sd": {"present": True, "free_mb": 29800, "total_mb": 30436, "dropped": 0},
            "events": ["2026-11-18 08:00:00,Controller started"],
            "self_test": "0 12 * * *",
        }


def history() -> dict:
    rows = [
        [t]
        + [x for z in range(3) for x in (value(t, z * 3), value(t, z * 3 + 2))]
        + [value(t, 9 + h) for h in range(4)]
        for t in range(NOW - 86400, NOW, 300)
    ]
    return {"names": [], "rows": rows}


def log_files() -> dict:
    files = [{"name": ymd(d) + ".rlg", "size": 47104} for d in range(TODAY - 3, TODAY + 1)]
    return {"files": [*files, {"name": "events-202611.txt", "size": 1200}]}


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


def post_job(device: Device, q: dict) -> tuple[dict, int]:
    """POST /api/jobs: a job's new definition, enable switch or run-now, as the controller takes them."""
    job = device.jobs[int(q["i"]) - 1]
    if "def" in q:
        if "run=every" in q["def"] and "for=" not in q["def"]:
            return {"error": "every: needs for= (how long each run lasts)"}, 400
        job["def"] = q["def"]
        job["status"] = "Idle" if q["def"] else "Unused"
    if "en" in q:
        job["en"] = q["en"] == "1"
    if q.get("run") == "1":
        job["on"] = True
        job["status"] = "Running, 300 s left"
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
            "/api/state": lambda: self.device.state,
            "/api/history": history,
            "/api/logs": log_files,
            "/api/jobs": lambda: {"jobs": self.device.jobs, "limits": {"zones": 3, "heaters": 4, "aux": 4}},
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
        """ESPHome's event stream, as the device sends it to a new client: the config, the
        sections, every entity in full, then log lines. The mock then closes it, asking the browser
        not to reconnect for an hour."""
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        out = ["retry: 3600000\n\n", event("ping", {"title": "viv-controller", "log": True, "lang": "en"})]
        groups = sorted({(e["group_weight"], e.get("sorting_group", "")) for e in self.device.entities.values()})
        out += [event("sorting_group", {"name": g, "sorting_weight": w * 10}) for w, g in groups if g]
        out += [event("state", entity_json(d, n, e, True)) for (d, n), e in self.device.entities.items()]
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
        if url.path == "/api/jobs":
            reply, code = post_job(self.device, q)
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
