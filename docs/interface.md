# The web page and Home Assistant

## On-device UI (no Home Assistant or internet needed)

- `http://viv-controller.local/schedule`:
  - per-zone schedule editor
  - live 24 h preview of the target curve, with min/max lines and a "now" marker
  - today's actual temperature and recorded target overlaid on the plan
  - last-24 h history of temperature, target and every heater's output
  - "Copy to all zones" button
  - long-term graphs and search from the SD card (below)
  - the jobs list and job editor (see [jobs.md](jobs.md))
- `http://viv-controller.local/`: every other control and setting (modes, links, limits, manual outputs, PID tuning, aux relays, SCRAM reset).

**Login:** every page and API on the device (`/`, `/schedule`, `/api/*`, `/logs`) asks for the username and password set as `web_username` / `web_password` in your secrets (the ESPHome instance's, or `packages/standalone/secrets.yaml`). It uses digest authentication, so the password is never sent over the network in plain form. Home Assistant uses its own encrypted API key and isn't affected. The fallback Wi-Fi access point has its own password.

The graphs use the last 24 h, kept in RAM at 1-minute resolution, so they reset on reboot. Long-term records go to the SD card (see [logging.md](logging.md)).

## Home Assistant (out of the box)

Adopt the device through the ESPHome integration in the HA UI. No YAML is needed in HA. You get:
- every zone's temperature, humidity and **current target** as sensors, so HA history graphs show target against actual automatically
- heater outputs, modes, links, limits, PID settings, aux relays, SCRAM state and reason, and all alarms
- a **Heater N PID** climate entity per heater

Two actions are callable from automations, scripts, or Developer tools → Actions:

| Action | Data |
|---|---|
| `esphome.viv_controller_set_zone_schedule` | `zone: 1`, `schedule: "07:30=34/ease-in/90;19:30=24/smooth/90"` |
| `esphome.viv_controller_set_heater_links` | `heater: 2`, `zones: [1, 3]` |

These work as soon as the device is adopted; no extra HA setting is needed.

Every alarm also appears in one text entity, **"Alarms"** ("None" when all is well), and the "Any alarm" binary sensor.
