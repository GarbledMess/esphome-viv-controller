"""components/viv_schedule/entity_names.py: Home Assistant's heater and aux relay entities take the
names given on the page, renamed in the final config before any code is made."""

from __future__ import annotations

import importlib.util
from pathlib import Path

import pytest

pytest.importorskip("esphome.core")
from esphome.components import number, select, sensor
from esphome.core import ID

ROOT = Path(__file__).resolve().parents[2]
LISTS = {
    "heaters": [{"name": "Dimmer 1", "label": "Basking lamp"}, {"name": "Dimmer 2", "label": "Dimmer 2"}],
    "relays": [{"name": "SCRAM", "label": "SCRAM"}, {"name": "Relay 1", "label": "Fogger"}],
}


@pytest.fixture
def entity_names():
    path = ROOT / "components" / "viv_schedule" / "entity_names.py"
    spec = importlib.util.spec_from_file_location("entity_names", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ent(id_: str, kind, name: str) -> dict:
    return {"id": ID(id_, is_declaration=True, type=kind), "name": name}


def config() -> dict:
    return {
        "select": [ent("h1_mode", select.Select, "Dimmer 1 mode"), ent("h10_mode", select.Select, "Dimmer 10 mode")],
        "number": [ent("h2_kp", number.Number, "Dimmer 2 PID Kp")],
        # A component's own entities, nested; and viv_schedule's heater list, which isn't one.
        "viv_control": {"heaters": [{"output": ent("h1_out", sensor.Sensor, "Dimmer 1 output")}]},
        "viv_schedule": {
            "heaters": [{"name": "Dimmer 1"}],
            "relays": [{"name": "Relay 1"}],
            "ha_zones": [{"temperature": ent("z9_t", sensor.Sensor, "Dimmer 1 temperature")}],  # a zone so named
        },
        "switch": [ent("aux1_relay", sensor.Sensor, "Relay 1 state")],
    }


def test_only_names_given_on_the_page_are_used(entity_names):
    assert entity_names.renamed_from(LISTS) == {"Dimmer 1": "Basking lamp", "Relay 1": "Fogger"}
    assert entity_names.renamed_from({}) == {}  # a copy from before names: nothing renamed


def test_names_read_from_a_controller_still_on_the_old_firmware(entity_names):
    old = {"heaters": [{"name": "Heater 1", "label": "Basking lamp"}], "relays": [{"name": "Aux 2", "label": "Fogger"}]}
    assert entity_names.renamed_from(old) == {"Dimmer 1": "Basking lamp", "Relay 2": "Fogger"}


def test_a_named_heaters_and_relays_entities_are_renamed_and_listed(entity_names):
    conf = config()
    owners = ["Dimmer 1", "Dimmer 2", "Relay 1"]
    found = entity_names.rename(conf, owners, entity_names.renamed_from(LISTS))
    assert conf["select"][0]["name"] == "Basking lamp mode"
    assert conf["viv_control"]["heaters"][0]["output"]["name"] == "Basking lamp output"
    assert conf["switch"][0]["name"] == "Fogger state"
    assert conf["select"][1]["name"] == "Dimmer 10 mode"  # not heater 1's
    assert conf["number"][0]["name"] == "Dimmer 2 PID Kp"  # heater 2 has no name of its own
    assert conf["viv_schedule"]["heaters"][0]["name"] == "Dimmer 1"  # its own name, not an entity
    assert conf["viv_schedule"]["ha_zones"][0]["temperature"]["name"] == "Dimmer 1 temperature"  # a zone's
    assert found["Dimmer 1"] == {"prefix": "Basking lamp", "entities": ["Basking lamp mode", "Basking lamp output"]}
    assert found["Dimmer 2"] == {"prefix": "Dimmer 2", "entities": ["Dimmer 2 PID Kp"]}
    assert found["Relay 1"] == {"prefix": "Fogger", "entities": ["Fogger state"]}


def test_owners_are_the_heaters_and_only_the_aux_relays(entity_names):
    conf = {"heaters": [{"name": "Dimmer 1"}], "relays": [{"name": "SCRAM"}, {"name": "Relay 1"}, {"name": "Relay 2"}]}
    assert entity_names.owners_of(conf, "heaters", "relays") == ["Dimmer 1", "Relay 1", "Relay 2"]
