"""The controller and the watcher, both as built for the PC, talking over a wire the tests can cut
in either direction, with Wi-Fi (this PC's loopback) to fall back on."""

from __future__ import annotations

import asyncio
from contextlib import contextmanager
import os
from pathlib import Path
import pty
import select
import threading
import tty

import pytest
from test_host import state_json

from harness import HERE, FakeHomeAssistant, start_device

CONTROLLER_PORT = 6059
WATCHER_PORT = 6060
WIRE_WARNING = "Watcher's wire is failing: using Wi-Fi instead"
NO_CONTACT = "No contact with the watcher, by wire or Wi-Fi"


def built(name: str) -> Path:
    path = HERE / f".esphome/build/{name}/.pioenvs/{name}/program"
    if not path.exists():
        pytest.fail(f"host build not found at {path} (esphome compile tests/integration/{name[4:]}.yaml)")
    return path


def port_at(path: str) -> int:
    """A serial port at `path` for a program to open; returns our end of it."""
    ours, theirs = pty.openpty()
    tty.setraw(ours)
    tty.setraw(theirs)
    Path(path).unlink(missing_ok=True)
    Path(path).symlink_to(os.ttyname(theirs))
    return ours


class Wire:
    """Passes bytes between the two programs' serial ports, each way only while it isn't cut."""

    def __init__(self) -> None:
        self.controller = port_at("/tmp/viv-link-controller")
        self.watcher = port_at("/tmp/viv-link-watcher")
        self.bus = port_at("/tmp/viv-link-bus")
        self.to_watcher = True  # pin 42 -> C3 7
        self.to_controller = True  # C3 10 -> pin 18
        self.done = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self) -> None:
        while not self.done:
            for fd in select.select([self.controller, self.watcher], [], [], 0.2)[0]:
                data = os.read(fd, 4096)
                if fd == self.controller and self.to_watcher:
                    os.write(self.watcher, data)
                elif fd == self.watcher and self.to_controller:
                    os.write(self.controller, data)


@contextmanager
def both_boards(tmp_path_factory):
    """Both programs running from empty settings, and the wire between them."""
    programs = [(built("viv-link-controller"), CONTROLLER_PORT), (built("viv-link-watcher"), WATCHER_PORT)]
    w = Wire()
    running = []
    for program, port in programs:
        tmp = tmp_path_factory.mktemp(program.name + str(port))
        running.append(start_device(tmp / "prefs", tmp / "device.log", program, port))
    yield w
    for proc in running:
        proc.terminate()
        proc.wait(timeout=10)
    w.done = True


@pytest.fixture(scope="module")
def wire(tmp_path_factory):
    with both_boards(tmp_path_factory) as w:
        yield w


async def wait_link(ha: FakeHomeAssistant, timeout: float = 40, **want) -> dict:
    """Waits for /api/state's "watcher" to have `want`."""
    now: dict = {}
    for _ in range(int(timeout)):
        ha.logs.clear()
        now = (await state_json(ha))["watcher"]
        if all(now.get(k) == v for k, v in want.items()):
            return now
        await asyncio.sleep(1)
    raise AssertionError(f"wanted {want}, last {now}")


def alarms(ha: FakeHomeAssistant) -> str:
    return ha.states.get("Alarms") or ""


async def wait_alarm(ha: FakeHomeAssistant, text: str, there: bool = True, timeout: float = 40) -> None:
    await ha.wait_for(lambda: (text in alarms(ha)) == there, timeout, f"alarm {text!r} {'on' if there else 'off'}")


async def proof_test(controller: FakeHomeAssistant, watcher: FakeHomeAssistant) -> None:
    """The controller asks the watcher to open, then to close again."""
    controller.switch("Link proof test", True)
    await watcher.wait_for(
        lambda: "test" in str(watcher.states.get("Watcher state")).lower(), 10, "the watcher to open"
    )
    controller.switch("Link proof test", False)
    await watcher.wait_for(
        lambda: "test" not in str(watcher.states.get("Watcher state")).lower(), 10, "the watcher to close"
    )


def scenario(steps) -> None:
    async def run() -> None:
        async with FakeHomeAssistant(CONTROLLER_PORT) as controller, FakeHomeAssistant(WATCHER_PORT) as watcher:
            await steps(controller, watcher)

    asyncio.run(run())


def test_by_wire_with_no_warning(wire):
    async def steps(controller, watcher):
        controller.switch("Independent watcher fitted", True)
        await wait_link(controller, sync="in_step", wire="ok", wifi=False)
        await watcher.wait_state("Watcher hears the controller", True)
        await proof_test(controller, watcher)
        assert WIRE_WARNING not in alarms(controller)

    scenario(steps)


@pytest.mark.parametrize(
    ("to_watcher", "to_controller", "fault"),
    [(False, True, "deaf"), (True, False, "silent"), (False, False, "silent")],
    ids=["pin 42 to C3 7 cut", "C3 10 to pin 18 cut", "both cut"],
)
def test_wifi_takes_over_and_says_so(wire, to_watcher, to_controller, fault):
    async def steps(controller, watcher):
        wire.to_watcher, wire.to_controller = to_watcher, to_controller
        await wait_link(controller, wire=fault, wifi=True, sync="in_step")
        await wait_alarm(controller, WIRE_WARNING)
        await watcher.wait_state("Watcher hears the controller", to_watcher)
        await proof_test(controller, watcher)
        # New settings get there too.
        before = (await wait_link(controller, sync="in_step"))["zones"][2]["cut_off"]
        controller.number("SCRAM margin above zone max", {"deaf": 8, "silent": 7 if to_watcher else 6}[fault])
        await asyncio.sleep(12)
        zone = (await wait_link(controller, sync="in_step", wifi=True))["zones"][2]
        assert zone["cut_off"] != before
        applied = [p["applied"] for p in zone["probes"]]
        assert applied == [zone["cut_off"]] * len(applied), "what the watcher itself says it holds, for each probe"
        # And Reset, exactly once.
        watcher.logs.clear()
        await controller.fake("watcher_reset")
        await watcher.wait_log("Trip reset by user", 10)
        await asyncio.sleep(5)
        assert sum("Trip reset by user" in line for line in watcher.logs) == 1
        assert WIRE_WARNING in alarms(controller), "it's still on Wi-Fi: the warning stays"

    scenario(steps)


def test_the_mended_wire_is_used_again(wire):
    async def steps(controller, watcher):
        wire.to_watcher = wire.to_controller = True
        await wait_link(controller, wire="ok", wifi=False, sync="in_step")
        await watcher.wait_state("Watcher hears the controller", True)
        await wait_alarm(controller, WIRE_WARNING, there=False, timeout=90)

    scenario(steps)
