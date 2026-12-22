"""End-to-end scenarios on the host build (ESPHome host platform) with a simulated vivarium.

The tests run in order against one running controller, as Home Assistant would see it.
"""

from __future__ import annotations

import asyncio
import json
import re

from aioesphomeapi import ClimateMode
import pytest

from harness import FakeHomeAssistant


def run(coro):
    return asyncio.run(coro)


def test_boots_and_heats(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.switch("Automatic PID tuning", False)
            for zone, target in ((1, 30), (2, 30), (3, 28)):  # flat, whatever the time of day
                await ha.action("set_zone_schedule", zone=zone, schedule=f"00:00={target}")
            for h in (1, 2, 3):
                ha.select(f"Dimmer {h} mode", "Auto")
            await ha.wait_state("Output power (SCRAM closed)", True, timeout=40)
            await ha.wait_state("Self-test", "All OK")
            await ha.wait_state("SCRAM reason", "Normal")
            # Zones are the page's list now, with no entities of their own: heater 1 regulates on zone 1.
            await ha.wait_for(lambda: (ha.states.get("Dimmer 1 regulated temperature") or 0) > 25, 60, "zone 1 warming")

    run(scenario())


def test_relay_proof_test(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.press("Run self-test")
            await ha.wait_log("Relay self-test started")
            await ha.wait_log("Relay self-test: SCRAM relay passed", timeout=30)
            await ha.wait_state("Output power (SCRAM closed)", True)

    run(scenario())


def test_a_tune_stops_with_its_dimmer_and_the_pid_turns_back_on(device):
    # Before any job reads Home Assistant: the controller reconnects for those, and modes would miss it.
    async def scenario():
        async with FakeHomeAssistant() as ha:
            modes = []
            pid = ha.by_name["Dimmer 2 PID"].key
            ha.client.subscribe_states(lambda s: modes.append(s.mode) if s.key == pid else None)
            ha.press("Dimmer 2 retune now")
            await ha.wait_state("Dimmer 2 autotune running", True, timeout=40)
            ha.select("Dimmer 2 mode", "Off")
            await ha.wait_state("Dimmer 2 autotune running", False, timeout=20)
            ha.select("Dimmer 2 mode", "Auto")
            await asyncio.sleep(3)
            ha.client.climate_command(pid, mode=ClimateMode.OFF)
            await ha.wait_for(lambda: ClimateMode.OFF in modes, 5, "the PID off")
            await ha.wait_for(lambda: modes[-1] == ClimateMode.HEAT, 10, "the PID on again")

    run(scenario())


def test_job_switches_an_aux_relay(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            await ha.action("set_job", name="Lamp", definition="run=always;do=relay1", enabled=True)
            await ha.wait_state("Relay 1 state", True, timeout=15)
            await ha.wait_log("Lamp on: always")
            ha.select("Relay 1 mode", "Off")
            await ha.wait_state("Relay 1 state", False, timeout=10)
            ha.select("Relay 1 mode", "Jobs")
            await ha.wait_state("Relay 1 state", True, timeout=10)
            await ha.action("remove_job", name="Lamp")  # removed: nothing asks for the relay any more
            await ha.wait_state("Relay 1 state", False, timeout=10)
            await ha.wait_log("Job removed: Lamp")

    run(scenario())


def test_job_calls_home_assistant_and_checks_it_switched(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            await ha.action(
                "set_job", name="Fan", definition="run=when;if=z1t>21;do=ha;entity=fan.viv_fan", enabled=True
            )
            call = await ha.wait_call(
                lambda c: c.service == "homeassistant.turn_on" and dict(c.data).get("entity_id") == "fan.viv_fan",
                20,
                "turn_on for fan.viv_fan",
            )
            assert call.call_id  # asks for confirmation
            ha.set_ha_state("fan.viv_fan", "on")
            await asyncio.sleep(25)  # past the 20 s it has to show
            assert not any("didn't turn on" in line for line in ha.logs), "a feedback fault on the fan job"

    run(scenario())


def test_nothing_is_left_on_when_a_job_changes_or_goes(device):
    """A job pointed at another entity, or removed, switches off what it had on, unless another job wants it."""

    async def scenario():
        async with FakeHomeAssistant() as ha:

            def said(service: str, entity: str) -> bool:
                return any(
                    c.service == f"homeassistant.{service}" and dict(c.data).get("entity_id") == entity
                    for c in ha.calls
                )

            async def job(name: str, entity: str) -> None:
                await ha.action("set_job", name=name, definition=f"run=always;do=ha;entity={entity}", enabled=True)

            await asyncio.sleep(6)  # connected a moment ago: it's sent what the jobs have on first
            await job("One", "switch.a")
            await ha.wait_for(lambda: said("turn_on", "switch.a"), 20, "switch.a on")
            await job("One", "switch.b")
            await ha.wait_for(lambda: said("turn_on", "switch.b"), 20, "switch.b on")
            assert said("turn_off", "switch.a")
            await job("Two", "switch.b")
            await ha.action("remove_job", name="One")
            await ha.wait_log("Job removed: One")
            await asyncio.sleep(3)
            assert not said("turn_off", "switch.b"), "the other job still wants it"
            await ha.action("remove_job", name="Two")
            await ha.wait_for(lambda: said("turn_off", "switch.b"), 20, "switch.b off")

    run(scenario())


def test_a_job_taking_over_an_entity_sends_its_own_setting(device):
    """Day and night set-points on one entity, with nothing to switch off: each is sent, and so is an edit."""

    async def scenario():
        async with FakeHomeAssistant() as ha:

            def sent(value: str) -> bool:
                return any(dict(c.data_template).get("temperature") == value for c in ha.calls)

            async def set_point(name: str, value: str, enabled: bool = True) -> None:
                await ha.action(
                    "set_job",
                    name=name,
                    definition="run=always;do=ha;entity=climate.room;start=climate.set_temperature;stop=none;"
                    f"data=temperature={value}",
                    enabled=enabled,
                )

            await asyncio.sleep(6)
            await set_point("Day", "26")
            await ha.wait_for(lambda: sent("26"), 20, "the day's setting")
            await set_point("Night", "21")
            await ha.wait_for(lambda: sent("21"), 20, "the night's setting")
            await set_point("Night", "22")
            await ha.wait_for(lambda: sent("22"), 20, "the changed setting")
            for name in ("Day", "Night"):
                await ha.action("remove_job", name=name)
            await ha.wait_log("Job removed: Night")

    run(scenario())


def test_job_reads_a_home_assistant_entity(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.set_ha_state("sensor.room_temperature", "19.0")
            await ha.action(
                "set_job", name="Cold", definition="run=when;if=ha:sensor.room_temperature<18;do=relay2", enabled=True
            )
            await ha.wait_for(
                lambda: any(e == "sensor.room_temperature" for e, _ in ha.subscribed),
                20,
                "subscription to the room sensor",
            )
            await asyncio.sleep(2)
            assert ha.states.get("Relay 2 state") is False
            ha.set_ha_state("sensor.room_temperature", "17.5")
            await ha.wait_state("Relay 2 state", True, timeout=10)

            # Changed to another entity's attribute: that's what it reads from then on.
            ha.set_ha_state("climate.viv", "17.0")
            await ha.action(
                "set_job", name="Cold", definition="run=when;if=ha:climate.viv.temperature>18;do=relay2", enabled=True
            )
            await ha.wait_state("Relay 2 state", False, timeout=10)
            await ha.wait_for(
                lambda: ("climate.viv", "temperature") in ha.subscribed, 20, "the attribute's subscription"
            )
            ha.client.send_home_assistant_state("climate.viv", "temperature", "19.0")
            await ha.wait_state("Relay 2 state", True, timeout=10)

    run(scenario())


def test_play_tune_action(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.select("Buzzer", "Jobs only")
            await asyncio.sleep(1)
            await ha.action("play_tune", tune="chime")
            await ha.wait_log("buzz", timeout=5)

    run(scenario())


def test_blown_lamp_is_found_from_the_heat(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.number("Dimmer 1 PID Kp", 0.5)  # tuned gains: full power when it's well short
            ha.number("Dimmer 1 PID Ki", 0.005)
            await ha.fake("blown", 1, True)
            await ha.wait_state("Dimmer 1 lamp or channel fault", True, timeout=240)
            await ha.wait_log("gives no heat")
            assert "Dimmer 1 gives no heat" in ha.states["Alarms"]
            await ha.fake("blown", 1, False)
            await ha.wait_state("Dimmer 1 lamp or channel fault", False, timeout=120)

    run(scenario())


def test_watcher_cut_trips_scram_until_reset(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.switch("Independent watcher fitted", True)
            await asyncio.sleep(5)
            assert ha.states["SCRAM tripped"] is False
            await ha.fake("wtrip", 0, True)
            await ha.wait_state("SCRAM tripped", True, timeout=15)
            await ha.wait_state("SCRAM reason", "Independent watcher cut the power")
            await ha.wait_state("Output power (SCRAM closed)", False)
            await ha.fake("wtrip", 0, False)
            await asyncio.sleep(3)
            assert ha.states["SCRAM tripped"] is True  # latched
            ha.press("SCRAM reset")
            await ha.wait_state("Output power (SCRAM closed)", True, timeout=20)

    run(scenario())


def test_manual_trip_and_set_heater_links(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            ha.press("SCRAM test (trip now)")
            await ha.wait_state("SCRAM tripped", True, timeout=10)
            await ha.wait_state("SCRAM reason", "Manual test trip")
            ha.press("SCRAM reset")
            await ha.wait_state("SCRAM tripped", False, timeout=10)
            await ha.action("set_dimmer_links", dimmer=4, zones=[1, 3])  # zones by id
            await ha.wait_log("Dimmer 4 heats: Zone 1 / Zone 3", timeout=5)
            await ha.action("set_zone_schedule", zone=3, schedule="00:00=26")
            await ha.wait_log("Zone 3 schedule set: 00:00=26/linear/0", timeout=5)

    run(scenario())


def test_box_fans_and_box_scram(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            await ha.fake("box", 45)
            await ha.wait_state("Box fans running", True, timeout=15)
            await ha.fake("box", 30)
            await ha.wait_state("Box fans running", False, timeout=15)
            assert ha.states["Box fans"] == "Off (box 30.0 C, on at 40.0 C)"
            await ha.fake("box", 65)
            await ha.wait_state("SCRAM tripped", True, timeout=15)
            await ha.wait_state("SCRAM reason", "Controller box at 65.0 C (box SCRAM at 60.0 C)")
            await ha.wait_state("Box fans running", True)
            await ha.fake("box", 30)
            await asyncio.sleep(7)
            assert ha.states["SCRAM tripped"] is True  # latched
            ha.press("SCRAM reset")
            await ha.wait_state("SCRAM tripped", False, timeout=10)

    run(scenario())


ANSI = re.compile(r"\x1b\[[0-9;]*m")
PIECE = re.compile(r"json (\d+)/(\d+) (.*)\|$")


STATE, LISTS, HISTORY = 0, 1, 2


async def state_json(ha: FakeHomeAssistant, which: int = STATE) -> dict:
    """/api/state (or /api/lists, /api/history) as the firmware builds it (viv_sim logs it in pieces)."""
    ha.logs.clear()
    await ha.fake("json", which)
    pieces: dict[int, str] = {}

    def complete() -> bool:
        for line in ha.logs:
            if m := PIECE.search(ANSI.sub("", line)):
                pieces[int(m.group(1))] = m.group(3)
                total = int(m.group(2))
        return bool(pieces) and len(pieces) == total

    await ha.wait_for(complete, 10, "/api/state in the log")
    return json.loads("".join(pieces[i] for i in sorted(pieces)))


def test_page_state_has_every_reading(device):
    """The page's /api/state from the real firmware: every number is there (a value set through a
    JsonVariant of a missing key is silently dropped, and the page then can't draw)."""

    async def scenario():
        async with FakeHomeAssistant() as ha:
            state = await state_json(ha)
            for z in state["zones"]:
                for key in ("temp", "humidity", "target", "min", "max"):
                    assert key in z, f"zone {z['name']} has no {key}"
                assert isinstance(z["min"], float | int)
                assert isinstance(z["max"], float | int)
                assert isinstance(z["temp"], float | int), f"zone {z['name']}: its probe answers"
                assert all("t" in p for p in z["points"])
            assert all(isinstance(h["output"], float | int) for h in state["heaters"])
            assert all("hours" in r for r in state["relays"])
            assert "now" in state
            # The watcher's part needs the wire to it, which the host build hasn't: its helpers
            # are covered by tests/python/test_json_helpers.py.
            assert state["watcher"] == {"sync": "none"}

    run(scenario())


def test_a_lost_probe_is_stood_in_for_by_the_zones_other_one(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            zone = (await state_json(ha))["zones"][2]
            assert [p["address"] for p in zone["probes"]] == [4, 5]
            assert zone["temp"] == zone["probes"][0]["temp"], "it follows the hottest"
            await ha.fake("silent", 4, True)
            await ha.wait_for(
                lambda: "Zone 3 probe 4 not reporting (heating on the rest)" in ha.states.get("Alarms", ""), 60, "alarm"
            )
            zone = (await state_json(ha))["zones"][2]
            assert zone["fresh"]
            assert zone["standing_in"]
            assert zone["probes"][0]["temp"] is None
            assert zone["temp"] == zone["probes"][1]["temp"]
            assert ha.states["SCRAM tripped"] is False
            await ha.fake("silent", 4, False)
            await ha.wait_for(lambda: "Zone 3 probe" not in ha.states.get("Alarms", ""), 30, "the alarm to clear")

    run(scenario())


def test_a_probe_calibrated_on_the_page_reads_corrected_everywhere(device):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            for _ in range(20):  # until both have been read
                before = (await state_json(ha))["zones"][2]
                if all(p["temp"] is not None for p in before["probes"]):
                    break
                await asyncio.sleep(1)
            await ha.fake("calibrate", 5, True)
            await ha.wait_log("Probe 5 calibrated: +3.0 C")
            await asyncio.sleep(1.5)  # the page's copy is taken every second
            zone = (await state_json(ha))["zones"][2]
            was, now = ([p["temp"] for p in z["probes"]] for z in (before, zone))
            assert now[1] - was[1] == pytest.approx(3.0, abs=0.6)
            assert now[0] == pytest.approx(was[0], abs=0.6), "the other probe is as it was"
            assert zone["temp"] == max(now), "the zone follows the hottest, corrected"
            await ha.fake("calibrate", 1, True)
            await ha.wait_log("a probe is calibrated once it has an address of its own")
            await ha.fake("calibrate", 5, False)
            await ha.wait_log("Probe 5 calibrated: +0.0 C")

    run(scenario())


def test_each_probe_of_a_zone_with_several_is_kept_and_listed(device):
    """Its own column in the 24 h history, and in the list the Home Assistant entities are made from."""

    async def scenario():
        async with FakeHomeAssistant() as ha:
            listed = (await state_json(ha, LISTS))["probes"]
            assert listed == [{"id": 4, "name": "Probe 4"}, {"id": 5, "name": "Probe 5"}]
            for _ in range(8):  # a row a minute
                history = await state_json(ha, HISTORY)
                if history["rows"] and history["rows"][-1][-1] is not None:
                    break
                await asyncio.sleep(10)
            assert history["probes"] == [4, 5]
            row = history["rows"][-1]
            assert len(row) == 1 + len(history["names"]) + 2
            zone = row[1 + history["names"].index("Zone 3 temperature")]
            assert zone == max(row[-2:]), "the zone follows the hottest"

    run(scenario())


def test_a_dimmer_named_on_the_page_is_called_that(device):
    """The name given to a dimmer is kept, used in the log and alarms, and in /api/state."""

    async def scenario():
        async with FakeHomeAssistant() as ha:
            await ha.fake("name", 1, True)
            await ha.wait_log("Renamed: Dimmer 1 is now Basking lamp")
            state = await state_json(ha)
            assert state["heaters"][0]["label"] == "Basking lamp"
            assert state["heaters"][0]["name"] == "Dimmer 1"  # its entities keep their names
            await ha.fake("name", 1, False)
            await ha.wait_log("Renamed: Basking lamp is now Dimmer 1")

    run(scenario())
