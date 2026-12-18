"""Plain C++ logic shared by the vivarium components: no ESPHome headers, so it builds and runs on
a PC under the unit tests (tests/unit) exactly as it does on the device.

  controller, zone_guard, lamp_check, relay_check, output_stage, self_tune, buzzer_policy,
  zone_math, power_curve, text, timing,
  probe_poll                             -> esphome::viv_core           (used by viv_control)
  zone_list, job_list                    -> esphome::viv_core           (used by viv_schedule)
  schedule                               -> esphome::viv_core::schedule (used by viv_schedule)
  jobs                                   -> esphome::viv_core::jobs     (used by viv_schedule)
  rlog                                   -> esphome::viv_core::rlog     (used by viv_schedule)
  watch_logic, modbus_sniff              -> esphome::viv_core::watch    (used by viv_watcher)
  watch_config                           -> esphome::viv_core::watch    (both: what the watcher watches)
  watch_sync                             -> esphome::viv_core::watch    (used by viv_schedule)
  box_cooling                            -> esphome::viv_core::box      (used by viv_box)

Not configured from YAML: the other components load it. It also holds the code-generation helpers
they share: entity(), ref(), ref_id() and web_section(), which lays out the device's own web page.
"""

import esphome.codegen as cg
from esphome.const import CONF_ID, CONF_VERSION
from esphome.const import __version__ as ESPHOME_VERSION
from esphome.core import CORE

# From 2026.12, ESPHome builds web_server's sorting groups into fixed tables from its own YAML,
# so a component can no longer add sections while generating code. The controller's own page (at
# /) doesn't use them; ESPHome's entity list (/?entities) is then simply unsectioned.
_RUNTIME_SECTIONS = tuple(int(p) for p in ESPHOME_VERSION.split(".")[:2]) < (2026, 12)

CODEOWNERS = ["@GarbledMess"]

# Sections of the device's web page (web_server version 3), in page order. "Heater" gets one
# section per heater, numbered. (Zones and jobs are the user's lists, on the controller's page.)
SECTION_ORDER = [
    "Status",
    "Heater",
    "Aux relays",
    "Zone entities",
    "Job entities",
    "Controller box",
    "Settings",
    "Self-tests and logging",
]


async def web_section(entity, section, number=None):
    """Shows `entity` in `section` of the device's web page, after what's already there.

    Does nothing without web_server version 3 (the only one with sections), e.g. on the host
    platform used by the end-to-end tests, or from ESPHome 2026.12 (see _RUNTIME_SECTIONS).
    """
    ws = CORE.config.get("web_server")
    if not _RUNTIME_SECTIONS or ws is None or ws.get(CONF_VERSION) != 3:
        return
    server = await cg.get_variable(ws[CONF_ID])
    name = section if number is None else f"{section} {number}"
    sections = CORE.data.setdefault("viv_web_sections", {})
    if name not in sections:
        weight = SECTION_ORDER.index(section) * 10 + (number or 0)
        sections[name] = {"id": len(sections) + 1, "entities": 0}
        cg.add_define("USE_WEBSERVER_SORTING")
        cg.add(server.add_sorting_group(sections[name]["id"], name, float(weight)))
    sections[name]["entities"] += 1
    cg.add(server.add_entity_config(entity, float(sections[name]["entities"]), sections[name]["id"]))


async def entity(new, conf, key, section=None, number=None):
    """The entity `conf[key]` made with `new`, shown in `section` of the web page; nullptr if absent."""
    if key not in conf:
        return cg.nullptr
    made = await new(conf[key])
    if section is not None:
        await web_section(made, section, number)
    return made


async def ref_id(id_, section=None, number=None):
    """The entity `id_` refers to, shown in `section` of the web page."""
    found = await cg.get_variable(id_)
    if section is not None:
        await web_section(found, section, number)
    return found


async def ref(conf, key, section=None, number=None):
    """The entity `conf[key]` refers to, shown in `section` of the web page; nullptr if absent."""
    return await ref_id(conf[key], section, number) if key in conf else cg.nullptr
