"""One controller box sensor between the controller and the watcher serves both, whichever has it. Each
test starts both boards afresh, with no box sensor reading on either."""

from __future__ import annotations

import asyncio

import pytest
from test_watcher_link import both_boards, scenario, wait_link


@pytest.fixture
def boards(tmp_path_factory):
    with both_boards(tmp_path_factory) as w:
        yield w


def test_the_watchers_box_sensor_runs_the_fans_and_box_scram(boards):
    async def steps(controller, watcher):
        controller.switch("Independent watcher fitted", True)
        await wait_link(controller, sync="in_step", wire="ok")
        await controller.wait_state("Box fans", "On (no reading from the box sensor)")
        watcher.set_ha_state("sensor.watcher_box", "30")
        await controller.wait_state("Box fans", "Off (box 30.0 C by the watcher's sensor, on at 40.0 C)", 15)
        await controller.wait_state("Box fans running", False)
        # The controller's own comes first once it reads.
        await controller.fake("box", 45)
        await controller.wait_state("Box fans", "On (box 45.0 C, off at 37.0 C)", 15)
        # Goes quiet: after two minutes the watcher's stands in again, and trips SCRAM like its own.
        await controller.fake("box", 0, False)
        for t in range(150):
            watcher.set_ha_state("sensor.watcher_box", str(61 + t % 2))
            if "box SCRAM" in str(controller.states.get("SCRAM reason")):
                break
            await asyncio.sleep(1)
        assert "by the watcher's sensor (box SCRAM at 60.0 C)" in controller.states["SCRAM reason"]

    scenario(steps)


def test_the_controllers_box_sensor_cuts_at_the_watchers_cut_off(boards):
    async def steps(controller, watcher):
        controller.switch("Independent watcher fitted", True)
        controller.number("Watcher box cut-off", 50)
        await wait_link(controller, sync="in_step", wire="ok")
        await controller.fake("box", 49)
        await asyncio.sleep(10)
        assert watcher.states["Watcher tripped"] is False
        # By Wi-Fi too, with the wire down.
        boards.to_watcher = boards.to_controller = False
        await wait_link(controller, wifi=True)
        await controller.fake("box", 51)
        await watcher.wait_state("Watcher tripped", True, 20)
        assert str(watcher.states["Watcher state"]).startswith("Cut: Controller box at 51.0 C (watcher cut-off 50.0 C)")

    scenario(steps)
