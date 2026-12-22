"""Test-only simulated vivarium for the host build (tests/integration)."""

import esphome.codegen as cg
from esphome.components import binary_sensor, output, sensor, switch
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["viv_control", "api"]

ns = cg.esphome_ns.namespace("viv_sim")
VivSim = ns.class_("VivSim", cg.Component)
SimOutput = ns.class_("SimOutput", output.FloatOutput)
VivControl = cg.esphome_ns.namespace("viv_control").class_("VivControl")
VivSchedule = cg.esphome_ns.namespace("viv_schedule").class_("VivSchedule")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VivSim),
        cv.Required("controller"): cv.use_id(VivControl),
        # Probe addresses that answer; probe n is heated by heater n.
        cv.Required("probes"): cv.ensure_list(cv.int_range(min=1, max=247)),
        # More probes in a zone: each reads `offset` °C off another's (its position in `probes`).
        cv.Optional("near", default=[]): cv.ensure_list(
            cv.Schema(
                {
                    cv.Required("address"): cv.int_range(min=1, max=247),
                    cv.Required("probe"): cv.int_range(min=0, max=7),
                    cv.Required("offset"): cv.float_,
                }
            )
        ),
        cv.Required("dimmers"): cv.ensure_list(cv.use_id(SimOutput)),
        cv.Required("scram_relay"): cv.use_id(switch.Switch),
        cv.Required("watcher_test"): cv.use_id(switch.Switch),
        cv.Required("watcher_ok"): cv.use_id(binary_sensor.BinarySensor),
        cv.Optional("box_temperature"): cv.use_id(sensor.Sensor),
        # The page's API: fake("json") logs its /api/state, to check the firmware's real JSON.
        cv.Optional("schedule"): cv.use_id(VivSchedule),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_controller(await cg.get_variable(config["controller"])))
    for address in config["probes"]:
        cg.add(var.add_probe(address))
    for n in config["near"]:
        cg.add(var.add_near(n["address"], n["probe"], n["offset"]))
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
    if "schedule" in config:
        cg.add(var.set_schedule(await cg.get_variable(config["schedule"])))
