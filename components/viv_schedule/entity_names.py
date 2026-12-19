"""Home Assistant's heater and aux relay entities, named after what they're called on the page.

A heater's or aux relay's entities are named after it in YAML ("Heater 2 mode", "Aux 1 relay").
ESPHome fixes entity names when the firmware is built, so with `ha_entities_from:` the build reads
the names given on the page (GET /api/lists, the same read as the zones' and jobs' entities) and,
in final validation (before any code is made), renames every entity whose name starts with a
heater's or relay's own name: "Heater 2 mode" becomes "Basking lamp mode".

Either way, the controller is told each one's entity names, so its page finds them by name (from
ESPHome 2026.12 the web page's sections, which it used before, aren't made at all).
"""

import re

import esphome.codegen as cg
from esphome.core import CORE, ID

# The heaters and relays named on the page, and every entity of theirs: CORE.data key.
DATA_KEY = "viv_entity_names"
AUX = re.compile(r"^Aux \d+$")


def renamed_from(lists: dict) -> dict[str, str]:
    """Own name -> the name given on the page, for each heater and aux relay that has one."""
    named = {}
    for item in [*lists.get("heaters", []), *lists.get("relays", [])]:
        own, label = item.get("name"), item.get("label")
        if isinstance(own, str) and isinstance(label, str) and label and label != own:
            named[own] = label
    return named


def _is_entity(node: dict) -> bool:
    found = node.get("id")
    return (
        isinstance(found, ID)
        and isinstance(node.get("name"), str)
        and found.type is not None
        and found.type.inherits_from(cg.EntityBase)
    )


def _entity_dicts(node):
    """Every entity's config in `node`, however deep (a component's own entities are nested)."""
    if isinstance(node, dict):
        if _is_entity(node):
            yield node
        for value in node.values():
            yield from _entity_dicts(value)
    elif isinstance(node, list):
        for value in node:
            yield from _entity_dicts(value)


def _owner(name: str, owners: list[str]) -> str | None:
    """The heater or relay `name` belongs to ("Heater 2 mode" -> "Heater 2"), or None."""
    return next((own for own in owners if name == own or name.startswith(own + " ")), None)


def rename(full_config, owners: list[str], named: dict[str, str]) -> dict[str, dict]:
    """Renames the owners' entities in `full_config` (in place) after `named`. Returns, for each
    owner, its name in Home Assistant now ("prefix") and its entities' names ("entities")."""
    found = {own: {"prefix": named.get(own, own), "entities": []} for own in owners}
    # viv_schedule's own entities (a zone's or job's) are never a heater's or relay's, even for a
    # zone called "Heater 1".
    others = {key: value for key, value in dict(full_config).items() if key != "viv_schedule"}
    for conf in _entity_dicts(others):
        own = _owner(conf["name"], owners)
        if own is None:
            continue
        if own in named:
            conf["name"] = named[own] + conf["name"][len(own) :]
        found[own]["entities"].append(conf["name"])
    return found


def owners_of(config: dict, heaters_key: str, relays_key: str) -> list[str]:
    """viv_schedule's heaters, and its relays that are aux relays ("Aux 1"), by their own names."""
    heaters = [h["name"] for h in config.get(heaters_key, [])]
    aux = [r["name"] for r in config.get(relays_key, []) if AUX.match(r["name"])]
    return heaters + aux


def store(found: dict[str, dict]) -> None:
    CORE.data[DATA_KEY] = found


def stored() -> dict[str, dict]:
    return CORE.data.get(DATA_KEY, {})
