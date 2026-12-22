"""components/viv_schedule/ha_items.py: the build reads the controller's zone and job lists for
Home Assistant's per-item entities, keeps a copy, and falls back to it (or to none)."""

from __future__ import annotations

import importlib.util
import json
from pathlib import Path

import pytest

esphome_core = pytest.importorskip("esphome.core")
ROOT = Path(__file__).resolve().parents[2]

LISTS = {
    "fingerprint": 123,
    "zones": [{"id": 1, "name": "Hot end"}, {"id": 4, "name": "Basking"}],
    "jobs": [{"id": 2, "name": "Lights"}, {"id": 7, "name": "Lights"}],
}


@pytest.fixture
def ha_items(tmp_path):
    spec = importlib.util.spec_from_file_location("ha_items", ROOT / "components" / "viv_schedule" / "ha_items.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    core = esphome_core.CORE
    core.config_path = tmp_path / "viv.yaml"
    core.name = "viv"
    yield module
    core.reset()


SOURCE = {"host": "viv.invalid", "username": "", "password": "", "timeout": None}


def test_reads_the_lists_and_keeps_a_copy(ha_items, monkeypatch):
    monkeypatch.setattr(ha_items, "fetch_lists", lambda source: LISTS)
    assert ha_items.read_lists(SOURCE) == LISTS
    assert json.loads(ha_items.cache_path().read_text()) == LISTS


def test_unreachable_uses_the_copy_then_nothing(ha_items, monkeypatch):
    def down(source):
        raise OSError("no route to host")

    monkeypatch.setattr(ha_items, "fetch_lists", down)
    assert ha_items.read_lists(SOURCE) is None  # no copy yet: no per-item entities
    ha_items.cache_path().parent.mkdir(parents=True, exist_ok=True)
    ha_items.cache_path().write_text(json.dumps(LISTS))
    assert ha_items.read_lists(SOURCE) == LISTS
    ha_items.cache_path().write_text('{"zones": "nonsense"}')
    assert ha_items.read_lists(SOURCE) is None  # a broken copy isn't used


def test_entities_by_name_bound_to_ids_with_unique_names(ha_items):
    identity = lambda config: config  # noqa: E731 (the entity schemas need a full ESPHome config)
    zones, jobs, probes = ha_items.item_configs(LISTS, identity, identity, identity)
    assert probes == []  # older firmware lists none
    assert [z["item"] for z in zones] == [1, 4]
    assert zones[1]["temperature"] == {"name": "Basking temperature"}
    assert [j["item"] for j in jobs] == [2, 7]
    assert jobs[0]["running"] == {"name": "Lights running"}
    assert jobs[1]["running"] == {"name": "Lights (job 7) running"}  # a second job with the same name


def test_probe_entities_by_name_bound_to_addresses(ha_items):
    identity = lambda config: config  # noqa: E731
    lists = {
        **LISTS,
        "probes": [{"id": 5, "name": "Cool side"}, {"id": 8, "name": "Basking"}, {"id": 9, "name": "Probe 9"}],
    }
    _, _, probes = ha_items.item_configs(lists, identity, identity, identity)
    assert [p["item"] for p in probes] == [5, 8, 9]
    assert probes[0]["temperature"] == {"name": "Cool side temperature"}
    assert probes[1]["humidity"] == {"name": "Basking (probe 8) humidity"}  # there's a zone called that
    assert probes[2]["temperature"] == {"name": "Probe 9 temperature"}
