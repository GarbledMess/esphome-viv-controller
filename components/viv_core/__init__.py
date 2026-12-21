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
  watch_sync, link_health                -> esphome::viv_core::watch    (used by viv_schedule)
  watch_radio                            -> esphome::viv_core::watch    (used by viv_radio)
  box_cooling                            -> esphome::viv_core::box      (used by viv_box)

Not configured from YAML: the other components load it. It also holds the code-generation helpers
they share: entity(), ref(), ref_id() and web_section(), which lays out the device's own web page.
"""

import esphome.codegen as cg
from esphome.const import CONF_ID, CONF_NAME, CONF_VERSION
from esphome.const import __version__ as esphome_version
from esphome.core import CORE, ID

# From 2026.12, ESPHome builds web_server's sorting groups into fixed tables from its own YAML,
# so a component can no longer add sections while generating code. The controller's own page (at
# /) doesn't use them; ESPHome's entity list (/?entities) is then simply unsectioned.
_RUNTIME_SECTIONS = tuple(int(p) for p in esphome_version.split(".")[:2]) < (2026, 12)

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


def _entity_names() -> dict[str, str]:
    """Every entity's name, by its id (from the final config: names given on the page included)."""
    found = CORE.data.get("viv_entity_names_by_id")
    if found is None:
        found = {}
        stack = [CORE.config]
        while stack:
            node = stack.pop()
            if isinstance(node, dict):
                if isinstance(node.get(CONF_ID), ID) and isinstance(node.get(CONF_NAME), str):
                    found[str(node[CONF_ID].id)] = node[CONF_NAME]
                stack.extend(node.values())
            elif isinstance(node, list):
                stack.extend(node)
        CORE.data["viv_entity_names_by_id"] = found
    return found


def sections() -> list[tuple[str, list[str]]]:
    """The sections of the controller's page and their entities' names, in page order (for
    viv_schedule's /api/sections, which its page uses on every ESPHome version)."""
    found = CORE.data.get("viv_sections", {})
    return [(name, info["names"]) for name, info in sorted(found.items(), key=lambda kv: kv[1]["weight"])]


async def web_section(entity, section, number=None):
    """Shows `entity` in `section` of the device's web page, after what's already there.

    Always recorded for the controller's page (sections()). ESPHome's own entity page gets the
    section too, with web_server version 3 (the only one with sections) before ESPHome 2026.12
    (see _RUNTIME_SECTIONS).
    """
    name = section if number is None else f"{section} {number}"
    recorded = CORE.data.setdefault("viv_sections", {})
    weight = SECTION_ORDER.index(section) * 10 + (number or 0)
    entity_name = _entity_names().get(str(entity))
    if entity_name is not None:
        recorded.setdefault(name, {"weight": weight, "names": []})["names"].append(entity_name)
    ws = CORE.config.get("web_server")
    if not _RUNTIME_SECTIONS or ws is None or ws.get(CONF_VERSION) != 3:
        return
    server = await cg.get_variable(ws[CONF_ID])
    sections = CORE.data.setdefault("viv_web_sections", {})
    if name not in sections:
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
