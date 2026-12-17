# The web page and Home Assistant

## On-device UI (no Home Assistant or internet needed)

Both pages are served from the controller itself, so they work with no internet. The controller's
own page is at its address: `http://viv-controller.local/` or its IP (`/schedule`, its old address,
redirects there). It is dark by default; its **Light mode** button switches it (the choice is
remembered in that browser). ESPHome's own entity page, every entity in one long list, is at
`/?entities` (the **All entities** button): it follows the browser's or phone's dark setting, and its
sun-and-moon button switches it until the page is reloaded.

The page is in tabs, and each tab, each open item and each part of it has its own address (e.g.
`/#zones/2/history`, `/#heaters/1`, `/#logs/device`), so a bookmark, a reload or Back returns to it.
The tabs work from the keyboard (arrow keys, Home and End). Anything there's more than one of (zones,
heaters, aux relays, jobs, tests, groups of settings) is a list: each item shows a one-line summary
and opens to show or change the rest.

- **Header**, on every tab: device time, a status pill (All OK, the number of alarms, or SCRAM tripped; hover for the list), the theme button and **All entities** (`/?entities`). When SCRAM has tripped, a banner gives the reason and a **Reset SCRAM** button.
- **Overview**: a tile per zone (temperature, target, and where it sits between the zone's min and max; tap one to open it), the controller's status (SCRAM, its reason, alarms, reset and silence), the heaters' outputs, the aux relays and the jobs.
- **Zones**: a list of zones. An open zone has three parts: **Schedule** (today's schedule against the actual temperature and recorded target, its limits and the heaters that heat it, and the schedule editor, with "Copy to all zones"), **History** (the last 24 h, and long-term graphs and search from the SD card) and **Settings** (min, max and the rest of the zone's entities).
- **Heaters**: a list of heaters (output, mode, the zones it heats). Open one for its mode, manual output, the zones it heats (tick boxes named after the zones), tuning and faults.
- **Aux relays**: a list of the relays (on or off, mode, which jobs use it). Open one to set its mode, switch it by hand and see how much it has been used.
- **Jobs**: the jobs that are set up, each with what it does, its status, an on switch and **Run now**. Open one to edit it; **Add job** and **Remove job** (see [jobs.md](jobs.md)).
- **Tests**: every check the controller runs on itself, whether it has found anything; open one for its explanation and settings, which save as you change them (see [safety.md](safety.md#the-tests-settings)).
- **Settings**: every other group of the controller's entities (general settings, self-tests and logging, the controller box if fitted, and the rest), one item per group.
- **Logs**, in four tabs: **Events** (what the controller has done, newest first, with a filter), **Device log** (ESPHome's log, live since the page was opened, newest first, filtered by level and text, with pause and clear; the last 500 lines), **SD card** (the card and its log files) and **Relay use** (switch-ons and on-time of every relay). Each log is a box of its own that scrolls.
- It works from a phone: on narrow screens the tabs wrap onto two rows, tables become stacked rows, and nothing runs off the side (a page test checks every tab at 320–1440 px wide).

A dotted underline means there's an explanation: hover over it, or tap or tab to it. The type is Atkinson Hyperlegible Next (SIL Open Font License), stored on the controller.

**Login:** every page and API on the device (`/`, `/?entities`, `/ui/*`, `/api/*`, `/events`, `/logs`) asks for the username and password set as `web_username` / `web_password` in your secrets (the ESPHome instance's, or `packages/standalone/secrets.yaml`). It uses digest authentication, so the password is never sent over the network in plain form. Home Assistant uses its own encrypted API key and isn't affected. The fallback Wi-Fi access point has its own password.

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
