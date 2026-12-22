# Viv Climate Controller

> [!CAUTION]
> **This is dangerous. You use it entirely at your own risk, and you alone are responsible for
> anything that goes wrong.**
>
> It switches mains electricity and controls things that get hot enough to start a fire, burn, or
> kill an animal. It's a hobby project: not a certified product, not checked by an electrician or a
> test house, and it can have mistakes in its design, its drawings, its software and these pages.
> The authors accept no liability for injury, death, fire, damage or loss, to people, animals or
> property.
>
> - If you aren't competent with mains wiring, don't build it: get a qualified electrician.
> - Never let it be the only protection. Fit a separate thermostat or thermal cut-out that works
>   without it, and a smoke alarm.
> - Test every safety function yourself before an animal depends on it, and again after every
>   update.

ESPHome firmware for a vivarium climate controller: heat lamps on a phase-angle dimmer,
regulated on RS485 temperature/humidity probes, with a self-testing safety cut-out (SCRAM),
schedules, jobs for lights, foggers, rain and anything in Home Assistant, SD card logging and
its own web page. It runs on its own: Home Assistant, Wi-Fi and the internet can all be down and
the vivariums are still controlled and protected.

- **Hardware:** Wemos LOLIN S3 PRO, RobotDyn 4-channel dimmer, XY-MD0x RS485 probes, DS3231 clock,
  DFRobot DFR0251 relays; optional piezo buzzer and optional independent watcher (ESP32-C3).
- **Control:** zones (one or several probes each) and jobs set up on the page, added and removed with no
  rebuild; 4 dimmers linked to zones any-to-any; self-tuning PI per dimmer; per-zone schedules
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
| [Control](docs/control.md) | Zones, dimmers, linking, limits, self-tuning, schedules |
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

## Licence

[MIT](LICENSE): do what you like with it, with no warranty and no liability of any kind.

- **ESPHome** has its own licence: its C++ is GPLv3, the rest MIT. None of it is in this repository,
  but a compiled firmware contains it, so the GPLv3 applies if you give someone else a firmware file.
- **The page's font**, Atkinson Hyperlegible Next, is under the SIL Open Font License
  ([licence text](components/viv_schedule/web/OFL-atkinson-hyperlegible-next.txt)).
- **The page's icons** are from Lucide, under the ISC licence
  ([ISC-lucide.txt](components/viv_schedule/web/ISC-lucide.txt)).
