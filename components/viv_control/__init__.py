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
    text,
    text_sensor,
    time,
)
from esphome.components.viv_core import entity, ref, ref_id, web_section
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
ModbusController = cg.esphome_ns.namespace("modbus_controller").class_("ModbusController")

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
CONF_PROBES = "probes"
CONF_ZONE = "zone"
CONF_CONTROLLER = "controller"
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
CONF_TEST_SCHEDULE = "test_schedule"
CONF_TESTS = "tests"
# The Tests settings (packages/controller/tests.yaml): key -> (C++ field, entity kind)
TEST_SETTINGS = {
    "lamp_check": ("lamp_check", switch.Switch),
    "welded_relay": ("weld", select.Select),
    "lamp_watch": ("lamp_watch", number.Number),
    "lamp_off": ("lamp_off", number.Number),
    "lamp_retry": ("lamp_retry", number.Number),
    "lamp_shortfall": ("lamp_shortfall", number.Number),
    "runaway_time": ("runaway_time", number.Number),
    "runaway_rise": ("runaway_rise", number.Number),
    "probe_stuck": ("probe_stuck", number.Number),
    "probe_lost": ("probe_lost", number.Number),
}
CONF_TIMING = "timing"

# YAML key -> Timing field. Milliseconds, except retune_days.
TIMING_FIELDS = [
    "probe_fresh",
    "probe_lost_trip",
    "probe_stuck",
    "alarm_boot_grace",
    "probe_unused_retry",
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
        cv.Optional(CONF_TEST_SCHEDULE): cv.use_id(text.Text),
    }
)

TIMING_SCHEMA = cv.Schema(
    {cv.Optional(k): cv.positive_time_period_milliseconds for k in TIMING_FIELDS}
    | {cv.Optional("retune_days"): cv.int_range(min=1, max=3650)}
)


PROBE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ZONE): cv.int_range(min=1),
        cv.Required(CONF_CONTROLLER): cv.use_id(ModbusController),
    }
)


def _probes_match_zones(config):
    n = len(config[CONF_ZONES])
    for p in config[CONF_PROBES]:
        if p[CONF_ZONE] > n:
            raise cv.Invalid(f"probes: zone {p[CONF_ZONE]} doesn't exist (there are {n})")
    return config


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
            cv.Required(CONF_ZONES): cv.All(cv.ensure_list(ZONE_SCHEMA), cv.Length(min=1)),
            cv.Required(CONF_HEATERS): cv.All(cv.ensure_list(HEATER_SCHEMA), cv.Length(min=1)),
            cv.Optional(CONF_AUX, default=[]): cv.ensure_list(AUX_SCHEMA),
            cv.Required(CONF_SCRAM): SCRAM_SCHEMA,
            cv.Optional(CONF_AUTO_TUNE): cv.use_id(switch.Switch),
            cv.Optional(CONF_WATCHER): WATCHER_SCHEMA,
            cv.Optional(CONF_BUZZER): BUZZER_SCHEMA,
            cv.Optional(CONF_STATUS, default={}): STATUS_SCHEMA,
            cv.Optional(CONF_TESTS): cv.Schema(
                {cv.Optional(k): cv.use_id(kind) for k, (_, kind) in TEST_SETTINGS.items()}
            ),
            # Dimmer zero-cross pin, also used by ac_dimmer: counted in the hardware pulse counter
            # without touching its interrupt, to check mains reaches the dimmer (relay self-tests).
            cv.Optional(CONF_ZERO_CROSS_PIN): _gpio_number,
            cv.Optional(CONF_ZERO_CROSS_RATE): sensor.sensor_schema(
                unit_of_measurement="Hz",
                accuracy_decimals=0,
                icon="mdi:sine-wave",
                entity_category="diagnostic",
            ),
            # Modbus probes, by zone: an unanswering one that no heater uses is tried only every
            # probe_unused_retry, so empty slots don't fill the log.
            cv.Optional(CONF_PROBES, default=[]): cv.ensure_list(PROBE_SCHEMA),
            # Shorter delays for tests. Leave out on a real controller.
            cv.Optional(CONF_TIMING): TIMING_SCHEMA,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _links_match_zones,
    _probes_match_zones,
)


async def _new_button(parent, conf, kind, section, index=0):
    b = await button.new_button(conf)
    cg.add(b.set_parent(parent, kind, index))
    await web_section(b, section, index + 1 if section == "Heater" else None)


async def _add_zones(var, zones):
    for n, z in enumerate(zones, start=1):
        section = ("Zone", n)
        # Made in page order; the struct below is filled in its declaration order (C++ requires it).
        temperature = await ref(z, CONF_TEMPERATURE, *section)
        target = await entity(sensor.new_sensor, z, CONF_TARGET, *section)
        zone_min = await ref(z, CONF_MIN, *section)
        zone_max = await ref(z, CONF_MAX, *section)
        cg.add(
            var.add_zone(
                cg.StructInitializer(
                    ZoneEntities,
                    ("temperature", temperature),
                    ("min", zone_min),
                    ("max", zone_max),
                    ("target", target),
                    ("probe_fault", await entity(binary_sensor.new_binary_sensor, z, CONF_PROBE_FAULT, *section)),
                    ("below_min", await entity(binary_sensor.new_binary_sensor, z, CONF_BELOW_MIN, *section)),
                    ("at_max", await entity(binary_sensor.new_binary_sensor, z, CONF_AT_MAX, *section)),
                )
            )
        )


async def _add_heaters(var, heaters):
    for i, h in enumerate(heaters):
        section = ("Heater", i + 1)
        # Created before waiting on the PID, which needs both of them.
        regulated = await sensor.new_sensor(h[CONF_REGULATED])
        demand = cg.new_Pvariable(h[CONF_DEMAND])
        cg.add(demand.set_parent(var, i))
        # In page order: what it's doing, then how it's set up, then its faults.
        pid = await ref(h, CONF_PID, *section)
        mode = await ref(h, CONF_MODE, *section)
        manual = await ref(h, CONF_MANUAL, *section)
        output = await entity(sensor.new_sensor, h, CONF_OUTPUT, *section)
        await web_section(regulated, *section)
        links = [await ref_id(link, *section) for link in h[CONF_LINKS]]
        regulate = await ref(h, CONF_REGULATE, *section)
        tuning = await entity(binary_sensor.new_binary_sensor, h, CONF_TUNING, *section)
        if CONF_RETUNE in h:
            await _new_button(var, h[CONF_RETUNE], ButtonKind.RETUNE, "Heater", i)
        cg.add(
            var.add_heater(
                cg.StructInitializer(
                    HeaterEntities,
                    ("pid", pid),
                    ("dimmer", await cg.get_variable(h[CONF_DIMMER])),
                    ("mode", mode),
                    ("regulate", regulate),
                    ("manual", manual),
                    ("kp", await ref(h, CONF_KP, *section)),
                    ("ki", await ref(h, CONF_KI, *section)),
                    ("links", cg.ArrayInitializer(*links)),
                    ("regulated", regulated),
                    ("output", output),
                    ("tuning", tuning),
                    ("lamp_fault", await entity(binary_sensor.new_binary_sensor, h, CONF_LAMP_FAULT, *section)),
                    ("cant_reach", await entity(binary_sensor.new_binary_sensor, h, CONF_CANT_REACH, *section)),
                    ("no_zone", await entity(binary_sensor.new_binary_sensor, h, CONF_NO_ZONE, *section)),
                )
            )
        )


async def _add_aux(var, aux):
    for a in aux:
        cg.add(
            var.add_aux(
                cg.StructInitializer(
                    AuxEntities,
                    ("relay", await cg.get_variable(a[CONF_RELAY])),
                    ("mode", await ref(a, CONF_MODE, "Aux relays")),
                    ("state", await entity(binary_sensor.new_binary_sensor, a, CONF_STATE, "Aux relays")),
                )
            )
        )


async def _add_safety(var, config):
    scram = config[CONF_SCRAM]
    st = config[CONF_STATUS]
    # Status first on the page: is it heating, is anything wrong, and the reset.
    tripped = await entity(binary_sensor.new_binary_sensor, scram, CONF_TRIPPED, "Status")
    reason = await entity(text_sensor.new_text_sensor, scram, CONF_REASON, "Status")
    if CONF_RESET in scram:
        await _new_button(var, scram[CONF_RESET], ButtonKind.SCRAM_RESET, "Status")
    heater_power = await entity(binary_sensor.new_binary_sensor, scram, CONF_HEATER_POWER, "Status")
    any_alarm = await entity(binary_sensor.new_binary_sensor, st, CONF_ANY_ALARM, "Status")
    alarms = await entity(text_sensor.new_text_sensor, st, CONF_ALARMS, "Status")

    cg.add(var.set_scram_relay(await cg.get_variable(scram[CONF_RELAY])))
    cg.add(var.set_scram_margin(await ref(scram, CONF_MARGIN, "Settings")))
    if CONF_LOST_PROBE in scram:
        cg.add(var.set_lost_probe(await ref(scram, CONF_LOST_PROBE, "Settings")))
    if w := config.get(CONF_WATCHER):
        fitted = await ref(w, CONF_FITTED, "Settings")
        cg.add(var.set_watcher(fitted, await ref(w, CONF_OK, "Status"), await ref(w, CONF_TEST)))

    tests = "Self-tests and logging"
    self_test = await entity(text_sensor.new_text_sensor, st, CONF_SELF_TEST, tests)
    if tests_cfg := config.get(CONF_TESTS):
        entities = cg.StructInitializer(
            VivControl.struct("TestEntities"),
            *[
                (field, await ref(tests_cfg, key, tests))
                for key, (field, _) in TEST_SETTINGS.items()
                if key in tests_cfg
            ],
        )
        cg.add(var.set_test_entities(entities))
    if CONF_TEST_SCHEDULE in st:
        cg.add(var.set_test_schedule(await ref(st, CONF_TEST_SCHEDULE, tests)))
    if CONF_RUN_SELF_TEST in st:
        await _new_button(var, st[CONF_RUN_SELF_TEST], ButtonKind.SELF_TEST, tests)
    if CONF_TEST_TRIP in scram:
        await _new_button(var, scram[CONF_TEST_TRIP], ButtonKind.SCRAM_TEST, tests)
    cg.add(
        var.set_status_sensors(
            tripped,
            heater_power,
            await entity(binary_sensor.new_binary_sensor, st, CONF_RELAY_FAULT, tests),
            await entity(binary_sensor.new_binary_sensor, st, CONF_CLOCK_BATTERY, tests),
            await entity(binary_sensor.new_binary_sensor, st, CONF_CLOCK_NOT_SET, tests),
            any_alarm,
        )
    )
    cg.add(var.set_status_texts(self_test, alarms, reason))


async def _add_buzzer(var, b):
    if CONF_SILENCE in b:
        await _new_button(var, b[CONF_SILENCE], ButtonKind.SILENCE_BUZZER, "Status")
    mode = await ref(b, CONF_MODE, "Settings")
    volume = await ref(b, CONF_VOLUME, "Settings")
    cg.add(var.set_buzzer(await ref(b, CONF_RTTTL), mode, volume))
    if CONF_TEST in b:
        await _new_button(var, b[CONF_TEST], ButtonKind.TEST_BUZZER, "Settings")


async def _add_zero_cross(var, config):
    # Imported here: the esp32 component only loads on ESP32 builds.
    from esphome.components.esp32 import include_builtin_idf_component  # noqa: PLC0415

    include_builtin_idf_component("esp_driver_pcnt")
    cg.add_define("VIV_ZERO_CROSS")
    cg.add(var.set_zero_cross_pin(config[CONF_ZERO_CROSS_PIN]))
    if CONF_ZERO_CROSS_RATE in config:
        rate = await entity(sensor.new_sensor, config, CONF_ZERO_CROSS_RATE, "Self-tests and logging")
        cg.add(var.set_zero_cross_sensor(rate))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_schedule(await cg.get_variable(config[CONF_SCHEDULE_ID])))
    if CONF_TIME_ID in config:
        cg.add(var.set_clock(await cg.get_variable(config[CONF_TIME_ID])))
    if CONF_NETWORK_TIME_ID in config:
        cg.add(var.set_network_time(await cg.get_variable(config[CONF_NETWORK_TIME_ID])))

    await _add_safety(var, config)
    await _add_zones(var, config[CONF_ZONES])
    await _add_heaters(var, config[CONF_HEATERS])
    await _add_aux(var, config[CONF_AUX])
    if CONF_AUTO_TUNE in config:
        cg.add(var.set_auto_tune(await ref(config, CONF_AUTO_TUNE, "Settings")))
    if CONF_BUZZER in config:
        await _add_buzzer(var, config[CONF_BUZZER])
    if CONF_ZERO_CROSS_PIN in config and CORE.is_esp32:
        await _add_zero_cross(var, config)
    if config[CONF_PROBES]:
        cg.add_define("VIV_PROBE_POLL")
        for p in config[CONF_PROBES]:
            cg.add(var.add_probe(p[CONF_ZONE] - 1, await cg.get_variable(p[CONF_CONTROLLER])))

    if t := config.get(CONF_TIMING):
        # Designated initialisers must follow the struct's order (timing.h).
        fields = [(k, t[k].total_milliseconds) for k in TIMING_FIELDS if k in t]
        if "retune_days" in t:
            fields.append(("retune_days", t["retune_days"]))
        cg.add(var.set_timing(cg.StructInitializer(Timing, *fields)))
