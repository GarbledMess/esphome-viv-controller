"""Vivarium schedules, jobs, 24 h history, SD logging, event log and the controller's web page (web/)."""

import gzip
from pathlib import Path

import esphome.codegen as cg
from esphome.components import binary_sensor, button, number, sensor, switch, text, text_sensor, time
from esphome.components.viv_core import entity, ref
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NAME, CONF_TEMPERATURE, CONF_TIME_ID
from esphome.core import CORE

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["time"]
AUTO_LOAD = ["viv_core", "sensor", "number", "text_sensor", "binary_sensor", "switch", "text", "json", "button"]

CONF_ZONES = "zones"
CONF_HEATERS = "heaters"
CONF_TARGET = "target"
CONF_MIN = "min"
CONF_MAX = "max"
CONF_OUTPUT = "output"
CONF_SCHEDULE_TEXT = "schedule_text"
CONF_DEFAULT_SCHEDULE = "default_schedule"
CONF_WEB_UI = "web_ui"
CONF_HUMIDITY = "humidity"
CONF_RELAYS = "relays"
CONF_SWITCH = "switch"
CONF_SD_CARD = "sd_card"
CONF_RUN_NOW = "run_now"
CONF_JOBS = "jobs"
CONF_DEFINITION = "definition"
CONF_ENABLED = "enabled"
CONF_RUNNING = "running"
CONF_STATUS = "status"
CONF_HA_ACTION_STATUS = "ha_action_status"
CONF_TEST_SCHEDULE = "test_schedule"


CONF_CS_PIN = "cs_pin"
CONF_CLK_PIN = "clk_pin"
CONF_MOSI_PIN = "mosi_pin"
CONF_MISO_PIN = "miso_pin"
CONF_PRESENT = "present"
CONF_FREE_SPACE = "free_space"

viv_schedule_ns = cg.esphome_ns.namespace("viv_schedule")
VivSchedule = viv_schedule_ns.class_("VivSchedule", cg.PollingComponent)
RunJobButton = viv_schedule_ns.class_("RunJobButton", button.Button)
WebEntry = viv_schedule_ns.class_("WebEntry", cg.Component)
CONF_WEB_ENTRY_ID = "web_entry_id"

ZONE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.string,
        cv.Required(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_HUMIDITY): cv.use_id(sensor.Sensor),
        cv.Required(CONF_TARGET): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_MIN): cv.use_id(number.Number),
        cv.Optional(CONF_MAX): cv.use_id(number.Number),
        cv.Optional(CONF_SCHEDULE_TEXT): text_sensor.text_sensor_schema(icon="mdi:calendar-clock"),
        cv.Optional(CONF_DEFAULT_SCHEDULE): cv.string,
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

JOB_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_DEFINITION): cv.use_id(text.Text),
        cv.Optional(CONF_ENABLED): cv.use_id(switch.Switch),
        cv.Optional(CONF_RUNNING): binary_sensor.binary_sensor_schema(icon="mdi:play-circle-outline"),
        cv.Optional(CONF_STATUS): text_sensor.text_sensor_schema(
            icon="mdi:information-outline", entity_category="diagnostic"
        ),
        cv.Optional(CONF_RUN_NOW): button.button_schema(RunJobButton, icon="mdi:play"),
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

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VivSchedule),
        # Serves the page at / (registered before web_server's own handler for /).
        cv.GenerateID(CONF_WEB_ENTRY_ID): cv.declare_id(WebEntry),
        cv.Required(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Required(CONF_ZONES): cv.All(cv.ensure_list(ZONE_SCHEMA), cv.Length(min=1)),
        cv.Optional(CONF_HEATERS, default=[]): cv.ensure_list(HEATER_SCHEMA),
        cv.Optional(CONF_RELAYS, default=[]): cv.ensure_list(RELAY_SCHEMA),
        cv.Optional(CONF_SD_CARD): SD_SCHEMA,
        # Jobs: aux relays or Home Assistant actions, on a schedule or a condition (jobs.h).
        cv.Optional(CONF_JOBS, default=[]): cv.ensure_list(JOB_SCHEMA),
        # Ask Home Assistant to confirm each action, so a mistyped action or entity is reported.
        cv.Optional(CONF_HA_ACTION_STATUS, default=True): cv.boolean,
        cv.Optional(CONF_WEB_UI, default=True): cv.boolean,
        # "Self-test schedule" (cron text), shown and set from the page's picker.
        cv.Optional(CONF_TEST_SCHEDULE): cv.use_id(text.Text),
    }
).extend(cv.polling_component_schema("60s"))


async def _add_zones(var, zones):
    for i, zone in enumerate(zones):
        txt = await entity(text_sensor.new_text_sensor, zone, CONF_SCHEDULE_TEXT, "Zone", i + 1)
        cg.add(
            var.add_zone(
                zone[CONF_NAME],
                await cg.get_variable(zone[CONF_TEMPERATURE]),
                await cg.get_variable(zone[CONF_TARGET]),
                await ref(zone, CONF_MIN),
                await ref(zone, CONF_MAX),
                txt,
            )
        )
        if CONF_DEFAULT_SCHEDULE in zone:
            cg.add(var.set_default_schedule(i, zone[CONF_DEFAULT_SCHEDULE]))
        if CONF_HUMIDITY in zone:
            cg.add(var.set_zone_humidity(i, await ref(zone, CONF_HUMIDITY, "Zone", i + 1)))


async def _add_jobs(var, config):
    for i, job in enumerate(config[CONF_JOBS]):
        # One line per job on the page: enabled, running, status, run now, then the definition.
        enabled = await ref(job, CONF_ENABLED, "Jobs")
        running = await entity(binary_sensor.new_binary_sensor, job, CONF_RUNNING, "Jobs")
        status = await entity(text_sensor.new_text_sensor, job, CONF_STATUS, "Jobs")
        if CONF_RUN_NOW in job:
            b = await entity(button.new_button, job, CONF_RUN_NOW, "Jobs")
            cg.add(b.set_parent(var, i))
        definition = await ref(job, CONF_DEFINITION, "Jobs")
        cg.add(var.add_job(definition, enabled, running, status))
    if config[CONF_JOBS] and config[CONF_HA_ACTION_STATUS] and "api" in CORE.loaded_integrations:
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
    cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))

    await _add_zones(var, config[CONF_ZONES])
    for heater in config[CONF_HEATERS]:
        cg.add(var.add_heater(heater[CONF_NAME], await cg.get_variable(heater[CONF_OUTPUT])))
    for relay in config[CONF_RELAYS]:
        cg.add(var.add_relay(relay[CONF_NAME], await cg.get_variable(relay[CONF_SWITCH])))
    await _add_jobs(var, config)
    if CONF_TEST_SCHEDULE in config:
        cg.add(var.set_test_schedule(await cg.get_variable(config[CONF_TEST_SCHEDULE])))
    if sd := config.get(CONF_SD_CARD):
        await _add_sd_card(var, sd)
    if config[CONF_WEB_UI] and "web_server_base" in CORE.loaded_integrations:
        cg.add_define("VIV_SCHEDULE_WEB")
        _add_web_assets(var)
        await cg.register_component(cg.new_Pvariable(config[CONF_WEB_ENTRY_ID], var), {})


WEB_DIR = Path(__file__).parent / "web"
# Served from web/. The font is Atkinson Hyperlegible Next (SIL Open Font License, the licence
# text is web/OFL-atkinson-hyperlegible-next.txt).
CONTENT_TYPES = {".html": "text/html", ".css": "text/css", ".js": "text/javascript", ".woff2": "font/woff2"}


def _add_web_assets(var):
    """Compresses web/ into flash: index.html at /, everything else at /ui/<name>."""
    for f in sorted(p for p in WEB_DIR.iterdir() if p.suffix in CONTENT_TYPES):
        data = gzip.compress(f.read_bytes(), mtime=0)
        array = cg.shared_progmem_array("viv_web_asset", cg.uint8, cg.ArrayInitializer(*data))
        path = "/" if f.name == "index.html" else f"/ui/{f.name}"
        cg.add(var.add_web_asset(path, CONTENT_TYPES[f.suffix], array, len(data)))
