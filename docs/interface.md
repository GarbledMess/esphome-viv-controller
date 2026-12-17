# The web page and Home Assistant

## On-device UI (no Home Assistant or internet needed)

Both pages are served from the controller itself, so they work with no internet. The `/schedule`
page is dark by default; its **Light mode** button switches it (the choice is remembered in that
browser). The `/` page is ESPHome's own: it follows the browser's or phone's dark setting, and its
sun-and-moon button switches it until the page is reloaded. ESPHome doesn't offer a way to make it
start dark.

- `http://viv-controller.local/schedule`, the controller's own page, in four views (each has its own address, e.g. `/schedule#tests`, so a bookmark opens it):
  - **Header**, on every view: device time, a status pill (All OK, the number of alarms, or SCRAM tripped; hover for the list), the theme button and a link to `/`. When SCRAM has tripped, a banner gives the reason and a **Reset SCRAM** button.
  - **Zones**: one tile per zone (temperature, target, and where it sits between the zone's min and max); pick one to see today's schedule against the actual temperature and recorded target, the lamp outputs, the schedule editor (with "Copy to all zones"), the last 24 h, and long-term graphs and search from the SD card.
  - **Jobs**: the jobs list and job editor (see [jobs.md](jobs.md)).
  - **Tests**: every check the controller runs on itself, each with a one-paragraph explanation, whether it has found anything, and its settings, which save as you change them (see [safety.md](safety.md#the-tests-settings)).
  - **Logs**: the SD card and its files, relay use, and recent events.
  - It works from a phone: on narrow screens tables become stacked rows, and nothing runs off the side (a page test checks every view at 320–1440 px wide).
- `http://viv-controller.local/`: every other control and setting, in sections: **Status** (SCRAM, alarms, reset, silence), one section per **zone** and per **heater**, **Aux relays**, **Jobs**, **Settings**, and **Self-tests and logging**.

On `/schedule`, a dotted underline means there's an explanation: hover over it, or tap or tab to it. The type is Atkinson Hyperlegible Next (SIL Open Font License), stored on the controller.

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
