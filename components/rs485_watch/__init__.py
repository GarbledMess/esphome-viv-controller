"""Receive-only RS485 listener for the independent watcher (watcher.yaml)."""

import esphome.codegen as cg
from esphome.components import sensor, uart
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_HUMIDITY, CONF_ID, CONF_TEMPERATURE

CODEOWNERS = ["@jack"]
DEPENDENCIES = ["uart"]
AUTO_LOAD = ["sensor"]

CONF_ZONES = "zones"

ns = cg.esphome_ns.namespace("rs485_watch")
RS485Watch = ns.class_("RS485Watch", cg.Component, uart.UARTDevice)

ZONE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ADDRESS): cv.int_range(min=1, max=247),
        cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement="°C", accuracy_decimals=1, device_class="temperature", state_class="measurement"
        ),
        cv.Optional(CONF_HUMIDITY): sensor.sensor_schema(
            unit_of_measurement="%", accuracy_decimals=1, device_class="humidity", state_class="measurement"
        ),
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(RS485Watch),
            cv.Required(CONF_ZONES): cv.All(cv.ensure_list(ZONE_SCHEMA), cv.Length(min=1, max=8)),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
    for z in config[CONF_ZONES]:
        t = await sensor.new_sensor(z[CONF_TEMPERATURE]) if CONF_TEMPERATURE in z else cg.nullptr
        h = await sensor.new_sensor(z[CONF_HUMIDITY]) if CONF_HUMIDITY in z else cg.nullptr
        cg.add(var.add_zone(z[CONF_ADDRESS], t, h))
