"""Talks to the host build the way Home Assistant does (aioesphomeapi)."""

from __future__ import annotations

import asyncio
from collections.abc import Callable
import os
from pathlib import Path
import socket
import subprocess
import time

from aioesphomeapi import APIClient, LogLevel

HERE = Path(__file__).resolve().parent
DEFAULT_BINARY = HERE / ".esphome/build/viv-host-test/.pioenvs/viv-host-test/program"
PORT = 6057


def binary() -> Path:
    return Path(os.environ.get("VIV_HOST_BINARY", DEFAULT_BINARY))


def start_device(prefdir: Path, log_path: Path, program: Path | None = None, port: int = PORT) -> subprocess.Popen:
    """Starts the host build with empty stored settings and waits for its API port."""
    env = dict(os.environ, ESPHOME_PREFDIR=str(prefdir))
    log = open(log_path, "w")  # noqa: SIM115 (closed with the process)
    proc = subprocess.Popen([str(program or binary())], stdout=log, stderr=subprocess.STDOUT, env=env)
    deadline = time.time() + 30
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.5):
                return proc
        except OSError:
            time.sleep(0.2)
    proc.kill()
    raise RuntimeError("host build didn't open its API port")


class FakeHomeAssistant:
    """Connects, records states, logs and action calls, and answers action calls."""

    def __init__(self, port: int = PORT) -> None:
        self.port = port
        self.client = APIClient("127.0.0.1", port, None)
        self.by_name: dict[str, object] = {}
        self.services: dict[str, object] = {}
        self.states: dict[str, object] = {}
        self.logs: list[str] = []
        self.calls: list[object] = []
        self.subscribed: list[tuple[str, str | None]] = []
        self.ha_states: dict[str, str] = {}
        self.failing_entities: set[str] = set()
        self.reconnects = 0
        self.closing = False

    async def __aenter__(self) -> FakeHomeAssistant:
        self.closing = False
        await self._connect()
        return self

    async def _on_stop(self, expected: bool) -> None:
        # The device drops the connection to make Home Assistant re-read what it subscribes to;
        # Home Assistant reconnects at once, and so do we.
        if self.closing or expected:
            return
        self.reconnects += 1
        for _ in range(50):
            try:
                self.client = APIClient("127.0.0.1", self.port, None)
                await self._connect()
                return
            except Exception:
                await asyncio.sleep(0.2)

    async def _connect(self) -> None:
        await self.client.connect(on_stop=self._on_stop, login=True)
        entities, services = await self.client.list_entities_services()
        self.by_name = {e.name: e for e in entities}
        self.services = {s.name: s for s in services}
        by_key = {e.key: e.name for e in entities}

        def on_state(state) -> None:
            name = by_key.get(state.key)
            if name is not None:
                self.states[name] = getattr(state, "state", None)

        def on_log(msg) -> None:
            self.logs.append(msg.message.decode(errors="replace"))

        def on_call(call) -> None:
            self.calls.append(call)
            if call.call_id:
                entity = dict(call.data).get("entity_id", "")
                ok = entity not in self.failing_entities
                self.client.send_homeassistant_action_response(
                    call.call_id, ok, "" if ok else f"Entity {entity} not found"
                )

        def on_state_sub(entity_id: str, attribute: str | None) -> None:
            self.subscribed.append((entity_id, attribute))
            if entity_id in self.ha_states:
                self.client.send_home_assistant_state(entity_id, attribute or None, self.ha_states[entity_id])

        self.client.subscribe_states(on_state)
        self.client.subscribe_logs(on_log, log_level=LogLevel.LOG_LEVEL_INFO)
        self.client.subscribe_home_assistant_states_and_services(on_state, on_call, on_state_sub)

    async def __aexit__(self, *exc) -> None:
        self.closing = True
        await self.client.disconnect()

    # --- Commands ---
    def press(self, name: str) -> None:
        self.client.button_command(self.by_name[name].key)

    def switch(self, name: str, on: bool) -> None:
        self.client.switch_command(self.by_name[name].key, on)

    def select(self, name: str, option: str) -> None:
        self.client.select_command(self.by_name[name].key, option)

    def number(self, name: str, value: float) -> None:
        self.client.number_command(self.by_name[name].key, value)

    def text(self, name: str, value: str) -> None:
        self.client.text_command(self.by_name[name].key, value)

    async def action(self, service: str, /, **data) -> None:
        await self.client.execute_service(self.services[service], data)

    async def fake(self, what: str, heater: int = 0, flag: bool = True) -> None:
        await self.action("fake", what=what, heater=heater, flag=flag)

    def set_ha_state(self, entity_id: str, state: str) -> None:
        """Home Assistant's state for an entity the device watches."""
        self.ha_states[entity_id] = state
        if any(e == entity_id for e, _ in self.subscribed):
            self.client.send_home_assistant_state(entity_id, None, state)

    # --- Waiting ---
    async def wait_for(self, check: Callable[[], bool], timeout: float, what: str) -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if check():
                return
            await asyncio.sleep(0.2)
        raise AssertionError(f"timed out after {timeout:.0f} s waiting for {what}")

    async def wait_state(self, name: str, value, timeout: float = 30) -> None:
        await self.wait_for(
            lambda: self.states.get(name) == value, timeout, f"{name} = {value!r} (is {self.states.get(name)!r})"
        )

    async def wait_log(self, part: str, timeout: float = 30) -> None:
        await self.wait_for(lambda: any(part in line for line in self.logs), timeout, f"log '{part}'")

    async def wait_call(self, check: Callable[[object], bool], timeout: float, what: str) -> object:
        await self.wait_for(lambda: any(check(c) for c in self.calls), timeout, what)
        return next(c for c in self.calls if check(c))
