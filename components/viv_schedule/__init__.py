"""The zones and jobs set up on the page (stored on the device), their schedules, 24 h history, SD
logging, the event log and the controller's web page (web/)."""

import gzip
from pathlib import Path

import esphome.codegen as cg
from esphome.components import (
    binary_sensor,
    button,
    number,
    sensor,
    switch,
    text,
    text_sensor,
    time,
    uart,
    viv_radio,
)
from esphome.components.viv_core import entity, sections, web_section
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INTERNAL,
    CONF_NAME,
    CONF_TIME_ID,
    CONF_UART_ID,
)
from esphome.core import CORE
from esphome.coroutine import coroutine_with_priority
import esphome.final_validate as fv

from . import entity_names, ha_items

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["time"]
AUTO_LOAD = ["viv_core", "sensor", "binary_sensor", "switch", "text", "text_sensor", "button", "json"]

CONF_ZONES = "zones"
CONF_HEATERS = "heaters"
CONF_MIN = "min"
CONF_MAX = "max"
CONF_PROBES = "probes"
CONF_OUTPUT = "output"
CONF_SCHEDULE = "schedule"
CONF_WEB_UI = "web_ui"
CONF_RELAYS = "relays"
CONF_BUILT_NAMES = "built_names"
CONF_SWITCH = "switch"
CONF_SD_CARD = "sd_card"
CONF_JOBS = "jobs"
CONF_FIRST_BOOT = "first_boot"
CONF_HA_ACTION_STATUS = "ha_action_status"
CONF_TEST_SCHEDULE = "test_schedule"
CONF_WATCHER = "watcher"
CONF_TEST = "test"
CONF_FITTED = "fitted"
CONF_MARGIN = "margin"
CONF_BOX_CUT_OFF = "box_cut_off"
CONF_LINK_ID = "link_id"
CONF_RADIO_ID = "radio_id"


CONF_CS_PIN = "cs_pin"
CONF_CLK_PIN = "clk_pin"
CONF_MOSI_PIN = "mosi_pin"
CONF_MISO_PIN = "miso_pin"
CONF_PRESENT = "present"
CONF_FREE_SPACE = "free_space"

viv_schedule_ns = cg.esphome_ns.namespace("viv_schedule")
VivSchedule = viv_schedule_ns.class_("VivSchedule", cg.PollingComponent)
StartingZone = viv_schedule_ns.struct("StartingZone")
HaZoneEntities = viv_schedule_ns.struct("HaZoneEntities")
HaJobEntities = viv_schedule_ns.struct("HaJobEntities")
HaProbeEntities = viv_schedule_ns.struct("HaProbeEntities")
JobEnableSwitch = viv_schedule_ns.class_("JobEnableSwitch", switch.Switch)
JobRunButton = viv_schedule_ns.class_("JobRunButton", button.Button)
HA_ZONE_SCHEMA, HA_JOB_SCHEMA, HA_PROBE_SCHEMA = ha_items.entity_schemas(JobEnableSwitch, JobRunButton)
WebEntry = viv_schedule_ns.class_("WebEntry", cg.Component)
WatcherLink = viv_schedule_ns.class_("WatcherLink")
WatcherTestSwitch = viv_schedule_ns.class_("WatcherTestSwitch", switch.Switch)
CONF_WEB_ENTRY_ID = "web_entry_id"

# Matches viv_core/zone_list.h and job_list.h.
MAX_ZONES = 16
MAX_JOBS = 32

# A zone to start with when the device has no zone list stored (its first boot with this firmware).
STARTING_ZONE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.All(cv.string, cv.Length(min=1, max=24)),
        cv.Required(CONF_PROBES): cv.All(cv.ensure_list(cv.hex_int_range(min=1, max=247)), cv.Length(min=1, max=8)),
        cv.Optional(CONF_MIN, default=20): cv.float_range(min=5, max=50),
        cv.Optional(CONF_MAX, default=40): cv.float_range(min=20, max=55),
        cv.Optional(CONF_SCHEDULE, default=""): cv.string,
        # Heaters (1-based) that heat it
        cv.Optional(CONF_HEATERS, default=[]): cv.ensure_list(cv.int_range(min=1, max=64)),
    }
)


def _distinct_zones(zones):
    names = [z[CONF_NAME].lower() for z in zones]
    probes = [a for z in zones for a in z[CONF_PROBES]]
    for what, seen in (("name", names), ("probes", probes)):
        if len(seen) != len(set(seen)):
            raise cv.Invalid(f"first_boot zones: each needs its own {what}")
    return zones


# What the device starts with on its first boot with this firmware. Ignored once it has a list.
FIRST_BOOT_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ZONES, default=[]): cv.All(
            cv.ensure_list(STARTING_ZONE_SCHEMA), cv.Length(max=MAX_ZONES), _distinct_zones
        ),
        cv.Optional(CONF_JOBS, default=[]): cv.All(cv.ensure_list(cv.string), cv.Length(max=MAX_JOBS)),
    }
)

HEATER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.string,
        cv.Required(CONF_OUTPUT): cv.use_id(sensor.Sensor),
    }
)

RELAY_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.string,
        cv.Required(CONF_SWITCH): cv.use_id(switch.Switch),
    }
)

SD_SCHEMA = cv.Schema(
    {
        # Plain GPIO numbers: these are fixed board wiring (the LOLIN S3 PRO's own
        # SD slot uses GPIO46 for CS, a strapping pin that is safe after boot).
        cv.Required(CONF_CS_PIN): cv.int_range(min=0, max=48),
        cv.Required(CONF_CLK_PIN): cv.int_range(min=0, max=48),
        cv.Required(CONF_MOSI_PIN): cv.int_range(min=0, max=48),
        cv.Required(CONF_MISO_PIN): cv.int_range(min=0, max=48),
        cv.Optional(CONF_PRESENT): binary_sensor.binary_sensor_schema(device_class="connectivity", icon="mdi:sd"),
        cv.Optional(CONF_FREE_SPACE): sensor.sensor_schema(
            unit_of_measurement="MB", accuracy_decimals=0, icon="mdi:sd"
        ),
    }
)

# The independent watcher's settings: worked out from the zones and heater links and sent to it
# over the wire between them while "Independent watcher fitted" is on (watcher_link.h).
WATCHER_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_LINK_ID): cv.declare_id(WatcherLink),
        cv.Required(CONF_FITTED): cv.use_id(switch.Switch),
        # The SCRAM margin: a zone's default watcher cut-off is max + margin + 2 °C (at most 58 °C).
        cv.Required(CONF_MARGIN): cv.use_id(number.Number),
        # The cut-off for the watcher's own controller box sensor, if it has one.
        cv.Optional(CONF_BOX_CUT_OFF): cv.use_id(number.Number),
        # The UART on the wire to the watcher (pins 42 out, 18 in).
        cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
        # Wi-Fi, for while that wire is down.
        cv.Optional(CONF_RADIO_ID): cv.use_id(viv_radio.VivRadio),
        # Turned on by the proof test to open the watcher (viv_control's watcher `test`).
        cv.Required(CONF_TEST): switch.switch_schema(WatcherTestSwitch, entity_category="diagnostic").extend(
            {cv.Optional(CONF_INTERNAL, default=True): cv.boolean}
        ),
    }
)

BASE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VivSchedule),
        # Serves the page at / (registered before web_server's own handler for /).
        cv.GenerateID(CONF_WEB_ENTRY_ID): cv.declare_id(WebEntry),
        cv.Required(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Optional(CONF_HEATERS, default=[]): cv.ensure_list(HEATER_SCHEMA),
        cv.Optional(CONF_RELAYS, default=[]): cv.ensure_list(RELAY_SCHEMA),
        cv.Optional(CONF_SD_CARD): SD_SCHEMA,
        # Zones and jobs are set up on the page; this is only what a device starts with.
        cv.Optional(CONF_FIRST_BOOT, default={}): FIRST_BOOT_SCHEMA,
        # Ask Home Assistant to confirm each action, so a mistyped action or entity is reported.
        cv.Optional(CONF_HA_ACTION_STATUS, default=True): cv.boolean,
        cv.Optional(CONF_WEB_UI, default=True): cv.boolean,
        # "Self-test schedule" (cron text), shown and set from the page's picker.
        cv.Optional(CONF_TEST_SCHEDULE): cv.use_id(text.Text),
        cv.Optional(CONF_WATCHER): WATCHER_SCHEMA,
        # Home Assistant entities for each zone and job, made at build time from the running
        # controller's lists (ha_items.py): host, and the page's login.
        cv.Optional(ha_items.CONF_HA_ENTITIES_FROM): ha_items.SOURCE_SCHEMA,
    }
).extend(cv.polling_component_schema("60s"))


def _add_ha_items(config):
    """With ha_entities_from: the zones' and jobs' entity configs, from the controller's lists."""
    source = config.get(ha_items.CONF_HA_ENTITIES_FROM)
    if source is None:
        return config
    # None read and no copy (a controller still on firmware without /api/lists, or away): no
    # per-item entities, and fingerprint 0, which no real list has, so the page asks for a rebuild.
    data = ha_items.read_lists(source) or {"fingerprint": 0, "zones": [], "jobs": []}
    config = dict(config)
    made = ha_items.item_configs(data, HA_ZONE_SCHEMA, HA_JOB_SCHEMA, HA_PROBE_SCHEMA)
    config[ha_items.CONF_HA_ZONES], config[ha_items.CONF_HA_JOBS], config[ha_items.CONF_HA_PROBES] = made
    config[ha_items.CONF_BUILT_LISTS] = data["fingerprint"]
    config[CONF_BUILT_NAMES] = entity_names.renamed_from(data)
    return config


CONFIG_SCHEMA = cv.All(BASE_SCHEMA, _add_ha_items)


def _final_validate(config):
    """The heaters' and aux relays' entities, renamed after the names given on the page (with
    ha_entities_from); either way, every one's entity names, for the page (entity_names.py)."""
    owners = entity_names.owners_of(config, CONF_HEATERS, CONF_RELAYS)
    entity_names.store(entity_names.rename(fv.full_config.get(), owners, config.get(CONF_BUILT_NAMES, {})))
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def _add_first_boot(var, config):
    first = config[CONF_FIRST_BOOT]
    for z in first[CONF_ZONES]:
        cg.add(
            var.add_starting_zone(
                cg.StructInitializer(
                    StartingZone,
                    ("name", z[CONF_NAME]),
                    ("probes", cg.ArrayInitializer(*z[CONF_PROBES])),
                    ("min", z[CONF_MIN]),
                    ("max", z[CONF_MAX]),
                    ("schedule", z[CONF_SCHEDULE]),
                    ("heaters", cg.ArrayInitializer(*z[CONF_HEATERS])),
                )
            )
        )
    for job in first[CONF_JOBS]:
        cg.add(var.add_starting_job(job))
    # Ask Home Assistant to confirm each job's action, so a mistyped action or entity is reported.
    if config[CONF_HA_ACTION_STATUS] and "api" in CORE.loaded_integrations:
        cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES")


async def _add_sd_card(var, sd):
    logging = "Self-tests and logging"
    if CONF_PRESENT in sd:
        cg.add(var.set_sd_present_sensor(await entity(binary_sensor.new_binary_sensor, sd, CONF_PRESENT, logging)))
    if CONF_FREE_SPACE in sd:
        cg.add(var.set_sd_free_sensor(await entity(sensor.new_sensor, sd, CONF_FREE_SPACE, logging)))
    if not CORE.is_esp32:
        return
    # Imported here: the esp32 component only loads on ESP32 builds.
    from esphome.components.esp32 import (  # noqa: PLC0415
        include_builtin_idf_component,
        require_fatfs,
        require_vfs_dir,
    )

    for comp in ("fatfs", "sdmmc", "esp_driver_sdmmc", "esp_driver_sdspi", "wear_levelling"):
        include_builtin_idf_component(comp)
    require_fatfs()  # keeps FATFS in, enables long file names
    require_vfs_dir()  # mkdir / opendir / readdir for the log folder
    cg.add_define("VIV_SD")
    cg.add(var.set_sd_pins(sd[CONF_CS_PIN], sd[CONF_CLK_PIN], sd[CONF_MOSI_PIN], sd[CONF_MISO_PIN]))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    # First, before waiting on anything else: viv_control waits for the watcher's test switch.
    link = await _new_watcher_link(config[CONF_WATCHER]) if CONF_WATCHER in config else None
    cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))

    _add_first_boot(var, config)
    for heater in config[CONF_HEATERS]:
        cg.add(var.add_heater(heater[CONF_NAME], await cg.get_variable(heater[CONF_OUTPUT])))
    for relay in config[CONF_RELAYS]:
        cg.add(var.add_relay(relay[CONF_NAME], await cg.get_variable(relay[CONF_SWITCH])))
    for own, found in entity_names.stored().items():
        cg.add(var.set_entity_names(own, found["prefix"], cg.ArrayInitializer(*found["entities"])))
    CORE.add_job(_add_sections, var)
    if CONF_TEST_SCHEDULE in config:
        cg.add(var.set_test_schedule(await cg.get_variable(config[CONF_TEST_SCHEDULE])))
    if link is not None:
        await _add_watcher(var, link, config[CONF_WATCHER])
    if ha_items.CONF_BUILT_LISTS in config:
        await _add_ha_entities(var, config)
    if sd := config.get(CONF_SD_CARD):
        await _add_sd_card(var, sd)
    if config[CONF_WEB_UI] and "web_server_base" in CORE.loaded_integrations:
        cg.add_define("VIV_SCHEDULE_WEB")
        _add_web_assets(var)
        await cg.register_component(cg.new_Pvariable(config[CONF_WEB_ENTRY_ID], var), {})


@coroutine_with_priority(-1000.0)  # last (ESPHome's FINAL), as a number: older ESPHome has no CoroPriority
async def _add_sections(var):
    """Once every component has placed its entities: the page's sections (viv_core.sections())."""
    for name, names in sections():
        cg.add(var.add_section(name, cg.ArrayInitializer(*names)))


async def _new_watcher_link(w):
    cg.add_define("VIV_WATCHER_LINK")  # watcher_link.h: the UART side is built only with a link
    link = cg.new_Pvariable(w[CONF_LINK_ID])
    test = await switch.new_switch(w[CONF_TEST])
    cg.add(test.set_link(link))
    cg.add(link.set_uart(await cg.get_variable(w[CONF_UART_ID])))
    if CONF_RADIO_ID in w:
        cg.add_define("VIV_WATCHER_RADIO")
        cg.add(link.set_radio(await cg.get_variable(w[CONF_RADIO_ID])))
    return link


async def _add_watcher(var, link, w):
    box = cg.nullptr
    if CONF_BOX_CUT_OFF in w:
        box = await cg.get_variable(w[CONF_BOX_CUT_OFF])
        await web_section(box, "Self-tests and logging")  # beside "Independent watcher fitted"
    fitted = await cg.get_variable(w[CONF_FITTED])
    cg.add(var.set_watcher(link, fitted, await cg.get_variable(w[CONF_MARGIN]), box))


async def _add_ha_entities(var, config):
    """The entities made from the controller's lists, each bound to its zone's or job's id."""
    cg.add(var.set_built_lists(config[ha_items.CONF_BUILT_LISTS]))
    for z in config[ha_items.CONF_HA_ZONES]:
        made = [await sensor.new_sensor(z[k]) for k in ("temperature", "humidity", "target")]
        fault = await binary_sensor.new_binary_sensor(z["probe_fault"])
        for e in [*made, fault]:
            await web_section(e, "Zone entities")
        fields = [("id", z[ha_items.CONF_ITEM]), *zip(("temperature", "humidity", "target"), made, strict=True)]
        cg.add(var.add_ha_zone(cg.StructInitializer(HaZoneEntities, *fields, ("probe_fault", fault))))
    for p in config[ha_items.CONF_HA_PROBES]:
        made = [await sensor.new_sensor(p[k]) for k in ("temperature", "humidity")]
        for e in made:
            await web_section(e, "Zone entities")
        fields = [("address", p[ha_items.CONF_ITEM]), *zip(("temperature", "humidity"), made, strict=True)]
        cg.add(var.add_ha_probe(cg.StructInitializer(HaProbeEntities, *fields)))
    for j in config[ha_items.CONF_HA_JOBS]:
        job = j[ha_items.CONF_ITEM]
        running = await binary_sensor.new_binary_sensor(j["running"])
        status = await text_sensor.new_text_sensor(j["status"])
        enabled = await switch.new_switch(j["enabled"])
        run_now = await button.new_button(j["run_now"])
        for e in (running, status, enabled, run_now):
            await web_section(e, "Job entities")
        cg.add(enabled.set_parent(var, job))
        cg.add(run_now.set_parent(var, job))
        fields = [("running", running), ("status", status), ("enabled", enabled), ("run_now", run_now)]
        cg.add(var.add_ha_job(cg.StructInitializer(HaJobEntities, ("id", job), *fields)))


WEB_DIR = Path(__file__).parent / "web"
# Served from web/. The font is Atkinson Hyperlegible Next (SIL Open Font License, the licence
# text is web/OFL-atkinson-hyperlegible-next.txt).
# The icons are Lucide's (ISC, web/ISC-lucide.txt), in one file.
CONTENT_TYPES = {
    ".html": "text/html",
    ".css": "text/css",
    ".js": "text/javascript",
    ".svg": "image/svg+xml",
    ".woff2": "font/woff2",
}


def _add_web_assets(var):
    """Compresses web/ into flash: index.html at /, everything else at /ui/<name>."""
    for f in sorted(p for p in WEB_DIR.iterdir() if p.suffix in CONTENT_TYPES):
        data = gzip.compress(f.read_bytes(), mtime=0)
        array = cg.shared_progmem_array("viv_web_asset", cg.uint8, cg.ArrayInitializer(*data))
        path = "/" if f.name == "index.html" else f"/ui/{f.name}"
        cg.add(var.add_web_asset(path, CONTENT_TYPES[f.suffix], array, len(data)))
