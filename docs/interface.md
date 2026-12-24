# The web page and Home Assistant

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

## On-device UI (no Home Assistant or internet needed)

Both pages are served from the controller itself, so they work with no internet. The controller's
own page is at its address: `http://viv-controller.local/` or its IP (`/schedule`, its old address,
redirects there). It is dark by default; its **Light mode** button switches it (the choice is
remembered in that browser). ESPHome's own entity page, every entity in one long list, is at
`/?entities=1` (the **ESPHome page** button): it follows the browser's or phone's dark setting, and its
sun-and-moon button switches it until the page is reloaded.

The page is in tabs, and each tab, each open item and each part of it has its own address (e.g.
`/#zones/2/history`, `/#dimmers/1`, `/#logs/device`), so a bookmark, a reload or Back returns to it.
The tabs work from the keyboard (arrow keys, Home and End). Anything there's more than one of (zones,
dimmers, relays, jobs, tests, groups of settings) is a list: each item shows a one-line summary
and opens to show or change the rest.

- **Header**, on every tab: device time, a status pill (All OK, the number of alarms, or SCRAM tripped; hover for the list), the theme button and **ESPHome page** (`/?entities=1`). When SCRAM has tripped, a banner gives the reason and a **Reset SCRAM** button.
- **Overview**: a tile per zone (temperature, target, and where it sits between the zone's min and max; tap one to open it), the controller's status (SCRAM, its reason, alarms, reset and silence), the dimmers' outputs, the relays and the jobs.
- **Zones**: the zones, by name, with **Add zone** (its name and probes). An open zone has three parts: **Schedule** (today's schedule against the actual temperature and recorded target, its limits, each of its probes and the dimmers that heat it, and the schedule editor, with "Copy to all zones"), **History** (the last 24 h, and long-term graphs and search from the SD card) and **Settings** (name, min and max, its probes and [how it uses them](control.md#several-probes-in-a-zone), and **Remove zone**, which says which dimmers go to 0). See [control.md](control.md#adding-changing-and-removing-zones).
- **Probes**: every probe plugged in, with its reading. Open one to name it, correct what it reads or change its address. **Match probes** corrects several at once (see [control.md](control.md#calibrating-the-probes)).
- **Dimmers**: a list of dimmers (output, mode, the zones it heats). Open one for its mode, manual output, the zones it heats (tick boxes named after the zones, saved as you tick), tuning and faults.
- **Relays**: a list of the relays (on or off, mode, which jobs use it). Open one to set its mode, switch it by hand and see how much it has been used.
- **Jobs**: the jobs, by name, each with what it does, its status, an on switch and **Run now**. Open one to edit it; **Add job** and **Remove job** (see [jobs.md](jobs.md)).
- When zones or jobs have changed since the firmware was built, the Zones and Jobs tabs say "Home Assistant doesn't have these changes yet: rebuild and install from ESPHome" (below).
- **Tests**: every check the controller runs on itself, whether it has found anything; open one for its explanation and settings, which save as you change them (see [safety.md](safety.md#the-tests-settings)). The **Independent watcher** item also lists the probes the watcher watches (one per heated zone, by name, each opening to its cut-off and what the watcher last read), the watcher's state, whether it has the latest settings, and **Reset watcher** (see [watcher.md](watcher.md)).
- **Settings**: every other group of the controller's entities (general settings, self-tests and logging, the controller box if fitted, and the rest), one item per group.
- **Logs**, in four tabs: **Events** (what the controller has done, newest first, with a filter), **Device log** (ESPHome's log, live since the page was opened, newest first, filtered by level and text, with pause and clear; the last 500 lines), **SD card** (the card, and its files by day and month: readings as a spreadsheet or the original file, events as text) and **Relay use** (switch-ons and on-time of every relay). Each log is a box of its own that scrolls.
- It works from a phone: on narrow screens the tabs wrap onto two rows, tables become stacked rows, and nothing runs off the side (a page test checks every tab at 320–1440 px wide).

A **?** in a circle has a short explanation: hover over it, or tap or tab to it. The danger notice is at the top of every tab until someone presses **I understand**. The controller remembers that, through restarts and updates, so no phone or browser is shown it again; **Settings** has a button to read it again. Alarms are separate, and stay for as long as their cause does. The type is Atkinson Hyperlegible Next (SIL Open Font License), stored on the controller, and the icons are from Lucide (ISC licence).

**Login:** every page and API on the device (`/`, `/?entities=1`, `/ui/*`, `/api/*`, `/events`, `/logs`) asks for the username and password set as `web_username` / `web_password` in your secrets (the ESPHome instance's, or `packages/standalone/secrets.yaml`). It uses digest authentication, so the password is never sent over the network in plain form. Home Assistant uses its own encrypted API key and isn't affected. The fallback Wi-Fi access point has its own password.

The controller and the independent watcher need the same `web_password`: it signs what they send each other over Wi-Fi when the wire between them fails.

The graphs use the last 24 h, kept in RAM at 1-minute resolution, so they reset on reboot. Long-term records go to the SD card (see [logging.md](logging.md)).

## Home Assistant

Adopt the device through the ESPHome integration in the HA UI. No YAML is needed in HA. You get:
- dimmer outputs, modes, PID settings and **Dimmer N PID** climate entities, relays, SCRAM state and reason, all the settings and tests, and all alarms ("Alarms", "None" when all is well, and "Any alarm")
- for each **zone**: "<zone> temperature", "<zone> humidity", "<zone> current target" and "<zone> probe fault"
- for each **probe** of a zone with several: "<probe> temperature" and "<probe> humidity" (with one probe, the zone's are the same thing)
- for each **job**: "<job> running", "<job> status", "<job> enabled" (a switch) and "<job> run now"

**Zones and jobs in Home Assistant come from a build.** ESPHome makes every entity when the
firmware is built, while zones and jobs are lists you change on the page at any time. So when the
firmware is built, it reads the running controller's lists (from `<device name>.local`, with the
page's login: `ha_entities_from:` in `packages/viv-controller.yaml`; set `host:` there if your
network needs the IP) and makes those entities, each tied to its zone's or job's id. It keeps a copy
beside the build (`.esphome/<name>.viv-lists.json`) and uses that if it can't reach the controller;
with neither, the build has no per-zone or per-job entities and says so.

After you add, rename or remove a zone or job, the controller uses the change at once; Home
Assistant catches up at the next build, and the page says so until then. In the meantime a new
zone or job has no entities, and a removed one's read "unknown" (its status says it was removed).
Zones named as before ("Zone 1" …) keep their entities' names, and so their history in HA.

The first build after updating from the firmware with fixed zones can't read the lists yet (the
old firmware has no `/api/lists`): install it, then build and install once more.

Actions callable from automations, scripts, or Developer tools → Actions (zones by id, shown on
the zone's Settings):

| Action | Data |
|---|---|
| `esphome.viv_controller_set_zone_schedule` | `zone: 1`, `schedule: "07:30=34/ease-in/90;19:30=24/smooth/90"` |
| `esphome.viv_controller_set_dimmer_links` | `dimmer: 2`, `zones: [1, 3]` |
| `esphome.viv_controller_set_job` | `name: Fogger`, `definition: "run=when;if=z1h<70;for=45s;rest=20;do=relay2"`, `enabled: true` |
| `esphome.viv_controller_remove_job` | `name: Fogger` |
| `esphome.viv_controller_run_job` | `name: Fogger` |
| `esphome.viv_controller_play_tune` | `tune: chime` |

These work as soon as the device is adopted, with no rebuild.
