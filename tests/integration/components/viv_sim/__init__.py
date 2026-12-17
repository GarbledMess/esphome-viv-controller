"""Test-only simulated vivarium for the host build (tests/integration)."""

import esphome.codegen as cg
from esphome.components import binary_sensor, output, sensor, switch
import esphome.config_validation as cv
from esphome.const import CONF_HUMIDITY, CONF_ID, CONF_TEMPERATURE

DEPENDENCIES = ["viv_control", "api"]

ns = cg.esphome_ns.namespace("viv_sim")
VivSim = ns.class_("VivSim", cg.Component)
SimOutput = ns.class_("SimOutput", output.FloatOutput)
VivControl = cg.esphome_ns.namespace("viv_control").class_("VivControl")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VivSim),
        cv.Required("controller"): cv.use_id(VivControl),
        cv.Required("zones"): cv.ensure_list(
            cv.Schema(
                {
                    cv.Required(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
                    cv.Optional(CONF_HUMIDITY): cv.use_id(sensor.Sensor),
                }
            )
        ),
        cv.Required("dimmers"): cv.ensure_list(cv.use_id(SimOutput)),
        cv.Required("scram_relay"): cv.use_id(switch.Switch),
        cv.Required("watcher_test"): cv.use_id(switch.Switch),
        cv.Required("watcher_ok"): cv.use_id(binary_sensor.BinarySensor),
        cv.Optional("box_temperature"): cv.use_id(sensor.Sensor),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_controller(await cg.get_variable(config["controller"])))
    for z in config["zones"]:
        hum = await cg.get_variable(z[CONF_HUMIDITY]) if CONF_HUMIDITY in z else cg.nullptr
        cg.add(var.add_zone(await cg.get_variable(z[CONF_TEMPERATURE]), hum))
    for d in config["dimmers"]:
        cg.add(var.add_dimmer(await cg.get_variable(d)))
    cg.add(
        var.set_relays(
            await cg.get_variable(config["scram_relay"]),
            await cg.get_variable(config["watcher_test"]),
            await cg.get_variable(config["watcher_ok"]),
        )
    )
    if "box_temperature" in config:
        cg.add(var.set_box(await cg.get_variable(config["box_temperature"])))
