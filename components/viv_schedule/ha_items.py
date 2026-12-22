"""Home Assistant entities for each zone and job, made when the firmware is built.

The zones and jobs are lists the user keeps on the controller's page, but ESPHome makes every
entity at build time. So, with `ha_entities_from:` set, the build asks the running controller for
its lists (GET /api/lists, with the page's login), keeps a copy beside the build, and makes the
entities from them; if the controller can't be reached it uses that copy, or makes none. Each
entity is bound to its zone's or job's id, never to a position in the list. The controller knows
the lists' fingerprint at build time, so the page can say when Home Assistant is behind.
"""

import http.client
import json
import logging
from pathlib import Path
import urllib.request

from esphome.components import binary_sensor, button, sensor, switch, text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_PASSWORD, CONF_TIMEOUT, CONF_USERNAME
from esphome.core import CORE
from esphome.helpers import sanitize, snake_case

_LOGGER = logging.getLogger(__name__)

CONF_HA_ENTITIES_FROM = "ha_entities_from"
CONF_HOST = "host"
CONF_HA_ZONES = "ha_zones"
CONF_HA_JOBS = "ha_jobs"
CONF_HA_PROBES = "ha_probes"
CONF_BUILT_LISTS = "built_lists"
CONF_ITEM = "item"
CONF_TEMPERATURE = "temperature"
CONF_HUMIDITY = "humidity"
CONF_TARGET = "target"
CONF_PROBE_FAULT = "probe_fault"
CONF_RUNNING = "running"
CONF_STATUS = "status"
CONF_ENABLED = "enabled"
CONF_RUN_NOW = "run_now"

# Where the controller is (by default <device name>.local), and the page's login (the
# web_username / web_password secrets).
SOURCE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_HOST): cv.string_strict,
        cv.Optional(CONF_USERNAME, default=""): cv.string,
        cv.Optional(CONF_PASSWORD, default=""): cv.string,
        cv.Optional(CONF_TIMEOUT, default="5s"): cv.positive_time_period_seconds,
    }
)


def entity_schemas(switch_class, button_class):
    """The entities each zone, job and probe gets (the switch and button classes are the component's)."""
    temperature = sensor.sensor_schema(
        unit_of_measurement="°C", device_class="temperature", state_class="measurement", accuracy_decimals=1
    )
    humidity = sensor.sensor_schema(
        unit_of_measurement="%", device_class="humidity", state_class="measurement", accuracy_decimals=1
    )
    item = cv.int_range(min=1, max=65535)
    probe = cv.Schema(
        {
            cv.Required(CONF_ITEM): item,
            cv.Required(CONF_TEMPERATURE): temperature,
            cv.Required(CONF_HUMIDITY): humidity,
        }
    )
    zone = probe.extend(
        {
            cv.Required(CONF_TARGET): sensor.sensor_schema(
                unit_of_measurement="°C", device_class="temperature", accuracy_decimals=1
            ),
            cv.Required(CONF_PROBE_FAULT): binary_sensor.binary_sensor_schema(device_class="problem"),
        }
    )
    job = cv.Schema(
        {
            cv.Required(CONF_ITEM): item,
            cv.Required(CONF_RUNNING): binary_sensor.binary_sensor_schema(icon="mdi:play-circle-outline"),
            cv.Required(CONF_STATUS): text_sensor.text_sensor_schema(
                icon="mdi:information-outline", entity_category="diagnostic"
            ),
            cv.Required(CONF_ENABLED): switch.switch_schema(switch_class, icon="mdi:play-pause"),
            cv.Required(CONF_RUN_NOW): button.button_schema(button_class, icon="mdi:play"),
        }
    )
    return zone, job, probe


def cache_path() -> Path:
    """The copy of the lists the last build read, beside the build."""
    return CORE.relative_internal_path(f"{CORE.name}.viv-lists.json")


def _valid_lists(data) -> bool:
    items = [*data.get("zones", []), *data.get("jobs", []), *data.get("probes", [])] if isinstance(data, dict) else []
    return (
        isinstance(data, dict)
        and isinstance(data.get("fingerprint"), int)
        and all(isinstance(i.get("id"), int) and isinstance(i.get("name"), str) for i in items)
    )


def host_of(source) -> str:
    return source.get(CONF_HOST) or f"{CORE.name}.local"


def fetch_lists(source) -> dict:
    """The controller's lists, from GET /api/lists. Raises OSError or ValueError if it can't."""
    url = f"http://{host_of(source)}/api/lists"
    passwords = urllib.request.HTTPPasswordMgrWithDefaultRealm()
    passwords.add_password(None, url, source[CONF_USERNAME], source[CONF_PASSWORD])
    opener = urllib.request.build_opener(urllib.request.HTTPDigestAuthHandler(passwords))
    with opener.open(url, timeout=source[CONF_TIMEOUT].total_seconds) as reply:
        data = json.loads(reply.read().decode("utf-8"))
    if not _valid_lists(data):
        raise ValueError("the reply isn't the zone and job lists")
    return data


def _cached():
    try:
        data = json.loads(cache_path().read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    return data if _valid_lists(data) else None


def read_lists(source):
    """The lists from the controller (saving a copy), else the copy, else None. Says which."""
    host = host_of(source)
    try:
        data = fetch_lists(source)
    except (OSError, ValueError, http.client.HTTPException) as err:
        data = _cached()
        if data is None:
            _LOGGER.warning(
                "viv_schedule: couldn't read the zones and jobs from %s (%s) and there's no saved copy: "
                "this build has no per-zone or per-job Home Assistant entities",
                host,
                err,
            )
        else:
            _LOGGER.warning(
                "viv_schedule: couldn't read the zones and jobs from %s (%s): using the copy saved at %s",
                host,
                err,
                cache_path(),
            )
        return data
    path = cache_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=1), encoding="utf-8")
    _LOGGER.info(
        "viv_schedule: Home Assistant entities for %d zones and %d jobs, from %s",
        len(data["zones"]),
        len(data["jobs"]),
        host,
    )
    return data


def _key(name: str) -> str:
    """What ESPHome tells entities apart by: "Fan 1" and "fan/1" are the same to it."""
    return sanitize(snake_case(name))


def _unique(name: str, used: set, own: str) -> str:
    """Entity names must differ: a name already used gets what makes this one its `own` added ("job 7")."""
    unique = name if _key(name) not in used else f"{name} ({own})"
    used.add(_key(unique))
    return unique


def item_configs(data, zone_schema, job_schema, probe_schema):
    """The zones', jobs' and probes' entity configs, validated like any other ESPHome entity's."""
    zones = [
        zone_schema(
            {
                CONF_ITEM: z["id"],
                CONF_TEMPERATURE: {"name": f"{z['name']} temperature"},
                CONF_HUMIDITY: {"name": f"{z['name']} humidity"},
                CONF_TARGET: {"name": f"{z['name']} current target"},
                CONF_PROBE_FAULT: {"name": f"{z['name']} probe fault"},
            }
        )
        for z in data["zones"]
    ]
    used: set = {_key(z["name"]) for z in data["zones"]}
    jobs = []
    for j in data["jobs"]:
        name = _unique(j["name"], used, f"job {j['id']}")
        jobs.append(
            job_schema(
                {
                    CONF_ITEM: j["id"],
                    CONF_RUNNING: {"name": f"{name} running"},
                    CONF_STATUS: {"name": f"{name} status"},
                    CONF_ENABLED: {"name": f"{name} enabled"},
                    CONF_RUN_NOW: {"name": f"{name} run now"},
                }
            )
        )
    # Each probe of a zone with several. (A controller on older firmware lists none.)
    used = {_key(z["name"]) for z in data["zones"]}
    probes = []
    for p in data.get("probes", []):
        name = _unique(p["name"], used, f"probe {p['id']}")
        probes.append(
            probe_schema(
                {
                    CONF_ITEM: p["id"],
                    CONF_TEMPERATURE: {"name": f"{name} temperature"},
                    CONF_HUMIDITY: {"name": f"{name} humidity"},
                }
            )
        )
    return zones, jobs, probes
