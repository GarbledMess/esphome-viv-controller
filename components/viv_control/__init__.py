"""Vivarium controller: heaters regulated on linked zones, safety (SCRAM), self-tests.

All the control logic is plain C++ in components/viv_core (controller.cpp and the modules it
uses); this component wires the YAML entities to it and creates the entities it publishes.
"""

import esphome.codegen as cg
from esphome.components import (
    binary_sensor,
    button,
    climate,
    number,
    output,
    rtttl,
    select,
    sensor,
    switch,
    text_sensor,
    time,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MODE, CONF_OUTPUT, CONF_TEMPERATURE, CONF_TIME_ID
from esphome.core import CORE

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["viv_schedule"]
AUTO_LOAD = ["viv_core", "binary_sensor", "button", "sensor", "text_sensor", "output"]

viv_ns = cg.esphome_ns.namespace("viv_control")
VivControl = viv_ns.class_("VivControl", cg.Component)
DemandOutput = viv_ns.class_("DemandOutput", output.FloatOutput)
VivButton = viv_ns.class_("VivButton", button.Button)
ButtonKind = VivButton.enum("Kind")
ZoneEntities = viv_ns.struct("ZoneEntities")
HeaterEntities = viv_ns.struct("HeaterEntities")
AuxEntities = viv_ns.struct("AuxEntities")
Timing = cg.esphome_ns.namespace("viv_core").struct("Timing")
VivSchedule = cg.esphome_ns.namespace("viv_schedule").class_("VivSchedule")
PIDClimate = cg.esphome_ns.namespace("pid").class_("PIDClimate", climate.Climate)

CONF_MIN = "min"
CONF_MAX = "max"
CONF_SCHEDULE_ID = "schedule_id"
CONF_NETWORK_TIME_ID = "network_time_id"
CONF_ZONES = "zones"
CONF_HEATERS = "heaters"
CONF_AUX = "aux"
CONF_TARGET = "target"
CONF_PROBE_FAULT = "probe_fault"
CONF_BELOW_MIN = "below_min"
CONF_AT_MAX = "at_max"
CONF_PID = "pid"
CONF_DIMMER = "dimmer"
CONF_REGULATE = "regulate"
CONF_MANUAL = "manual"
CONF_KP = "kp"
CONF_KI = "ki"
CONF_KD = "kd"
CONF_LINKS = "links"
CONF_DEMAND = "demand"
CONF_REGULATED = "regulated_temperature"
CONF_TUNING = "tuning"
CONF_LAMP_FAULT = "lamp_fault"
CONF_CANT_REACH = "cant_reach_target"
CONF_NO_ZONE = "no_zone_linked"
CONF_RETUNE = "retune"
CONF_RELAY = "relay"
CONF_STATE = "state"
CONF_SCRAM = "scram"
CONF_MARGIN = "margin"
CONF_AUTO_TUNE = "auto_tune"
CONF_LOST_PROBE = "lost_probe"
CONF_WATCHER = "watcher"
CONF_FITTED = "fitted"
CONF_OK = "ok"
CONF_TEST = "test"
CONF_BUZZER = "buzzer"
CONF_RTTTL = "rtttl"
CONF_VOLUME = "volume"
CONF_SILENCE = "silence"
CONF_ZERO_CROSS_PIN = "zero_cross_pin"
CONF_ZERO_CROSS_RATE = "zero_cross_rate"
CONF_STATUS = "status"
CONF_TRIPPED = "tripped"
CONF_HEATER_POWER = "heater_power"
CONF_RELAY_FAULT = "relay_fault"
CONF_CLOCK_BATTERY = "clock_battery_fault"
CONF_CLOCK_NOT_SET = "clock_not_set"
CONF_ANY_ALARM = "any_alarm"
CONF_SELF_TEST = "self_test"
CONF_ALARMS = "alarms"
CONF_REASON = "reason"
CONF_RESET = "reset"
CONF_TEST_TRIP = "test_trip"
CONF_RUN_SELF_TEST = "run_self_test"
CONF_TIMING = "timing"

# YAML key -> Timing field. Milliseconds, except retune_days.
TIMING_FIELDS = [
    "probe_fresh",
    "probe_lost_trip",
    "probe_stuck",
    "alarm_boot_grace",
    "boot_close_delay",
    "relay_settle",
    "relay_judge",
    "relay_boot_judge",
    "watcher_grace",
    "proof_outputs_off",
    "proof_relay_open",
    "proof_relay_closed",
    "proof_watcher_open",
    "proof_watcher_back",
    "runaway",
    "lamp_settle",
    "lamp_watch",
    "lamp_off",
    "lamp_retry",
    "tune_hold",
    "tune_max",
    "buzz_scram",
    "buzz_alarm",
]


def _gpio_number(value):
    """Accept 4, "4" or "GPIO4"."""
    v = str(value).strip().upper()
    v = v.removeprefix("GPIO")
    return cv.int_range(min=0, max=48)(cv.int_(v))


def _problem():
    return binary_sensor.binary_sensor_schema(device_class="problem")


def _button(icon, category=None):
    if category is None:
        return button.button_schema(VivButton, icon=icon)
    return button.button_schema(VivButton, icon=icon, entity_category=category)


ZONE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
        cv.Required(CONF_MIN): cv.use_id(number.Number),
        cv.Required(CONF_MAX): cv.use_id(number.Number),
        cv.Optional(CONF_TARGET): sensor.sensor_schema(
            unit_of_measurement="°C", device_class="temperature", accuracy_decimals=1
        ),
        cv.Optional(CONF_PROBE_FAULT): _problem(),
        cv.Optional(CONF_BELOW_MIN): binary_sensor.binary_sensor_schema(device_class="cold"),
        cv.Optional(CONF_AT_MAX): binary_sensor.binary_sensor_schema(device_class="heat"),
    }
)

HEATER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_PID): cv.use_id(PIDClimate),
        cv.Required(CONF_DIMMER): cv.use_id(output.FloatOutput),
        cv.Required(CONF_MODE): cv.use_id(select.Select),
        cv.Required(CONF_REGULATE): cv.use_id(select.Select),
        cv.Optional(CONF_MANUAL): cv.use_id(number.Number),
        cv.Optional(CONF_KP): cv.use_id(number.Number),
        cv.Optional(CONF_KI): cv.use_id(number.Number),
        cv.Optional(CONF_KD): cv.use_id(number.Number),
        cv.Required(CONF_LINKS): cv.ensure_list(cv.use_id(switch.Switch)),
        # The PID's input sensor and output: the PID climate refers to these ids.
        cv.Required(CONF_REGULATED): sensor.sensor_schema(
            unit_of_measurement="°C", device_class="temperature", accuracy_decimals=1
        ),
        cv.Required(CONF_DEMAND): cv.declare_id(DemandOutput),
        cv.Optional(CONF_OUTPUT): sensor.sensor_schema(
            unit_of_measurement="%", accuracy_decimals=0, state_class="measurement"
        ),
        cv.Optional(CONF_TUNING): binary_sensor.binary_sensor_schema(icon="mdi:tune-variant"),
        cv.Optional(CONF_LAMP_FAULT): _problem(),
        cv.Optional(CONF_CANT_REACH): _problem(),
        cv.Optional(CONF_NO_ZONE): _problem(),
        cv.Optional(CONF_RETUNE): _button("mdi:tune-variant", "config"),
    }
)

AUX_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_RELAY): cv.use_id(switch.Switch),
        cv.Required(CONF_MODE): cv.use_id(select.Select),
        cv.Optional(CONF_STATE): binary_sensor.binary_sensor_schema(device_class="power"),
    }
)

SCRAM_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_RELAY): cv.use_id(switch.Switch),
        cv.Required(CONF_MARGIN): cv.use_id(number.Number),
        # Options in LostProbeAction order (viv_core/types.h): SCRAM, stepped, its own heaters only.
        cv.Optional(CONF_LOST_PROBE): cv.use_id(select.Select),
        cv.Optional(CONF_TRIPPED): _problem(),
        cv.Optional(CONF_HEATER_POWER): binary_sensor.binary_sensor_schema(device_class="power"),
        cv.Optional(CONF_REASON): text_sensor.text_sensor_schema(icon="mdi:alert-octagon"),
        cv.Optional(CONF_RESET): _button("mdi:restart-alert"),
        cv.Optional(CONF_TEST_TRIP): _button("mdi:alert-octagon"),
    }
)

WATCHER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_FITTED): cv.use_id(switch.Switch),
        cv.Required(CONF_OK): cv.use_id(binary_sensor.BinarySensor),
        cv.Required(CONF_TEST): cv.use_id(switch.Switch),
    }
)

BUZZER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_RTTTL): cv.use_id(rtttl.Rtttl),
        cv.Required(CONF_MODE): cv.use_id(select.Select),
        cv.Optional(CONF_VOLUME): cv.use_id(number.Number),
        cv.Optional(CONF_SILENCE): _button("mdi:volume-off"),
        cv.Optional(CONF_TEST): _button("mdi:bullhorn-outline", "config"),
    }
)

STATUS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_RELAY_FAULT): _problem(),
        cv.Optional(CONF_CLOCK_BATTERY): _problem(),
        cv.Optional(CONF_CLOCK_NOT_SET): _problem(),
        cv.Optional(CONF_ANY_ALARM): _problem(),
        cv.Optional(CONF_SELF_TEST): text_sensor.text_sensor_schema(icon="mdi:clipboard-check-outline"),
        cv.Optional(CONF_ALARMS): text_sensor.text_sensor_schema(icon="mdi:alert-outline"),
        cv.Optional(CONF_RUN_SELF_TEST): _button("mdi:clipboard-check-outline", "diagnostic"),
    }
)

TIMING_SCHEMA = cv.Schema(
    {cv.Optional(k): cv.positive_time_period_milliseconds for k in TIMING_FIELDS}
    | {cv.Optional("retune_days"): cv.int_range(min=1, max=3650)}
)


def _links_match_zones(config):
    n = len(config[CONF_ZONES])
    for i, h in enumerate(config[CONF_HEATERS]):
        if len(h[CONF_LINKS]) != n:
            raise cv.Invalid(f"heater {i + 1}: needs one link switch per zone ({n}), has {len(h[CONF_LINKS])}")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(VivControl),
            cv.Required(CONF_SCHEDULE_ID): cv.use_id(VivSchedule),
            cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_NETWORK_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Required(CONF_ZONES): cv.All(cv.ensure_list(ZONE_SCHEMA), cv.Length(min=1, max=8)),
            cv.Required(CONF_HEATERS): cv.All(cv.ensure_list(HEATER_SCHEMA), cv.Length(min=1, max=8)),
            cv.Optional(CONF_AUX, default=[]): cv.All(cv.ensure_list(AUX_SCHEMA), cv.Length(max=8)),
            cv.Required(CONF_SCRAM): SCRAM_SCHEMA,
            cv.Optional(CONF_AUTO_TUNE): cv.use_id(switch.Switch),
            cv.Optional(CONF_WATCHER): WATCHER_SCHEMA,
            cv.Optional(CONF_BUZZER): BUZZER_SCHEMA,
            cv.Optional(CONF_STATUS, default={}): STATUS_SCHEMA,
            # Dimmer zero-cross pin, also used by ac_dimmer: counted in the hardware pulse counter
            # without touching its interrupt, to check mains reaches the dimmer (relay self-tests).
            cv.Optional(CONF_ZERO_CROSS_PIN): _gpio_number,
            cv.Optional(CONF_ZERO_CROSS_RATE): sensor.sensor_schema(
                unit_of_measurement="Hz",
                accuracy_decimals=0,
                icon="mdi:sine-wave",
                entity_category="diagnostic",
            ),
            # Shorter delays for tests. Leave out on a real controller.
            cv.Optional(CONF_TIMING): TIMING_SCHEMA,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _links_match_zones,
)


async def _maybe(new, conf, key):
    return await new(conf[key]) if key in conf else cg.nullptr


async def _new_button(parent, conf, kind, index=0):
    b = await button.new_button(conf)
    cg.add(b.set_parent(parent, kind, index))


async def _var(conf, key):
    return await cg.get_variable(conf[key]) if key in conf else cg.nullptr


async def _add_zones(var, zones):
    for z in zones:
        cg.add(
            var.add_zone(
                cg.StructInitializer(
                    ZoneEntities,
                    ("temperature", await cg.get_variable(z[CONF_TEMPERATURE])),
                    ("min", await cg.get_variable(z[CONF_MIN])),
                    ("max", await cg.get_variable(z[CONF_MAX])),
                    ("target", await _maybe(sensor.new_sensor, z, CONF_TARGET)),
                    ("probe_fault", await _maybe(binary_sensor.new_binary_sensor, z, CONF_PROBE_FAULT)),
                    ("below_min", await _maybe(binary_sensor.new_binary_sensor, z, CONF_BELOW_MIN)),
                    ("at_max", await _maybe(binary_sensor.new_binary_sensor, z, CONF_AT_MAX)),
                )
            )
        )


async def _add_heaters(var, heaters):
    for i, h in enumerate(heaters):
        # Created before waiting on the PID, which needs both of them.
        regulated = await sensor.new_sensor(h[CONF_REGULATED])
        demand = cg.new_Pvariable(h[CONF_DEMAND])
        cg.add(demand.set_parent(var, i))
        links = [await cg.get_variable(s) for s in h[CONF_LINKS]]
        cg.add(
            var.add_heater(
                cg.StructInitializer(
                    HeaterEntities,
                    ("pid", await cg.get_variable(h[CONF_PID])),
                    ("dimmer", await cg.get_variable(h[CONF_DIMMER])),
                    ("mode", await cg.get_variable(h[CONF_MODE])),
                    ("regulate", await cg.get_variable(h[CONF_REGULATE])),
                    ("manual", await _var(h, CONF_MANUAL)),
                    ("kp", await _var(h, CONF_KP)),
                    ("ki", await _var(h, CONF_KI)),
                    ("kd", await _var(h, CONF_KD)),
                    ("links", cg.ArrayInitializer(*links)),
                    ("regulated", regulated),
                    ("output", await _maybe(sensor.new_sensor, h, CONF_OUTPUT)),
                    ("tuning", await _maybe(binary_sensor.new_binary_sensor, h, CONF_TUNING)),
                    ("lamp_fault", await _maybe(binary_sensor.new_binary_sensor, h, CONF_LAMP_FAULT)),
                    ("cant_reach", await _maybe(binary_sensor.new_binary_sensor, h, CONF_CANT_REACH)),
                    ("no_zone", await _maybe(binary_sensor.new_binary_sensor, h, CONF_NO_ZONE)),
                )
            )
        )
        if CONF_RETUNE in h:
            await _new_button(var, h[CONF_RETUNE], ButtonKind.RETUNE, i)


async def _add_aux(var, aux):
    for a in aux:
        cg.add(
            var.add_aux(
                cg.StructInitializer(
                    AuxEntities,
                    ("relay", await cg.get_variable(a[CONF_RELAY])),
                    ("mode", await cg.get_variable(a[CONF_MODE])),
                    ("state", await _maybe(binary_sensor.new_binary_sensor, a, CONF_STATE)),
                )
            )
        )


async def _add_safety(var, config):
    scram = config[CONF_SCRAM]
    cg.add(var.set_scram_relay(await cg.get_variable(scram[CONF_RELAY])))
    cg.add(var.set_scram_margin(await cg.get_variable(scram[CONF_MARGIN])))
    if CONF_LOST_PROBE in scram:
        cg.add(var.set_lost_probe(await cg.get_variable(scram[CONF_LOST_PROBE])))
    for key, kind in ((CONF_RESET, ButtonKind.SCRAM_RESET), (CONF_TEST_TRIP, ButtonKind.SCRAM_TEST)):
        if key in scram:
            await _new_button(var, scram[key], kind)
    if w := config.get(CONF_WATCHER):
        cg.add(var.set_watcher(await _var(w, CONF_FITTED), await _var(w, CONF_OK), await _var(w, CONF_TEST)))

    st = config[CONF_STATUS]
    cg.add(
        var.set_status_sensors(
            await _maybe(binary_sensor.new_binary_sensor, scram, CONF_TRIPPED),
            await _maybe(binary_sensor.new_binary_sensor, scram, CONF_HEATER_POWER),
            await _maybe(binary_sensor.new_binary_sensor, st, CONF_RELAY_FAULT),
            await _maybe(binary_sensor.new_binary_sensor, st, CONF_CLOCK_BATTERY),
            await _maybe(binary_sensor.new_binary_sensor, st, CONF_CLOCK_NOT_SET),
            await _maybe(binary_sensor.new_binary_sensor, st, CONF_ANY_ALARM),
        )
    )
    cg.add(
        var.set_status_texts(
            await _maybe(text_sensor.new_text_sensor, st, CONF_SELF_TEST),
            await _maybe(text_sensor.new_text_sensor, st, CONF_ALARMS),
            await _maybe(text_sensor.new_text_sensor, scram, CONF_REASON),
        )
    )
    if CONF_RUN_SELF_TEST in st:
        await _new_button(var, st[CONF_RUN_SELF_TEST], ButtonKind.SELF_TEST)


async def _add_buzzer(var, b):
    cg.add(var.set_buzzer(await _var(b, CONF_RTTTL), await _var(b, CONF_MODE), await _var(b, CONF_VOLUME)))
    if CONF_SILENCE in b:
        await _new_button(var, b[CONF_SILENCE], ButtonKind.SILENCE_BUZZER)
    if CONF_TEST in b:
        await _new_button(var, b[CONF_TEST], ButtonKind.TEST_BUZZER)


async def _add_zero_cross(var, config):
    # Imported here: the esp32 component only loads on ESP32 builds.
    from esphome.components.esp32 import include_builtin_idf_component  # noqa: PLC0415

    include_builtin_idf_component("esp_driver_pcnt")
    cg.add_define("VIV_ZERO_CROSS")
    cg.add(var.set_zero_cross_pin(config[CONF_ZERO_CROSS_PIN]))
    if CONF_ZERO_CROSS_RATE in config:
        cg.add(var.set_zero_cross_sensor(await sensor.new_sensor(config[CONF_ZERO_CROSS_RATE])))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_schedule(await cg.get_variable(config[CONF_SCHEDULE_ID])))
    if CONF_TIME_ID in config:
        cg.add(var.set_clock(await cg.get_variable(config[CONF_TIME_ID])))
    if CONF_NETWORK_TIME_ID in config:
        cg.add(var.set_network_time(await cg.get_variable(config[CONF_NETWORK_TIME_ID])))
    if CONF_AUTO_TUNE in config:
        cg.add(var.set_auto_tune(await cg.get_variable(config[CONF_AUTO_TUNE])))

    await _add_zones(var, config[CONF_ZONES])
    await _add_heaters(var, config[CONF_HEATERS])
    await _add_aux(var, config[CONF_AUX])
    await _add_safety(var, config)
    if CONF_BUZZER in config:
        await _add_buzzer(var, config[CONF_BUZZER])
    if CONF_ZERO_CROSS_PIN in config and CORE.is_esp32:
        await _add_zero_cross(var, config)

    if t := config.get(CONF_TIMING):
        # Designated initialisers must follow the struct's order (timing.h).
        fields = [(k, t[k].total_milliseconds) for k in TIMING_FIELDS if k in t]
        if "retune_days" in t:
            fields.append(("retune_days", t["retune_days"]))
        cg.add(var.set_timing(cg.StructInitializer(Timing, *fields)))
