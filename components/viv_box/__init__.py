"""Controller box fans and over-temperature SCRAM (packages/hardware/box-fans.yaml): switch every fan
output from the box sensor's temperature, and trip the controller's SCRAM if the box gets too hot.

The decisions are plain C++ in components/viv_core/box_cooling.cpp; this file wires the YAML
entities to them.
"""

import esphome.codegen as cg
from esphome.components import binary_sensor, number, output, sensor, switch, text_sensor
from esphome.components.viv_control import VivControl
from esphome.components.viv_core import entity, ref, ref_id
from esphome.components.viv_schedule import VivSchedule
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_STATE, CONF_TEMPERATURE

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["viv_control", "viv_schedule"]
AUTO_LOAD = ["viv_core", "binary_sensor", "text_sensor"]

CONF_FANS = "fans"
CONF_ON_AT = "on_at"
CONF_ALWAYS_ON = "always_on"
CONF_RUNNING = "running"
CONF_SCRAM_AT = "scram_at"
CONF_CONTROLLER_ID = "controller_id"
CONF_SCHEDULE_ID = "schedule_id"

SECTION = "Controller box"

ns = cg.esphome_ns.namespace("viv_box")
VivBox = ns.class_("VivBox", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VivBox),
        cv.GenerateID(CONF_CONTROLLER_ID): cv.use_id(VivControl),
        cv.GenerateID(CONF_SCHEDULE_ID): cv.use_id(VivSchedule),
        cv.Required(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
        cv.Required(CONF_FANS): cv.All(cv.ensure_list(cv.use_id(output.BinaryOutput)), cv.Length(min=1)),
        cv.Required(CONF_ON_AT): cv.use_id(number.Number),
        cv.Required(CONF_ALWAYS_ON): cv.use_id(switch.Switch),
        cv.Optional(CONF_SCRAM_AT): cv.use_id(number.Number),
        cv.Optional(CONF_RUNNING): binary_sensor.binary_sensor_schema(icon="mdi:fan"),
        cv.Optional(CONF_STATE): text_sensor.text_sensor_schema(icon="mdi:fan"),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_controller(await cg.get_variable(config[CONF_CONTROLLER_ID])))
    cg.add(var.set_schedule(await cg.get_variable(config[CONF_SCHEDULE_ID])))
    cg.add(var.set_temperature(await ref(config, CONF_TEMPERATURE, SECTION)))
    for fan in config[CONF_FANS]:
        cg.add(var.add_fan(await cg.get_variable(fan)))
    cg.add(
        var.set_controls(
            await ref_id(config[CONF_ON_AT], SECTION),
            await ref_id(config[CONF_ALWAYS_ON], SECTION),
            await ref(config, CONF_SCRAM_AT, SECTION),
        )
    )
    cg.add(
        var.set_status(
            await entity(binary_sensor.new_binary_sensor, config, CONF_RUNNING, SECTION),
            await entity(text_sensor.new_text_sensor, config, CONF_STATE, SECTION),
        )
    )
