"""Reptile thermostat schedule engine, history buffer and self-hosted web UI."""

import esphome.codegen as cg
from esphome.components import binary_sensor, number, sensor, switch, text, text_sensor, time
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NAME, CONF_TEMPERATURE, CONF_TIME_ID
from esphome.core import CORE

CODEOWNERS = ["@jack"]
DEPENDENCIES = ["time"]
AUTO_LOAD = ["sensor", "number", "text_sensor", "binary_sensor", "switch", "text"]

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
CONF_ZERO_CROSS_PIN = "zero_cross_pin"
CONF_ZERO_CROSS_RATE = "zero_cross_rate"
CONF_JOBS = "jobs"
CONF_DEFINITION = "definition"
CONF_ENABLED = "enabled"
CONF_RUNNING = "running"
CONF_STATUS = "status"
CONF_HA_ACTION_STATUS = "ha_action_status"


def _gpio_number(value):
    """Accept 4, "4" or "GPIO4"."""
    v = str(value).strip().upper()
    if v.startswith("GPIO"):
        v = v[4:]
    return cv.int_range(min=0, max=48)(cv.int_(v))
CONF_CS_PIN = "cs_pin"
CONF_CLK_PIN = "clk_pin"
CONF_MOSI_PIN = "mosi_pin"
CONF_MISO_PIN = "miso_pin"
CONF_PRESENT = "present"
CONF_FREE_SPACE = "free_space"

reptile_schedule_ns = cg.esphome_ns.namespace("reptile_schedule")
ReptileSchedule = reptile_schedule_ns.class_("ReptileSchedule", cg.PollingComponent)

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
        cv.Optional(CONF_PRESENT): binary_sensor.binary_sensor_schema(
            device_class="connectivity", icon="mdi:sd"
        ),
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
        # Dimmer zero-cross pin, also used by ac_dimmer: counted in the hardware pulse counter
        # without touching its interrupt, to check mains reaches the dimmer (relay self-tests).
        cv.Optional(CONF_ZERO_CROSS_PIN): _gpio_number,
        cv.Optional(CONF_ZERO_CROSS_RATE): sensor.sensor_schema(
            unit_of_measurement="Hz", accuracy_decimals=0, icon="mdi:sine-wave", entity_category="diagnostic"
        ),
    }
).extend(cv.polling_component_schema("60s"))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    rtc = await cg.get_variable(config[CONF_TIME_ID])
    cg.add(var.set_time(rtc))

    for i, zone in enumerate(config[CONF_ZONES]):
        temp = await cg.get_variable(zone[CONF_TEMPERATURE])
        target = await cg.get_variable(zone[CONF_TARGET])
        mn = await cg.get_variable(zone[CONF_MIN]) if CONF_MIN in zone else cg.nullptr
        mx = await cg.get_variable(zone[CONF_MAX]) if CONF_MAX in zone else cg.nullptr
        txt = cg.nullptr
        if CONF_SCHEDULE_TEXT in zone:
            txt = await text_sensor.new_text_sensor(zone[CONF_SCHEDULE_TEXT])
        cg.add(var.add_zone(zone[CONF_NAME], temp, target, mn, mx, txt))
        if CONF_DEFAULT_SCHEDULE in zone:
            cg.add(var.set_default_schedule(i, zone[CONF_DEFAULT_SCHEDULE]))
        if CONF_HUMIDITY in zone:
            hum = await cg.get_variable(zone[CONF_HUMIDITY])
            cg.add(var.set_zone_humidity(i, hum))

    for heater in config[CONF_HEATERS]:
        out = await cg.get_variable(heater[CONF_OUTPUT])
        cg.add(var.add_heater(heater[CONF_NAME], out))

    for relay in config[CONF_RELAYS]:
        sw = await cg.get_variable(relay[CONF_SWITCH])
        cg.add(var.add_relay(relay[CONF_NAME], sw))

    for job in config[CONF_JOBS]:
        d = await cg.get_variable(job[CONF_DEFINITION])
        en = await cg.get_variable(job[CONF_ENABLED]) if CONF_ENABLED in job else cg.nullptr
        run = await binary_sensor.new_binary_sensor(job[CONF_RUNNING]) if CONF_RUNNING in job else cg.nullptr
        st = await text_sensor.new_text_sensor(job[CONF_STATUS]) if CONF_STATUS in job else cg.nullptr
        cg.add(var.add_job(d, en, run, st))
    if config[CONF_JOBS] and config[CONF_HA_ACTION_STATUS] and "api" in CORE.loaded_integrations:
        cg.add_define("USE_API_HOMEASSISTANT_ACTION_RESPONSES")

    if sd := config.get(CONF_SD_CARD):
        if CONF_PRESENT in sd:
            b = await binary_sensor.new_binary_sensor(sd[CONF_PRESENT])
            cg.add(var.set_sd_present_sensor(b))
        if CONF_FREE_SPACE in sd:
            s = await sensor.new_sensor(sd[CONF_FREE_SPACE])
            cg.add(var.set_sd_free_sensor(s))
        if CORE.is_esp32:
            from esphome.components.esp32 import (
                include_builtin_idf_component,
                require_fatfs,
                require_vfs_dir,
            )

            for comp in ("fatfs", "sdmmc", "esp_driver_sdmmc", "esp_driver_sdspi", "wear_levelling"):
                include_builtin_idf_component(comp)
            require_fatfs()  # keeps FATFS in, enables long file names
            require_vfs_dir()  # mkdir / opendir / readdir for the log folder
            cg.add_define("REPTILE_SD")
            cg.add(
                var.set_sd_pins(sd[CONF_CS_PIN], sd[CONF_CLK_PIN], sd[CONF_MOSI_PIN], sd[CONF_MISO_PIN])
            )

    if CONF_ZERO_CROSS_PIN in config and CORE.is_esp32:
        from esphome.components.esp32 import include_builtin_idf_component

        include_builtin_idf_component("esp_driver_pcnt")
        cg.add_define("REPTILE_ZC")
        cg.add(var.set_zero_cross_pin(config[CONF_ZERO_CROSS_PIN]))
        if CONF_ZERO_CROSS_RATE in config:
            s = await sensor.new_sensor(config[CONF_ZERO_CROSS_RATE])
            cg.add(var.set_zero_cross_sensor(s))

    if config[CONF_WEB_UI] and "web_server_base" in CORE.loaded_integrations:
        cg.add_define("REPTILE_SCHEDULE_WEB")
