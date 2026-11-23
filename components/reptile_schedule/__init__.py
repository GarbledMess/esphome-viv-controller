"""Reptile thermostat schedule engine, history buffer, jobs and self-hosted web UI."""

import gzip
from pathlib import Path

import esphome.codegen as cg
from esphome.components import binary_sensor, button, number, sensor, switch, text, text_sensor, time
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NAME, CONF_TEMPERATURE, CONF_TIME_ID
from esphome.core import CORE

CODEOWNERS = ["@jack"]
DEPENDENCIES = ["time"]
AUTO_LOAD = ["sensor", "number", "text_sensor", "binary_sensor", "switch", "text", "json", "button"]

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


CONF_CS_PIN = "cs_pin"
CONF_CLK_PIN = "clk_pin"
CONF_MOSI_PIN = "mosi_pin"
CONF_MISO_PIN = "miso_pin"
CONF_PRESENT = "present"
CONF_FREE_SPACE = "free_space"

reptile_schedule_ns = cg.esphome_ns.namespace("reptile_schedule")
ReptileSchedule = reptile_schedule_ns.class_("ReptileSchedule", cg.PollingComponent)
RunJobButton = reptile_schedule_ns.class_("RunJobButton", button.Button)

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
        cv.GenerateID(): cv.declare_id(ReptileSchedule),
        cv.Required(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Required(CONF_ZONES): cv.All(cv.ensure_list(ZONE_SCHEMA), cv.Length(min=1, max=4)),
        cv.Optional(CONF_HEATERS, default=[]): cv.All(cv.ensure_list(HEATER_SCHEMA), cv.Length(max=8)),
        cv.Optional(CONF_RELAYS, default=[]): cv.All(cv.ensure_list(RELAY_SCHEMA), cv.Length(max=8)),
        cv.Optional(CONF_SD_CARD): SD_SCHEMA,
        # Jobs: aux relays or Home Assistant actions, on a schedule or a condition (jobs.h).
        cv.Optional(CONF_JOBS, default=[]): cv.All(cv.ensure_list(JOB_SCHEMA), cv.Length(max=16)),
        # Ask Home Assistant to confirm each action, so a mistyped action or entity is reported.
        cv.Optional(CONF_HA_ACTION_STATUS, default=True): cv.boolean,
        cv.Optional(CONF_WEB_UI, default=True): cv.boolean,
    }
).extend(cv.polling_component_schema("60s"))


async def _maybe(new, conf, key):
    return await new(conf[key]) if key in conf else cg.nullptr


async def _var(conf, key):
    return await cg.get_variable(conf[key]) if key in conf else cg.nullptr


async def _add_zones(var, zones):
    for i, zone in enumerate(zones):
        txt = await _maybe(text_sensor.new_text_sensor, zone, CONF_SCHEDULE_TEXT)
        cg.add(
            var.add_zone(
                zone[CONF_NAME],
                await cg.get_variable(zone[CONF_TEMPERATURE]),
                await cg.get_variable(zone[CONF_TARGET]),
                await _var(zone, CONF_MIN),
                await _var(zone, CONF_MAX),
                txt,
            )
        )
        if CONF_DEFAULT_SCHEDULE in zone:
            cg.add(var.set_default_schedule(i, zone[CONF_DEFAULT_SCHEDULE]))
        if CONF_HUMIDITY in zone:
            cg.add(var.set_zone_humidity(i, await cg.get_variable(zone[CONF_HUMIDITY])))


async def _add_jobs(var, config):
    for i, job in enumerate(config[CONF_JOBS]):
        cg.add(
            var.add_job(
                await cg.get_variable(job[CONF_DEFINITION]),
                await _var(job, CONF_ENABLED),
                await _maybe(binary_sensor.new_binary_sensor, job, CONF_RUNNING),
                await _maybe(text_sensor.new_text_sensor, job, CONF_STATUS),
            )
        )
        if CONF_RUN_NOW in job:
            b = await button.new_button(job[CONF_RUN_NOW])
            cg.add(b.set_parent(var, i))
    if config[CONF_JOBS] and config[CONF_HA_ACTION_STATUS] and "api" in CORE.loaded_integrations:
        cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES")


async def _add_sd_card(var, sd):
    if CONF_PRESENT in sd:
        cg.add(var.set_sd_present_sensor(await binary_sensor.new_binary_sensor(sd[CONF_PRESENT])))
    if CONF_FREE_SPACE in sd:
        cg.add(var.set_sd_free_sensor(await sensor.new_sensor(sd[CONF_FREE_SPACE])))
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
    cg.add_define("REPTILE_SD")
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
    if sd := config.get(CONF_SD_CARD):
        await _add_sd_card(var, sd)
    if config[CONF_WEB_UI] and "web_server_base" in CORE.loaded_integrations:
        cg.add_define("REPTILE_SCHEDULE_WEB")
        _add_web_assets()


WEB_DIR = Path(__file__).parent / "web"
CONTENT_TYPES = {".html": "text/html", ".css": "text/css", ".js": "text/javascript"}


def _add_web_assets():
    """Compresses web/ into flash: index.html at /schedule, everything else at /schedule/<name>."""
    entries = []
    for i, f in enumerate(sorted(p for p in WEB_DIR.iterdir() if p.suffix in CONTENT_TYPES)):
        data = gzip.compress(f.read_bytes(), mtime=0)
        name = f"REPTILE_WEB_ASSET_{i}"
        cg.extern_progmem_array(name, cg.uint8, cg.ArrayInitializer(*data))
        path = "/schedule" if f.name == "index.html" else f"/schedule/{f.name}"
        entries.append(f'{{"{path}", "{CONTENT_TYPES[f.suffix]}", {name}, {len(data)}}}')
    ns = "esphome::reptile_schedule"
    cg.add_global(cg.RawStatement(f"const {ns}::WebAsset {ns}::WEB_ASSETS[] = {{{', '.join(entries)}}};"))
    cg.add_global(cg.RawStatement(f"const size_t {ns}::WEB_ASSET_COUNT = {len(entries)};"))
