# Reptile Thermostat — ESPHome firmware

## Files

| Path | Purpose |
|---|---|
| `reptile-thermostat.yaml` | The controller: pins, network and which packages make it up. |
| `packages/` | The rest of the configuration, one file per kind of thing: `lolin-s3-pro.yaml` (the board, dimmer, relays, clock), `xymd-probe.yaml` (one probe), `zone.yaml`, `heater.yaml`, `aux.yaml`, `job.yaml` (one of each, numbered through `vars`), and `controller.yaml` (SCRAM, self-tests, buzzer, schedules). To add a zone or heater, add a line to `packages:` in the main file. |
| `components/viv_control/` | The controller logic: regulation, output stage, SCRAM and every safety rule, self-tests, self-tuning, buzzer. Plain C++ (`controller.cpp` and the modules it uses), unit-tested on a PC; `viv_control.cpp` connects it to the ESPHome entities. |
| `components/reptile_schedule/` | Schedule engine, jobs, 24 h history, binary SD logging, relay statistics, event log, and the `/schedule` page (`web/`: HTML, CSS and JavaScript files, compressed into the firmware at build time) with its JSON API. |
| `watcher.yaml`, `components/rs485_watch/` | Optional independent watcher: an ESP32-C3 with its own relay in series (see "Independent watcher"). |
| `probe-readdress.yaml` | One-off tool to give each probe its own Modbus address. |
| `tools/rlog2csv.py` | Decodes, summarises and searches the SD card's `.rlg` log files on a PC. |
| `secrets.example.yaml` | Copy to `secrets.yaml` and fill in. `secrets.yaml` is never committed. |
| `tests/` | Unit tests (`unit/`), end-to-end tests on ESPHome's host platform (`integration/`), browser tests of the page (`web/`) and tool tests (`python/`). See "Development". |

The YAML has no C++ in it: everything the controller decides is in the components, where it can be
tested. Each language stays in its own files (C++, YAML, HTML, CSS, JavaScript); a check in CI
(`tools/check_no_embedded_code.py`) keeps it that way.

## How control works

- **Zones 1–3** are the three probes. Each zone has:
  - a **schedule** (up to 12 points per day)
  - a **min temperature**
  - a **max temperature**
- **Heaters 1–4** are the four dimmer channels.
  - **Linking:** each heater can be linked to **any combination of zones**, and a zone can be linked to several heaters. Use the "Heater N linked to zone M" switches. The default is heater 1 ↔ zone 1, 2 ↔ 2 and 3 ↔ 3, with heater 4 unlinked.
  - **Mode:** Off, Auto or Manual.
  - **Regulation:** an Auto heater regulates on the **average**, **coolest** or **hottest** of its linked zones ("Heater N regulates on"), against that zone's target (or the average target).
  - **Shared zones:** when several Auto heaters regulate the same zone, their efforts add up. Each heater's gains are divided by the number of Auto heaters on its busiest zone, so two lamps on one zone push no harder together than one would alone. In simulation, two self-tuned heaters on one zone without this oscillated by up to 12.5 °C peak to peak.
- **Limits** apply in every mode:
  - **Within 1 °C of a zone's max**, every heater linked to that zone throttles down to 0.
  - **Below a zone's min**, its linked Auto heaters go to full output until the zone is 0.5 °C above min. The max limit still wins.
  - **Targets** are always kept between min and max − 1 °C.
- **SCRAM** cuts all heater power when any zone reaches **max + SCRAM margin** (10 °C by default, adjustable 2–20 °C). The trip point never goes above **58 °C**, inside the probes' rated range (−40 to +60 °C); zone max is limited to 55 °C.
- **Soft start:** heater output rises at most 25 % a second (0 to full in 4 s), so cold lamps warm up gradually with no inrush. Output falls instantly.

## PID tuning: automatic, nothing to do

Each Auto heater is a standard PI controller: it adjusts the lamp until its zone sits on the target. Two things make it behave the same all year without anyone tuning it.

**Output is lamp power, not dimmer setting.** A phase-angle dimmer's power isn't proportional to its setting: for a resistive lamp, the same step changes power about three times more at 50 % than at 20 %. Left alone, a heater tuned while holding at 20 % in summer would respond roughly three times harder at 50 % in winter, enough to make it oscillate. The firmware converts the power it wants into the right dimmer setting, so the controller sees the same response at any operating point. "Heater N output", manual % and minimum boost are all lamp power. In simulation, this alone took vivariums that oscillated in winter (and some in summer) to settling identically in both.

**Each heater measures its own vivarium and tunes itself:**

- **Out of the box** every heater runs on safe default gains (Kp 0.07, Ki 0.0001): stable in every vivarium simulated, but slow to settle.
- **A heater retunes itself** when any of these is true:
  - it has never been tuned, or its zone links changed;
  - at the same target (within 1 °C), it now needs clearly more or less lamp power to hold it than when it was tuned (more than 15 percentage points). Typical causes are a change of season, a colder room or a different lamp;
  - 60 days have passed since its last tune (backstop).
- **When it runs:** only once it has held its target for 20 minutes with its schedule flat for at least the next 4 hours, and one heater at a time. Auto heaters sharing a zone with it hold their output during the test, so it measures this heater alone. They're released if the test runs past 12 hours or the heater leaves Auto. The "holding power changed" check only compares like with like: same target, and the same heaters sharing its zones as when it was tuned.
- **The test:** ESPHome's built-in relay test. It holds the target and steps the lamp's power up and down by the same amount either side of the level holding it (e.g. 0–34 % around 17 % in summer, 46–100 % around 73 % in winter), then measures how the zone responds. Expect a deliberate swing around the target, typically ±0.5 °C and up to about ±1.5 °C in a small vivarium with a slow-reacting probe, for 1–10 hours.
- **The result** is converted to the Ziegler–Nichols PI rule (no derivative) and saved as that heater's Kp/Ki, kept across reboots. The event log records each start, with the reason, and each result. "Heater N autotune running" shows a test in progress.

Optional controls: **Automatic PID tuning** (on by default) turns self-tuning off, and **Heater N retune now** forces a fresh test. While something overrides the PID (minimum boost, the max throttle, SCRAM or a stale probe), its integral tracks the power the lamp is actually getting. When the override ends it carries on from there, with no jump and no wind-up. In testing, the old approach (zeroing the integral) could lock into an 18–23 °C cycle between boost and PID after a sudden cold room; tracking settled. The integral never goes negative, because a lamp can't cool. A reboot cancels a running test; it starts again at the next suitable hold.

## Schedules

Each point means: *at this time, start moving to this temperature over the ramp duration, using this ramp style*. If a new point starts while a ramp is still running, the next ramp starts from the current value.

| Style | Shape |
|---|---|
| `step` | Jumps immediately |
| `linear` | Straight line |
| `smooth` | S-curve: slow start and finish |
| `ease-in` | Slow start, faster finish (sunrise-like) |
| `ease-out` | Fast start, gentle settle |

The text format is used by Home Assistant and shown in the "Zone N schedule" sensor:

```
07:30=34/ease-in/90;19:30=24/smooth/90
```

Format: `HH:MM=temperature/style/ramp-minutes`, with points separated by `;`.
- Temperatures from 5 to 65 °C.
- Ramps from 0 to 720 minutes.
- Up to 12 points per zone.
- An invalid schedule is rejected, and the old one is kept.

If the clock isn't set, each zone uses the **coolest temperature in its schedule**.

## On-device UI (no Home Assistant or internet needed)

- `http://reptile-thermostat.local/schedule`:
  - per-zone schedule editor
  - live 24 h preview of the target curve, with min/max lines and a "now" marker
  - today's actual temperature and recorded target overlaid on the plan
  - last-24 h history of temperature, target and every heater's output
  - "Copy to all zones" button
  - long-term graphs and search from the SD card (below)
  - the jobs list and job editor (next section but one)
- `http://reptile-thermostat.local/`: every other control and setting (modes, links, limits, manual outputs, PID tuning, aux relays, SCRAM reset).

**Login:** every page and API on the device (`/`, `/schedule`, `/api/*`, `/logs`) asks for the username and password set as `web_username` / `web_password` in `secrets.yaml`. It uses digest authentication, so the password is never sent over the network in plain form. Home Assistant uses its own encrypted API key and isn't affected. The fallback Wi-Fi access point has its own password.

The graphs use the last 24 h, kept in RAM at 1-minute resolution, so they reset on reboot. Long-term records go to the SD card (next section).

## microSD logging (automatic)

The LOLIN S3 PRO's built-in slot is used:
- **Detection:** there's no card-detect wire, so the controller tries to mount a card every 15 s. Once mounted, it checks the card every 30 s. Insert a card at any time and logging starts within about 15 s. Remove it, or let it fail, and the controller unmounts it and carries on.
- **Non-blocking:** all card access runs on a separate low-priority task. The control loop only drops a record into a queue and never waits, so a slow, missing or faulty card can't affect heating.
- **Card format:** the card must already be **FAT32** formatted. The controller never formats a card itself. Any size up to 32 GB works directly.
- **Home Assistant:** "SD card present" and "SD card free space" are available as entities.

### Log format: built for fast reading, writing and searching

Data is stored as compact binary (RLOG v1), one file per day. The layout makes every common operation cheap:

| Operation | How | Cost |
|---|---|---|
| Write a minute | Each day file is created once at full size, with a fixed slot per minute. Records are batched and written every 5 minutes into their slots. | One small in-place write every 5 min. The file never grows, so the FAT table and directory entry aren't rewritten as it fills. |
| Read any time | The record for minute *m* is always at `1024 + m × record size`. | One seek. Records never straddle a 512-byte sector, so one record is one sector read. |
| Long-range graph | The page reads only the minutes it plots, e.g. every 15th minute for 30 days. | About 2,000 records, regardless of range. |
| Search days | Each file's first sector holds a running day summary: min and max of every value, and each relay's on-minutes. | One sector per day: a year's search reads about 365 sectors, not 17 MB. |

- **Size:** 32 bytes a minute with the default 3 zones and 4 heaters, so 47 kB a day, about **17 MB a year**. Any card holds decades.
- **Values:** every zone's temperature, humidity and target, every heater's output %, and every relay's state, at 0.1 resolution.
- **Days are UTC days.** In the UK that's the same as the calendar day in winter. In summer each file runs from 01:00 to 01:00. This avoids losing or duplicating an hour when the clocks change. The page and the CSV export show local time.
- **Power cuts** lose at most the last 5 minutes, the unwritten batch. Everything already on the card stays valid, because files never change size.
- **Config changes:** each file's header names its columns. If you change the number of zones, heaters or relays mid-day, the earlier part of that day is kept as `YYYYMMDD-1.rlg`.

Files, in `/logs` on the card:
- `YYYYMMDD.rlg`: one day of minute data.
- `undated.rlg`: records made before the clock was set, stamped with time since boot. These are appended in order.
- `events-YYYYMM.txt` (`events.txt` while the clock isn't set): plain text, one line per event. Events are SCRAM trips and resets, alarms raised and cleared, relay switching, schedule changes, and controller starts. They're written immediately.

### Viewing and downloading

The `/schedule` page has a **Long-term history** card:
- the last 7 or 30 days in detail, or the last 90 days or year as daily min/max;
- **Search the last year:** for example, "Hot end temperature above 40". It lists the matching days. Click one to see that day minute by minute, with the exact times above the threshold.

The file list offers each `.rlg` file as **CSV**, converted on the controller as it downloads, or **raw**. JSON is available too:
`/api/logdata?from=YYYYMMDD&days=N&step=M` and `/api/logsummary?from=YYYYMMDD&days=N`.

On a PC, `tools/rlog2csv.py` (Python 3, no extra packages) decodes raw files:

```
python rlog2csv.py 20261118.rlg                      # CSV to the screen
python rlog2csv.py logs/*.rlg -o all.csv             # every day into one CSV
python rlog2csv.py logs/*.rlg --summary              # per-day min/max, reading headers only
python rlog2csv.py logs/*.rlg --find "Hot end temperature>40"
```

Relay switch-on counts and accumulated on-time are kept in the controller's flash, saved every 30 minutes, so they survive reboots whether or not a card is fitted.

## Home Assistant (out of the box)

Adopt the device through the ESPHome integration in the HA UI. No YAML is needed in HA. You get:
- every zone's temperature, humidity and **current target** as sensors, so HA history graphs show target against actual automatically
- heater outputs, modes, links, limits, PID settings, aux relays, SCRAM state and reason, and all alarms
- a **Heater N PID** climate entity per heater

Two actions are callable from automations, scripts, or Developer tools → Actions:

| Action | Data |
|---|---|
| `esphome.reptile_thermostat_set_zone_schedule` | `zone: 1`, `schedule: "07:30=34/ease-in/90;19:30=24/smooth/90"` |
| `esphome.reptile_thermostat_set_heater_links` | `heater: 2`, `zones: [1, 3]` |

These work as soon as the device is adopted; no extra HA setting is needed.

Every alarm also appears in one text entity, **"Alarms"** ("None" when all is well), and the "Any alarm" binary sensor.

## Jobs: lights, foggers, rain, watering, fans, alerts

Eight job slots switch or adjust things on a schedule or when a reading crosses a threshold. A job drives either one of the controller's **aux relays** or **something in Home Assistant**: any action with any data (a switch, a light's brightness, a fan's speed, a thermostat's set-point, a script, a phone notification). Jobs can also **read** Home Assistant entities, and they check that the devices they switch really switched.

Set them up on the `/schedule` page, in the **Jobs** card: pick what triggers the job and what it switches, and the page writes the job's line of text for you. Each job is also a text entity in Home Assistant ("Job N"), so you can edit it there or set it from an automation. Each job has "Job N enabled" (switch), "Job N running", "Job N status" and a "Job N run now" button.

**What starts a job:**

| Runs | Meaning |
|---|---|
| During a time window | On from one time until another, e.g. lights 08:00–20:00 |
| At set times | Runs for a set time at each listed time, e.g. watering 20 s at 07:30 and 19:00 |
| Repeatedly | Every N minutes for a set time, e.g. rain 30 s every 2 hours, optionally only between two times |
| When a reading crosses a threshold | Zone temperature, zone humidity, how far a zone is above its target, a heater's output, any alarm, SCRAM tripped, another job running, or **any Home Assistant entity** (below) |
| All the time | Useful with a run time and rest, as a repeating timer |

**Limits on every job:**
- **Each run lasts:** a run time. On a threshold job it pulses: it runs this long, rests, and runs again if the condition still holds. Without it, the job runs for as long as the condition holds.
- **Longest run:** a hard stop, e.g. a fogger never runs more than 10 minutes. After hitting it, the job waits until its condition clears before it can run again.
- **Rest between runs:** the shortest gap between two runs.
- **Between:** any job can be limited to a time window, e.g. a humidity job only during the day.
- **Hysteresis:** how far a reading must come back before a threshold job stops (defaults: 0.5 °C, 3 % RH, 5 % output).
- **A threshold that changes through the day:** `08:00=70, 20:00=85` means 70 from 08:00 and 85 from 20:00 (e.g. higher humidity at night).
- A threshold job **stops if its reading is lost** (probe not reporting or stuck), so a fogger never runs on a dead probe. Use "Any alarm" in another job to be told.

**Examples (as the text the page writes):**

| Job | Text |
|---|---|
| Basking light on Aux 1 | `name=Lights;run=window;from=08:00;to=20:00;do=aux1` |
| Fogger in HA, humidity 70 % by day, 85 % at night, 45 s bursts at least 20 min apart | `name=Fogger;run=when;if=z1h<08:00=70,20:00=85;hys=5;for=45s;rest=20;do=ha;entity=switch.viv1_fogger` |
| Rain bar on Aux 2, 30 s every 2 hours in the day | `name=Rain;run=every;from=08:00;to=20:00;every=120;for=30s;do=aux2` |
| Watering at set times | `name=Water;run=times;at=07:30,19:00;for=20s;do=aux3` |
| Fan at 60 % when zone 2 is 2 °C over target | `name=Fan;run=when;if=z2d>2;hys=0.5;do=ha;entity=fan.viv2;start=fan.turn_on;data=percentage=60` |
| Phone alert on any alarm | `name=Alert;run=when;if=alarm;do=ha;start=notify.mobile_app_jack;data=title=Reptiles&message={alarms}` |
| Fan speed following how hot zone 2 runs: 30 % at target, 100 % at 3 °C over | `name=Fan;run=when;if=z2d>0;do=ha;entity=fan.viv2;start=fan.turn_on;level=z2d:0=30,3=100;step=5;data=percentage={level}` |
| UVB light with a one-hour sunrise and sunset | `name=Sun;run=window;from=07:00;to=20:00;do=ha;entity=light.viv1_uvb;start=light.turn_on;level=time:07:00=0,08:00=100,19:00=100,20:00=0;step=5;data=brightness_pct={level}` |
| Room heating up when the room sensor reads under 18 °C | `name=Room;run=when;if=ha:sensor.reptile_room_temperature<18;do=ha;entity=climate.reptile_room;start=climate.set_temperature;stop=none;data=temperature=21` |
| Mister off while the house is in "away" mode | `name=Away;run=when;if=ha:input_select.house_mode=away;do=aux3` |
| Spoken announcement on a smart speaker when anything's wrong, plus a beep here | `name=Announce;run=when;if=alarm;do=ha;entity=tts.piper;start=tts.speak;sound=alert;data=media_player_entity_id=media_player.kitchen&message=Reptiles: {alarms}` |
| A chime at feeding time | `name=Feed;run=times;at=18:00;for=1s;do=sound;sound=chime` |

**Home Assistant jobs:**
- With just an entity, the job calls `homeassistant.turn_on` at the start and `homeassistant.turn_off` at the end, which works for switches, fans, lights, input booleans and scripts.
- "Action at start" can be any action (`light.turn_on`, `script.turn_on`, `notify.mobile_app_…`). If it ends in `.turn_on`, the matching `.turn_off` is used at the end; otherwise nothing is sent at the end. Set "Action at end" to override, or to `none`.
- **Data:** `key=value` pairs, sent as Home Assistant templates, so numbers arrive as numbers and HA templates work too. `{value}` (the job's reading), `{level}` (below), `{name}`, `{job}` and `{alarms}` (the controller's list of what's wrong) are filled in by the controller.
- **Levels, not just on/off:** `level=source:in=out,in=out,…` works out a value continuously while the job runs, and sends the start action again with the new `{level}` whenever it has moved by `step` (at most every 10 s). The source is the time of day, any zone or heater reading, or a Home Assistant entity; between the points it's a straight line, and beyond the ends it holds the end value. Use it for brightness, fan speed, a humidifier's target, a thermostat's set-point.
- **Reading Home Assistant:** in `if=` or `level=`, `ha:entity_id` reads that entity's state, and `ha:entity_id.attribute` one of its attributes (e.g. `ha:climate.viv_heater.current_temperature`). Compare it with `<` or `>` (numbers), `=` or `!=` (a state such as `heat` or `away`), or use it on its own as on/off (on, open, home, detected and playing count as on; `!` in front means off). Each job can read one Home Assistant entity. If HA isn't there, or the entity is unavailable, the condition counts as false.
- **Confirmation:** for on/off actions on one entity, the controller watches the entity's state in HA. If it hasn't switched within 20 s it sends the command once more; if it still hasn't, the job's status and the "Alarms" list say so, e.g. "switch.viv1_fogger didn't turn on (unavailable)". That catches a device that's offline, unplugged or out of battery.
- After you add or change a job's Home Assistant input, the controller drops its HA connection once so HA re-reads what it should send; HA reconnects within seconds.
- Jobs switching the same entity act as one: it stays on while any of them runs.
- The controller asks HA to confirm each action. A mistyped action or entity shows on the job's status ("Home Assistant refused …") and in the event log.
- When HA restarts or reconnects, the controller re-sends what every job has switched. After a controller restart, anything a job had left on in HA is switched off.
- **One setting in HA, in the UI:** Settings → Devices & services → ESPHome → this device → **Configure** → tick **"Allow the device to perform Home Assistant actions"**. Reading entity states needs nothing extra.

**Announcements:** any Home Assistant action works, so an announcement is just a job: `tts.speak` on a speaker (as above, with your TTS entity and media player), `notify.mobile_app_…` for your phone, or `notify.alexa_media_…` / a script for anything else HA can talk to. Put `{alarms}` in the message to say what's wrong.

**Sounds:** `sound=` on any job plays a tune on the optional buzzer when the job starts (`chirp`, `chime`, `alert`, `scram`, or any RTTTL tune); `do=sound` makes a job that only beeps.

**Aux relays:** each has a mode, "Off", "On" or **"Jobs"** (the default). In "Jobs", the relay is on while any job that switches it is running.

**Which to use:** aux relay jobs run on the controller with or without Home Assistant or Wi-Fi. Home Assistant jobs need both, and if the connection drops mid-run, HA can't be told to switch off until it's back. Put anything that must never be left running (water, foggers) or that matters for safety (a cooling fan) on an aux relay.

## Buzzer (optional)

A TDK PS1240 piezo (The Pi Hut, about £1.30) between GPIO3 (J3-12) and GND, with a small hole in the enclosure in front of it. It's off until you set **"Buzzer"**:

| Buzzer setting | Sounds |
|---|---|
| Off (not fitted) | Nothing (the default) |
| Jobs only | Jobs with a `sound=` |
| Jobs and SCRAM | + urgent beeps every 30 s while SCRAM is tripped |
| Jobs, SCRAM and alarms | + a short alert when any alarm is raised, repeated every 5 minutes |

- **Silence buzzer** quietens what's showing now; anything new sounds again. SCRAM reset stops the SCRAM beeps.
- **Buzzer volume** (10–100 %) and **Test buzzer** are under the device's settings.
- Home Assistant can play a tune too: the device's **play_tune** action (Developer tools → Actions → `esphome.reptile_thermostat_play_tune`, tune `chime` or any RTTTL tune).
- It works with Home Assistant and Wi-Fi down, which is the point for SCRAM.

## Independent watcher (optional)

A second, independent controller: an ESP32-C3 (`watcher.yaml`) with its own relay in series with the SCRAM relay. It covers what the main controller can't check in itself, such as a firmware bug or a wrong setting that leaves the SCRAM relay closed while a zone overheats.

- **How it watches:** it only listens to the RS485 probe bus (it never transmits), tapping the RS485 board's TXD line alongside the main board. It sees every probe answer the main controller sends for, so it needs no probes of its own.
- **When it cuts power:** any watched zone at or above its own **watcher cut-off** (defaults 57, 52 and 48 °C; set each a degree or two above that zone's SCRAM point, which is max + SCRAM margin), a watched probe silent for 10 minutes, or the bus quiet for 2 minutes (the main controller has stopped polling). A cut latches, survives restarts, and is cleared with **Reset watcher** on the watcher (in HA or its own web page). The main controller sees the cut on its "Watcher allows heating" line and trips its own SCRAM too; press SCRAM reset there as well.
- **At start-up** its relay stays open until it has heard every watched probe, so heating can't start until it's watching. Untick "Zone N watched" on the watcher for any zone without a probe.
- **Proof test:** the main controller's daily test asks it to open (GPIO42 → watcher), checks mains is gone from the dimmer, then lets it close again.
- **Wiring:** 5 V and GND from the 5 V rail; watcher GPIO20 ← RS485 board TXD (the same wire as the main board's GPIO18); GPIO5 → its DFR0251 relay; GPIO6 → main GPIO39 (J4-9); GPIO7 ← main GPIO42 (J4-6). Its relay's COM and NO go between the supply live and the SCRAM relay's COM. Pins suit an ESP32-C3 SuperMini; change the substitutions at the top of `watcher.yaml` for another board.
- **Turning it off:** set **"Independent watcher fitted"** off on the main controller (it's off until you fit one) and put a link in place of the watcher relay's contacts. The relay is then free for another use.
- It's an ESPHome device of its own: adopt it in HA for its readings, state ("Allowing heating", "Waiting for…", "Cut: …"), cut-offs and reset button. It needs a `watcher_api_encryption_key` in `secrets.yaml`.

## Wiring (LOLIN S3 PRO, verified against sch_s3_pro_v1.0.0)

| Function | GPIO | Header pin | Connects to |
|---|---|---|---|
| Dimmer Z-C | 4 | J3-3 | Dimmer Z-C |
| Dimmer D1–D4 (heaters 1–4) | 5, 6, 7, 15 | J3-4, 5, 6, 7 | Dimmer D1–D4 |
| RS485 TX / RX | 17 / 18 | J3-9 / J3-10 | RS485 board RXD / TXD |
| RS485 DE/RE | 16 | J3-8 | Only if your board has it; uncomment `flow_control_pin` |
| I²C SDA / SCL (DS3231) | 9 / 10 | J3-13 / J3-14 | DS3231 SDA / SCL |
| SCRAM relay (on the dimmer's live feed) | 1 | J4-2 | DFR0251 #1 |
| Aux 1–4 | 2, 8, 40, 41 | J4-3, J3-11, J4-8, J4-7 | DFR0251 #2–#5 |
| Watcher "allows heating" (optional) | 39 (input) | J4-9 | Watcher C3 GPIO6 |
| Watcher proof-test request (optional) | 42 | J4-6 | Watcher C3 GPIO7 |
| Piezo buzzer (optional) | 3 | J3-12 | PS1240, other leg to GND |
| 5 V in | VIN | J3-16 | IRM-20-5 +5 V |

Mains: supply live → (watcher relay COM→NO, if fitted; otherwise a link) → SCRAM relay COM→NO → dimmer AC-IN live. If your dimmer board has more than one AC-IN terminal, feed them all from the SCRAM relay's NO. The relays are self-tested (see below). The full wiring and design diagrams are in `docs/design-and-wiring.html`.

Power rails:
- **Dimmer, DS3231 and RS485 board VCC → 3V3.**
- **DFR0251 "+" → 5 V.**
- Common ground throughout.
- Relays use the **NO** contacts.
- **Don't use the LOLIN I²C socket with a STEMMA QT/Qwiic cable.** Its pin order is different.

## Commissioning

1. **Re-address the probes.** Flash `probe-readdress.yaml`, connect probe 2 alone and set its address to 2, then do the same for probe 3. Power-cycle each probe after the change.
2. **Flash the main firmware.** Every heater starts **Off**.
3. **Set the clock.** It sets itself over SNTP and is stored in the DS3231. "Clock not set" should clear.
4. **Test SCRAM before connecting lamps:**
   - Set heater 1 to Manual at 0 %.
   - After about 15 s, "Heater power" turns on and "Dimmer mains (zero-cross)" reads about 100 Hz.
   - Press **SCRAM test**: the relay drops and the reading falls to 0.
   - Press **SCRAM reset**: it closes again.
5. **Bench-test each dimmer channel** with a lamp at 10–15 % in a warm enclosure.
   Then press **Run self-test**: the log should say "Relay self-test: SCRAM relay passed" (and, with a watcher, "watcher back, passed").
6. **Set the links, min/max and SCRAM margin, and the schedules.** Then switch heaters to **Auto**.
7. **Watcher (if fitted).** Flash `watcher.yaml` to the C3, wire it as above, set its cut-offs (a degree or two above each zone's max + SCRAM margin) and untick zones without a probe. Its state should read "Allowing heating" once the probes have answered. Turn on **"Independent watcher fitted"** on the main controller, then press **Run self-test**: the log should end with "watcher back, passed". Test it once for real: set a zone's watcher cut-off just below its current temperature; the watcher should cut, the main controller should trip SCRAM, and both resets bring it back.

## Safety summary

| Condition | Response |
|---|---|
| Zone ≥ max + SCRAM margin, capped at 58 °C (always armed) | SCRAM trip |
| Probe lost 5 min on a zone linked to an active heater | SCRAM trip |
| Every heater linked to a zone off for 5 min, zone rose > 2 °C and is above target | SCRAM trip: a dimmer channel stuck on (named, when one heater serves the zone) |
| Independent watcher (if fitted) cuts power | SCRAM trip here too |
| A linked probe not reporting | That heater's output forced to 0 immediately |
| Zone within 1 °C of max | Linked heaters throttle to 0 |
| Auto heater at 80 %+ for 20 min, 1 °C under target and not warming | It's switched off for 5 min to check its lamp: "gives no heat" or "can't reach target" alarm |
| Heater active with no zone linked | Alarm; the heater never runs |
| Boot | Everything off; SCRAM closes after 15 s, only when the linked probes report |

- A SCRAM trip latches and survives reboots. Only "SCRAM reset" clears it.

### Self-tests

The controller checks its own safety hardware, with no extra wiring. The dimmer's zero-cross pulses only exist while mains reaches it, so they show whether the SCRAM relay is passing power. The ESP32's hardware pulse counter reads them on the dimmer's own pin without disturbing the dimmer.

| Check | When | On failure |
|---|---|---|
| SCRAM relay stuck closed (welded): relay off, but mains still at the dimmer | Every boot (the relay starts open), whenever no heater is active, after every trip, and a daily proof test at 12:00 | "SCRAM relay fault" alarm. Heating carries on under normal control, with the watcher's relay (if fitted) as the only cut-off until it's replaced |
| Watcher relay stuck closed or bypassed (if fitted): the watcher has opened, but mains still reaches the dimmer | Daily proof test, and whenever the watcher is open | "SCRAM relay fault" alarm, "Watcher relay stuck closed" |
| No mains at the dimmer with the relay on: relay not closing, blown fuse, loose wire | Continuously while the relay is on | "SCRAM relay fault" alarm |
| Stuck probe: reading unchanged by even 0.1 °C for an hour while its lamps' output swung by 30 points or more | Continuously | Treated as a failed probe: its heaters go to 0 (then SCRAM after 5 min if they stay active) |
| Clock battery: the DS3231 came up without valid time after being set before | At the first network time sync after boot | "Clock battery fault" alarm |
| Lamp or dimmer channel gives no heat: an Auto heater at 80 %+ for 20 min, 1 °C or more under target, and its zone not warming | Whenever that happens (at most every 2 h per heater) | The heater is switched off for 5 min. If its zone cools faster than it already was, the lamp works but can't keep up: "Heater N can't reach target". If nothing changes, the lamp gives no heat: "Heater N lamp or dimmer fault" (blown or unplugged lamp, or dead channel). Clears once the zone warms 1 °C with the heater on |
| Dimmer channel stuck on: every heater on a zone at 0 for 5 min, yet the zone rose 2 °C and is above target | Continuously | SCRAM trip, naming the heater when it's the only one on that zone |

- **Daily proof test:** lamps set to 0, SCRAM relay opened (pulses must stop), closed (pulses must return); with a watcher fitted, the watcher is then asked to open its relay (pulses must stop) and close it again. 10–25 s with heat interrupted; the PID state is held, so heating resumes where it was. It's postponed while a heater is self-tuning. **Run self-test** runs it on demand.
- **Lamp checks use the heat itself**, so they need nothing extra but take time: a blown lamp shows up within about 25 minutes of its zone falling below target, a stuck channel within about 5 minutes of its zone overshooting.
- **Results:** every result goes to the event log. "Self-test" in HA shows "All OK" or lists the faults, and every fault counts as an alarm ("Alarms", "Any alarm", and the jobs' "any alarm" trigger).

## Development

Everything below runs in CI on every push and pull request (`.github/workflows/ci.yml`); a pull
request can only merge when it's green.

| Check | Run it locally |
|---|---|
| Formatting and lint (clang-format, ruff, yamllint, no embedded languages, no secrets) | `pip install pre-commit && pre-commit run --all-files` (or `pre-commit install` to run it on every commit) |
| Page lint (ESLint, Stylelint, html-validate) | `npm ci && npm run lint` |
| C++ static analysis (clang-tidy) | `cmake -S tests/unit -B build/unit -DCMAKE_EXPORT_COMPILE_COMMANDS=ON` then `clang-tidy -p build/unit components/viv_control/controller.cpp …` (CI runs every pure source) |
| Unit tests, with coverage and sanitisers | `cmake -S tests/unit -B build/unit -DVIV_COVERAGE=ON -DVIV_SANITIZE=ON && cmake --build build/unit && build/unit/unit_tests` |
| Config validation | `cp tests/ci/ci-secrets.yaml secrets.yaml` (dummy values), then `esphome config reptile-thermostat.yaml` (and `watcher.yaml`, `probe-readdress.yaml`) |
| Firmware builds (ESP32-S3 controller, ESP32-C3 watcher) | `esphome compile reptile-thermostat.yaml` / `esphome compile watcher.yaml` |
| End-to-end on the host platform | `esphome compile tests/integration/host.yaml && pytest tests/integration` |
| Page in a browser | `pip install pytest-playwright && playwright install chromium && pytest tests/web` (`python tests/web/mock_device.py` serves the page against a fake device for working on it) |
| Log tool | `pytest tests/python` |

Where things live:

- **Controller decisions** go in `components/viv_control/` as plain C++ with no ESPHome includes
  (`controller.cpp` orchestrates; `zone_guard`, `lamp_check`, `relay_check`, `output_stage`,
  `self_tune`, `buzzer_policy` each own one rule). Add a doctest case in `tests/unit/` for each
  change; `tests/unit/sim.h` is a simulated vivarium for whole-controller scenarios.
- **Entities** are declared in `packages/`; the controller reads and publishes them through
  `viv_control.cpp`. New delays go in `timing.h` (and the `timing:` list in `__init__.py`) so the
  tests can shorten them.
- **The page** is `components/reptile_schedule/web/` (ES modules, no build step). Elements are
  created with `dom.js`'s `h()`, never from HTML strings.
