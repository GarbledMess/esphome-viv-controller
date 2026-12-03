"""Independent watcher (packages/viv-watcher.yaml): listens to the RS485 probe bus and cuts
heater power.

The decisions are plain C++ in components/viv_core/watch_logic.cpp; this file wires the YAML
entities to them.
"""

import esphome.codegen as cg
from esphome.components import binary_sensor, button, number, sensor, switch, text_sensor, uart
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_HUMIDITY, CONF_ID, CONF_STATE, CONF_TEMPERATURE

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["uart"]
AUTO_LOAD = ["viv_core", "sensor", "binary_sensor", "button", "text_sensor"]

CONF_ZONES = "zones"
CONF_CUT_OFF = "cut_off"
CONF_WATCHED = "watched"
CONF_RELAY = "relay"
CONF_OK_LINE = "ok_line"
CONF_TEST_LINE = "test_line"
CONF_ALLOWING = "allowing_heating"
CONF_TRIPPED = "tripped"
CONF_RESET = "reset"
CONF_PROBE_SILENT = "probe_silent"
CONF_BUS_QUIET = "bus_quiet"
CONF_BOX = "box"

ns = cg.esphome_ns.namespace("viv_watcher")
VivWatcher = ns.class_("VivWatcher", cg.Component, uart.UARTDevice)
ResetButton = ns.class_("ResetButton", button.Button)
WatchZone = ns.struct("WatchZone")
WatchTiming = cg.esphome_ns.namespace("viv_core").namespace("watch").struct("WatchTiming")

ZONE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ADDRESS): cv.int_range(min=1, max=247),
        cv.Required(CONF_CUT_OFF): cv.use_id(number.Number),
        cv.Optional(CONF_WATCHED): cv.use_id(switch.Switch),
        cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement="°C", accuracy_decimals=1, device_class="temperature", state_class="measurement"
        ),
        cv.Optional(CONF_HUMIDITY): sensor.sensor_schema(
            unit_of_measurement="%", accuracy_decimals=1, device_class="humidity", state_class="measurement"
        ),
    }
)

# The controller box's own sensor (packages/watcher-box-sensor.yaml), watched like a zone.
BOX_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
        cv.Required(CONF_CUT_OFF): cv.use_id(number.Number),
        cv.Optional(CONF_WATCHED): cv.use_id(switch.Switch),
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(VivWatcher),
            cv.Required(CONF_ZONES): cv.All(cv.ensure_list(ZONE_SCHEMA), cv.Length(min=1)),
            cv.Optional(CONF_BOX): BOX_SCHEMA,
            cv.Required(CONF_RELAY): cv.use_id(switch.Switch),
            cv.Required(CONF_OK_LINE): cv.use_id(switch.Switch),
            cv.Required(CONF_TEST_LINE): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_ALLOWING): binary_sensor.binary_sensor_schema(),
            cv.Optional(CONF_TRIPPED): binary_sensor.binary_sensor_schema(device_class="problem"),
            cv.Optional(CONF_STATE): text_sensor.text_sensor_schema(icon="mdi:shield-check-outline"),
            cv.Optional(CONF_RESET): button.button_schema(ResetButton, icon="mdi:restart-alert"),
            # Shorter delays for tests. Leave out on a real watcher.
            cv.Optional(CONF_PROBE_SILENT): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_BUS_QUIET): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


async def _maybe(new, conf, key):
    return await new(conf[key]) if key in conf else cg.nullptr


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
    for z in config[CONF_ZONES]:
        watched = await cg.get_variable(z[CONF_WATCHED]) if CONF_WATCHED in z else cg.nullptr
        cg.add(
            var.add_zone(
                cg.StructInitializer(
                    WatchZone,
                    ("address", z[CONF_ADDRESS]),
                    ("temperature", await _maybe(sensor.new_sensor, z, CONF_TEMPERATURE)),
                    ("humidity", await _maybe(sensor.new_sensor, z, CONF_HUMIDITY)),
                    ("cut_off", await cg.get_variable(z[CONF_CUT_OFF])),
                    ("watched", watched),
                )
            )
        )
    if CONF_BOX in config:
        box = config[CONF_BOX]
        cg.add(
            var.set_box(
                await cg.get_variable(box[CONF_TEMPERATURE]),
                await cg.get_variable(box[CONF_CUT_OFF]),
                await cg.get_variable(box[CONF_WATCHED]) if CONF_WATCHED in box else cg.nullptr,
            )
        )
    cg.add(
        var.set_outputs(
            await cg.get_variable(config[CONF_RELAY]),
            await cg.get_variable(config[CONF_OK_LINE]),
            await cg.get_variable(config[CONF_TEST_LINE]),
        )
    )
    cg.add(
        var.set_status(
            await _maybe(binary_sensor.new_binary_sensor, config, CONF_ALLOWING),
            await _maybe(binary_sensor.new_binary_sensor, config, CONF_TRIPPED),
            await _maybe(text_sensor.new_text_sensor, config, CONF_STATE),
        )
    )
    if CONF_RESET in config:
        b = await button.new_button(config[CONF_RESET])
        cg.add(b.set_parent(var))
    timing = [(k, config[k].total_milliseconds) for k in (CONF_PROBE_SILENT, CONF_BUS_QUIET) if k in config]
    if timing:
        cg.add(var.set_timing(cg.StructInitializer(WatchTiming, *timing)))
