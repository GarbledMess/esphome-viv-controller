"""Independent watcher (packages/viv-watcher.yaml): listens to the RS485 probe bus and cuts
heater power.

The decisions are plain C++ in components/viv_core/watch_logic.cpp. What it watches is not set
here: the main controller works it out from its zones and heater links and sends it over the
wire between them (`link_uart_id`, viv_core/watch_wire.h); the watcher keeps it in flash.
"""

import esphome.codegen as cg
from esphome.components import binary_sensor, button, sensor, switch, text_sensor, uart, viv_radio
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_STATE, CONF_TEMPERATURE

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["uart"]
AUTO_LOAD = ["viv_core", "sensor", "binary_sensor", "button", "text_sensor"]

CONF_RELAY = "relay"
CONF_OK_LINE = "ok_line"
CONF_LINK_UART_ID = "link_uart_id"
CONF_LINK_ID = "link_id"
CONF_RADIO_ID = "radio_id"
CONF_ALLOWING = "allowing_heating"
CONF_TRIPPED = "tripped"
CONF_HEARS = "hears_controller"
CONF_RESET = "reset"
CONF_PROBE_SILENT = "probe_silent"
CONF_BUS_QUIET = "bus_quiet"
CONF_HOLD_OFF = "hold_off"
CONF_BOX = "box"
CONF_OLD_ADDRESSES = "old_addresses"

ns = cg.esphome_ns.namespace("viv_watcher")
VivWatcher = ns.class_("VivWatcher", cg.Component, uart.UARTDevice)
ResetButton = ns.class_("ResetButton", button.Button)
ControllerLink = ns.class_("ControllerLink", uart.UARTDevice)
WatchTiming = cg.esphome_ns.namespace("viv_core").namespace("watch").struct("WatchTiming")

# The controller box's own sensor (packages/watcher-box-sensor.yaml): watched whenever it's
# fitted, with the cut-off the controller sends.
BOX_SCHEMA = cv.Schema({cv.Required(CONF_TEMPERATURE): cv.use_id(sensor.Sensor)})

TIMING = (CONF_PROBE_SILENT, CONF_BUS_QUIET, CONF_HOLD_OFF)  # WatchTiming's order

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(VivWatcher),
            cv.Optional(CONF_BOX): BOX_SCHEMA,
            cv.Required(CONF_RELAY): cv.use_id(switch.Switch),
            cv.Required(CONF_OK_LINE): cv.use_id(switch.Switch),
            # The wire from (and back to) the controller: settings, the proof test, Reset.
            cv.GenerateID(CONF_LINK_ID): cv.declare_id(ControllerLink),
            cv.Required(CONF_LINK_UART_ID): cv.use_id(uart.UARTComponent),
            # Wi-Fi, for while that wire is down.
            cv.Optional(CONF_RADIO_ID): cv.use_id(viv_radio.VivRadio),
            cv.Optional(CONF_ALLOWING): binary_sensor.binary_sensor_schema(),
            cv.Optional(CONF_TRIPPED): binary_sensor.binary_sensor_schema(device_class="problem"),
            cv.Optional(CONF_HEARS): binary_sensor.binary_sensor_schema(
                device_class="connectivity", entity_category="diagnostic"
            ),
            cv.Optional(CONF_STATE): text_sensor.text_sensor_schema(icon="mdi:shield-check-outline"),
            cv.Optional(CONF_RESET): button.button_schema(ResetButton, icon="mdi:restart-alert"),
            # Only read on the first boot with this firmware: the probe addresses the firmware
            # before it watched as "Zone 1", "Zone 2"… (its probe<n>_address substitutions). Their
            # stored cut-offs are watched until the controller sends its settings.
            cv.Optional(CONF_OLD_ADDRESSES, default=[1, 2, 3]): cv.ensure_list(cv.int_range(min=1, max=247)),
            # Shorter delays for tests. Leave out on a real watcher.
            cv.Optional(CONF_PROBE_SILENT): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_BUS_QUIET): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_HOLD_OFF): cv.positive_time_period_milliseconds,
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
    if CONF_BOX in config:
        cg.add(var.set_box(await cg.get_variable(config[CONF_BOX][CONF_TEMPERATURE])))
    cg.add(
        var.set_outputs(
            await cg.get_variable(config[CONF_RELAY]),
            await cg.get_variable(config[CONF_OK_LINE]),
        )
    )
    link = cg.new_Pvariable(config[CONF_LINK_ID])
    cg.add(link.set_uart_parent(await cg.get_variable(config[CONF_LINK_UART_ID])))
    cg.add(var.set_link(link))
    if CONF_RADIO_ID in config:
        cg.add_define("VIV_WATCHER_RADIO")
        cg.add(var.set_radio(await cg.get_variable(config[CONF_RADIO_ID])))
    cg.add(
        var.set_status(
            await _maybe(binary_sensor.new_binary_sensor, config, CONF_ALLOWING),
            await _maybe(binary_sensor.new_binary_sensor, config, CONF_TRIPPED),
            await _maybe(text_sensor.new_text_sensor, config, CONF_STATE),
        )
    )
    cg.add(var.set_hears(await _maybe(binary_sensor.new_binary_sensor, config, CONF_HEARS)))
    if CONF_RESET in config:
        b = await button.new_button(config[CONF_RESET])
        cg.add(b.set_parent(var))
    cg.add(var.set_old_addresses(config[CONF_OLD_ADDRESSES]))
    timing = [(k, config[k].total_milliseconds) for k in TIMING if k in config]
    if timing:
        cg.add(var.set_timing(cg.StructInitializer(WatchTiming, *timing)))
