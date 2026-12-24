"""Settings stored by firmware that called the dimmers "Heater 1" and the relays "Aux 1" carry over,
and so does a setting whose entity has been renamed since (as naming a dimmer on the page and
rebuilding does)."""

from __future__ import annotations

import asyncio
import struct

import pytest
from test_host import state_json

from harness import FakeHomeAssistant, binary, start_device

AUTO = 1
OFF, ON, JOBS = 0, 1, 2
KEPT_MAGIC = 0x4B505431  # kept_settings.cpp


def fnv1(data: bytes) -> int:
    """ESPHome's fnv1_hash: what it stores a setting under."""
    h = 2166136261
    for b in data:
        h = (h * 16777619 & 0xFFFFFFFF) ^ b
    return h


def object_id(name: str) -> bytes:
    """As ESPHome before 2026.12 made its keys from a name."""
    return "".join(c if c.isalnum() or c in "-_" else "_" for c in name.lower().replace(" ", "_")).encode()


def option(index: int) -> bytes:
    return struct.pack("<Q", index)  # a select's: size_t on this PC


def number(value: float) -> bytes:
    return struct.pack("<f", value)


STORED = {
    fnv1(object_id("Heater 1 mode")): option(AUTO),
    fnv1(b"Heater 2 mode"): option(AUTO),
    fnv1(object_id("Heater 1 PID Kp")): number(0.25),
    fnv1(object_id("Aux 3 mode")): option(ON),
    # Kept by this firmware, when dimmer 3 went by another name; and something older under the name it has now.
    fnv1(b"viv_kept_v1_dimmer3.mode"): struct.pack("<IIf", KEPT_MAGIC, fnv1(b"Cool end mode"), AUTO),
    fnv1(b"Dimmer 3 mode"): option(OFF),
}


@pytest.fixture
def updated(tmp_path):
    if not binary().exists():
        pytest.fail(f"host build not found at {binary()}")
    prefs = tmp_path / "prefs"
    prefs.mkdir()
    records = b"".join(struct.pack("<IB", k, len(v)) + v for k, v in STORED.items())
    (prefs / "viv-host-test.prefs").write_bytes(records)
    proc = start_device(prefs, tmp_path / "device.log")
    yield
    proc.terminate()
    proc.wait(timeout=10)


def test_settings_carry_over_to_the_new_names(updated):
    async def scenario():
        async with FakeHomeAssistant() as ha:
            await ha.wait_state("Dimmer 1 mode", "Auto")
            await ha.wait_state("Dimmer 2 mode", "Auto")
            await ha.wait_state("Dimmer 3 mode", "Auto")  # the last value it had under its other name
            await ha.wait_state("Dimmer 4 mode", "Off")  # nothing stored: the default
            await ha.wait_state("Dimmer 1 PID Kp", 0.25)
            await ha.wait_state("Relay 3 mode", "On")
            await ha.wait_state("Relay 1 mode", "Jobs")

    asyncio.run(scenario())


def test_the_danger_warning_once_read_stays_read_after_a_restart(tmp_path):
    prefs = tmp_path / "prefs"
    prefs.mkdir()

    async def read_now(accept: bool) -> bool:
        async with FakeHomeAssistant() as ha:
            if accept:
                assert (await state_json(ha))["warning_read"] is False
                await ha.fake("warning", 0, True)
                await asyncio.sleep(1)  # stored on the main loop's next turn
            return (await state_json(ha))["warning_read"]

    for accept in (True, False):  # the second start only has what the first one stored
        proc = start_device(prefs, tmp_path / "device.log")
        try:
            assert asyncio.run(read_now(accept)) is True
        finally:
            proc.kill()  # as a power cut: nothing more is saved on the way out
            proc.wait(timeout=10)
