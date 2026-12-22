# Jobs, sounds and the buzzer

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

## Jobs: lights, foggers, rain, watering, fans, alerts

Jobs switch or adjust things on a schedule or when a reading crosses a threshold. A job drives either one of the controller's **relays** or **something in Home Assistant**: any action with any data (a switch, a light's brightness, a fan's speed, a thermostat's set-point, a script, a phone notification). Jobs can also **read** Home Assistant entities, and they check that the devices they switch really switched.

Set them up on the controller's page, on the **Jobs** tab: it lists the jobs by name, each with what it does, its status, an on switch and **Run now**. **Add job** opens a new one at the top: pick what triggers it and what it switches, and the page writes the job's line of text for you. Open a job to change it, or **Remove job** to delete it. Up to 32 jobs; they're kept on the controller, so nothing needs rebuilding.

Each job has a stable id that never changes or gets reused, and that's how other jobs name it (`if=job4`): the page shows it by name. A job another job reads can't be removed until that job changes.

**From Home Assistant:** each job has "<name> running", "<name> status", "<name> enabled" (a switch) and "<name> run now" entities, made when the firmware is built (see [interface.md](interface.md#home-assistant)). The actions `set_job(name, definition, enabled)` (adds the job, or changes the one with that name), `remove_job(name)` and `run_job(name)` work at once, with no rebuild.

**What starts a job:**

| Runs | Meaning |
|---|---|
| During a time window | On from one time until another, e.g. lights 08:00–20:00 |
| At set times | Runs for a set time at each listed time, e.g. watering 20 s at 07:30 and 19:00 |
| Repeatedly | Every N minutes (up to a day) for a set time, e.g. rain 30 s every 2 hours, optionally only between two times |
| When a reading crosses a threshold | Zone temperature, zone humidity, how far a zone is above its target (zones by id: `z4t`, `z4h`, `z4d`), a dimmer's output, any alarm, SCRAM tripped, another job running, or **any Home Assistant entity** (below) |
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
| Basking light on Relay 1 | `name=Lights;run=window;from=08:00;to=20:00;do=relay1` |
| Fogger in HA, humidity 70 % by day, 85 % at night, 45 s bursts at least 20 min apart | `name=Fogger;run=when;if=z1h<08:00=70,20:00=85;hys=5;for=45s;rest=20;do=ha;entity=switch.viv1_fogger` |
| Rain bar on Relay 2, 30 s every 2 hours in the day | `name=Rain;run=every;from=08:00;to=20:00;every=120;for=30s;do=relay2` |
| Watering at set times | `name=Water;run=times;at=07:30,19:00;for=20s;do=relay3` |
| Fan at 60 % when zone 2 is 2 °C over target | `name=Fan;run=when;if=z2d>2;hys=0.5;do=ha;entity=fan.viv2;start=fan.turn_on;data=percentage=60` |
| Phone alert on any alarm | `name=Alert;run=when;if=alarm;do=ha;start=notify.mobile_app_jack;data=title=Reptiles&message={alarms}` |
| Fan speed following how hot zone 2 runs: 30 % at target, 100 % at 3 °C over | `name=Fan;run=when;if=z2d>0;do=ha;entity=fan.viv2;start=fan.turn_on;level=z2d:0=30,3=100;step=5;data=percentage={level}` |
| UVB light with a one-hour sunrise and sunset | `name=Sun;run=window;from=07:00;to=20:00;do=ha;entity=light.viv1_uvb;start=light.turn_on;level=time:07:00=0,08:00=100,19:00=100,20:00=0;step=5;data=brightness_pct={level}` |
| Room heating up when the room sensor reads under 18 °C | `name=Room;run=when;if=ha:sensor.reptile_room_temperature<18;do=ha;entity=climate.reptile_room;start=climate.set_temperature;stop=none;data=temperature=21` |
| Mister off while the house is in "away" mode | `name=Away;run=when;if=ha:input_select.house_mode!=away;do=relay3` |
| Spoken announcement on a smart speaker when anything's wrong, plus a beep here | `name=Announce;run=when;if=alarm;do=ha;entity=tts.piper;start=tts.speak;sound=alert;data=media_player_entity_id=media_player.kitchen&message=Reptiles: {alarms}` |
| A chime at feeding time | `name=Feed;run=times;at=18:00;for=1s;do=sound;sound=chime` |

**Home Assistant jobs:**
- With just an entity, the job calls `homeassistant.turn_on` at the start and `homeassistant.turn_off` at the end, which works for switches, fans, lights, input booleans and scripts.
- "Action at start" can be any action (`light.turn_on`, `script.turn_on`, `notify.mobile_app_…`). If it ends in `.turn_on`, the matching `.turn_off` is used at the end; otherwise nothing is sent at the end. Set "Action at end" to override, or to `none`.
- **Data:** `key=value` pairs, sent as Home Assistant templates, so numbers arrive as numbers and HA templates work too. `{value}` (the job's reading), `{level}` (below), `{name}`, `{job}` and `{alarms}` (the controller's list of what's wrong) are filled in by the controller.
- **Levels, not just on/off:** `level=source:in=out,in=out,…` works out a value continuously while the job runs, and sends the start action again with the new `{level}` whenever it has moved by `step` (at most every 10 s). The source is the time of day, any zone or dimmer reading, or a Home Assistant entity; between the points it's a straight line, and beyond the ends it holds the end value. Use it for brightness, fan speed, a humidifier's target, a thermostat's set-point.
- **Reading Home Assistant:** in `if=` or `level=`, `ha:entity_id` reads that entity's state, and `ha:entity_id.attribute` one of its attributes (e.g. `ha:climate.viv_heater.current_temperature`). Compare it with `<` or `>` (numbers), `=` or `!=` (a state such as `heat` or `away`), or use it on its own as on/off (on, open, home, detected and playing count as on; `!` in front means off). Each job can read one Home Assistant entity. If the entity is unavailable, or HA has been gone for 5 minutes, the condition counts as false.
- **Confirmation:** for on/off actions on one entity, the controller watches the entity's state in HA. If it hasn't switched within 20 s it sends the command once more; if it still hasn't, the job's status and the "Alarms" list say so, e.g. "switch.viv1_fogger didn't turn on (unavailable)". That catches a device that's offline, unplugged or out of battery.
- After you add or change a job's Home Assistant input, the controller drops its HA connection once so HA re-reads what it should send; HA reconnects within seconds.
- Jobs switching the same entity act as one: it stays on while any of them runs. Removing a job, or pointing it at another entity, switches off what it had on unless another job wants it.
- The controller asks HA to confirm each action. A mistyped action or entity shows on the job's status ("Home Assistant refused …") and in the event log.
- When HA restarts or reconnects, the controller re-sends what every job has switched. After a controller restart, anything a job had left on in HA is switched off.
- **One setting in HA, in the UI:** Settings → Devices & services → ESPHome → this device → **Configure** → tick **"Allow the device to perform Home Assistant actions"**. Reading entity states needs nothing extra.

**Announcements:** any Home Assistant action works, so an announcement is just a job: `tts.speak` on a speaker (as above, with your TTS entity and media player), `notify.mobile_app_…` for your phone, or `notify.alexa_media_…` / a script for anything else HA can talk to. Put `{alarms}` in the message to say what's wrong.

**Sounds:** `sound=` on any job plays a tune on the optional buzzer when the job starts (`chirp`, `chime`, `alert`, `scram`, or any RTTTL tune); `do=sound` makes a job that only beeps.

**Relays:** each has a mode, "Off", "On" or **"Jobs"** (the default). In "Jobs", the relay is on while any job that switches it is running.

**Which to use:** relay jobs run on the controller with or without Home Assistant or Wi-Fi. Home Assistant jobs need both, and if the connection drops mid-run, HA can't be told to switch off until it's back. Put anything that must never be left running (water, foggers) on a relay. The relays are fed through SCRAM, so any of them can switch a heat source, and every relay goes off on a SCRAM trip or watcher cut, and for 15–35 s during each relay self-test (12:00 daily by default; see "Self-test schedule" in [safety.md](safety.md)).

## Buzzer (optional)

A TDK PS1240 piezo (The Pi Hut, about £1.30) between the LOLIN pin printed 3 and GND, with a small hole in the enclosure in front of it. It's off until you set **"Buzzer"**:

| Buzzer setting | Sounds |
|---|---|
| Off (not fitted) | Nothing (the default) |
| Jobs only | Jobs with a `sound=` |
| Jobs and SCRAM | + urgent beeps every 30 s while SCRAM is tripped |
| Jobs, SCRAM and alarms | + a short alert when any alarm is raised, repeated every 5 minutes |

- **Silence buzzer** quietens what's showing now; anything new sounds again. SCRAM reset stops the SCRAM beeps.
- **Buzzer volume** (10–100 %) and **Test buzzer** are under the device's settings.
- Home Assistant can play a tune too: the device's **play_tune** action (Developer tools → Actions → `esphome.viv_controller_play_tune`, tune `chime` or any RTTTL tune).
- It works with Home Assistant and Wi-Fi down, which is the point for SCRAM.
