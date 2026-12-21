"""Wi-Fi stand-in for the wire between the controller and the independent watcher.

Both boards broadcast on a UDP port of their own, so neither needs the other's address. Packets are
signed and can't be replayed (viv_core/watch_radio.h). The key is worked out here, at build time,
from the web password both boards already share, so the password itself isn't in this part.
"""

import hashlib

import esphome.codegen as cg
from esphome.components import udp
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PASSWORD

CODEOWNERS = ["@GarbledMess"]
DEPENDENCIES = ["udp"]
AUTO_LOAD = ["viv_core", "hmac_sha256"]

CONF_UDP_ID = "udp_id"
CONF_ROLE = "role"
CONF_PAIR = "pair"

ns = cg.esphome_ns.namespace("viv_radio")
VivRadio = ns.class_("VivRadio", cg.Component)
RadioRole = cg.esphome_ns.namespace("viv_core").namespace("watch").enum("RadioRole", is_class=True)

# Slow on purpose: a recorded packet can't be used to try passwords quickly.
KEY_ROUNDS = 600_000

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VivRadio),
        cv.GenerateID(CONF_UDP_ID): cv.use_id(udp.UDPComponent),
        cv.Required(CONF_ROLE): cv.enum({"controller": RadioRole.CONTROLLER, "watcher": RadioRole.WATCHER}),
        # Must be the same on both boards.
        cv.Required(CONF_PASSWORD): cv.All(cv.string_strict, cv.Length(min=1)),
        # Tells several controllers on one network apart: the same on a controller and its watcher.
        cv.Required(CONF_PAIR): cv.string_strict,
    }
).extend(cv.COMPONENT_SCHEMA)


def link_key(password: str, pair: str) -> bytes:
    """The key both boards sign with: the same password and pair give the same key."""
    return hashlib.pbkdf2_hmac("sha256", password.encode(), f"viv-watcher:{pair}".encode(), KEY_ROUNDS)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_UDP_ID])
    cg.add(parent.set_should_broadcast())
    cg.add(parent.set_should_listen())
    var = cg.new_Pvariable(config[CONF_ID], parent, config[CONF_ROLE])
    await cg.register_component(var, config)
    cg.add(var.set_key(list(link_key(config[CONF_PASSWORD], config[CONF_PAIR]))))
