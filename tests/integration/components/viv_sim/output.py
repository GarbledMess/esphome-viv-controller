"""Simulated dimmer channel or buzzer output (tests only)."""

import esphome.codegen as cg
from esphome.components import output
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL, CONF_ID

from . import SimOutput

CONFIG_SCHEMA = output.FLOAT_OUTPUT_SCHEMA.extend(
    {
        cv.Required(CONF_ID): cv.declare_id(SimOutput),
        # Heater index from 0, or -1 for the buzzer (logs "buzz" when it sounds)
        cv.Required(CONF_CHANNEL): cv.int_range(min=-1, max=7),
    }
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await output.register_output(var, config)
    cg.add(var.set_channel(config[CONF_CHANNEL]))
