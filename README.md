# Viv Climate Controller

ESPHome firmware for a vivarium climate controller: heat lamps on a phase-angle dimmer,
regulated on RS485 temperature/humidity probes, with a self-testing safety cut-out (SCRAM),
schedules, jobs for lights, foggers, rain and anything in Home Assistant, SD card logging and
its own web page. It runs on its own: Home Assistant, Wi-Fi and the internet can all be down and
the vivariums are still controlled and protected.

- **Hardware:** Wemos LOLIN S3 PRO, RobotDyn 4-channel dimmer, XY-MD0x RS485 probes, DS3231 clock,
  DFRobot DFR0251 relays; optional piezo buzzer and optional independent watcher (ESP32-C3).
- **Control:** zones (one per probe) and jobs set up on the page, added and removed with no
  rebuild; 4 heaters linked to zones any-to-any; self-tuning PI per heater; per-zone schedules
  with ramp styles; min/max limits.
- **Safety:** SCRAM on over-temperature, lost or stuck probes, a dimmer channel stuck on, or the
  watcher; scheduled proof test of the relays (cron, daily by default); lamp checks from the heat itself.

## Quick start

From an **ESPHome instance** (the Device Builder in Home Assistant), keep the name, Wi-Fi, API
key and OTA it gave your device, delete its `esp32:` block, and add:

```yaml
external_components:
  - source: github://GarbledMess/esphome-viv-controller@main

packages:
  viv: github://GarbledMess/esphome-viv-controller/packages/viv-controller.yaml@main
```

plus `web_username` and `web_password` in the instance's secrets. With the **ESPHome command
line** instead, use `packages/standalone/`. Both are explained in
[docs/getting-started.md](docs/getting-started.md), with the commissioning steps.

## Documentation

| | |
|---|---|
| [Getting started](docs/getting-started.md) | Building it (ESPHome instance or command line) and commissioning |
| [Hardware and wiring](docs/hardware.md) | Pin map, mains and power wiring |
| [Design and wiring drawings](docs/design-and-wiring.html) | The full drawing set and design review |
| [Control](docs/control.md) | Zones, heaters, linking, limits, self-tuning, schedules |
| [Safety and self-tests](docs/safety.md) | What trips SCRAM, and what the controller checks in itself |
| [Jobs, sounds and the buzzer](docs/jobs.md) | Lights, foggers, rain, watering, fans, Home Assistant actions, announcements |
| [Web page and Home Assistant](docs/interface.md) | The controller's page, entities and actions |
| [Logging](docs/logging.md) | SD card logs, the log format, `tools/rlog2csv.py` |
| [Independent watcher](docs/watcher.md) | The optional second controller |
| [Development](docs/development.md) | Repository layout, tests and checks |

## Repository

```
components/   ESPHome external components (viv_core logic, viv_control, viv_schedule, viv_watcher)
packages/     ESPHome configuration: the shareable device packages, their parts, and standalone/
docs/         documentation
tests/        unit, end-to-end (host platform), page and tool tests
tools/        rlog2csv.py, and development tooling
```
