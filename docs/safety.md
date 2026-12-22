# Safety and self-tests

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

| Condition | Response |
|---|---|
| Zone ≥ max + SCRAM margin, capped at 58 °C (always armed) | SCRAM trip |
| A zone that has lost a probe (silent or stuck) the others can't stand in for, 5 min, linked to an active dimmer | Depends on **Lost probe response** (below). Default: SCRAM trip |
| Every dimmer linked to a zone off for 5 min, zone rose > 2 °C within an hour and is above target | SCRAM trip: a dimmer channel stuck on (named, when one dimmer serves the zone) |
| Independent watcher (if fitted) cuts power | SCRAM trip here too |
| Watcher hasn't taken the latest settings for 10 min (if fitted) | Alarm only: the watcher goes on with the settings it has |
| The wire to the watcher fails (if fitted) | Alarm only: Wi-Fi stands in for the wire, and the alarm stays until the wire works again (see [watcher.md](watcher.md#wi-fi-when-the-wire-fails)) |
| Any SCRAM trip or watcher cut | The relays lose power too: they're fed through the SCRAM relay (and the watcher's), so any of them can switch a heat source |
| Controller box at or above "Box SCRAM at" (box sensor fitted) | SCRAM trip. Box fans run from "Box fans on at" and whenever no box sensor is reading; the watcher's stands in for the main board's ([hardware.md](hardware.md#controller-box-fans-and-sensor-optional)) |
| A linked zone has lost a probe the others can't stand in for (or its only one) | That dimmer's output forced to 0 immediately |
| A zone has lost a probe the others can stand in for | Alarm naming the probe; heating carries on with the rest ([control.md](control.md#several-probes-in-a-zone)) |
| Zone within 1 °C of max | Linked dimmers throttle to 0 |
| Auto dimmer at 80 %+ for 20 min, 1 °C under target and not warming | It's switched off for 5 min to check its lamp: "gives no heat" or "can't reach target" alarm |
| Dimmer active with no zone linked | Alarm; the dimmer never runs |
| Boot | Everything off; SCRAM closes after 15 s, for an active dimmer (once its linked probes report) or a wanted relay. With **Lost probe response** at SCRAM, it waits for every active dimmer's probes; otherwise a dimmer whose probe is missing stays off and the rest heat |
| Relay wanted | SCRAM closes for it (dimmers off is fine); the relay closes 2 s after SCRAM, and opens before SCRAM does: on a trip, for the proof test, and when nothing needs SCRAM |

- A SCRAM trip latches and survives reboots, including a power cut straight after the trip (the latch is written to flash at once, not at the next periodic save). Only "SCRAM reset" clears it. The watcher's own cut is saved the same way.
- Temperatures here are the **corrected** ones ([control.md](control.md#calibrating-the-probes)), except that a probe that itself reads 58 °C or more is never corrected downwards.
- Losing a probe that no active dimmer is linked to never trips anything (a zone that gets too hot does, whatever heats it): it raises "probe not reporting", and any job using it stops.
- Zones are added and removed at run time. A new zone's probes count as not reporting until they answer. Removing a zone sets the dimmers that heat it to 0 before their links go: it never counts as a lost probe and trips nothing. A probe added to a zone is a lost probe until it answers. Every rule here applies to whatever zones there are, exactly as to a fixed set.

## Lost probe response

This is for a zone with nothing left to go by: its only probe stops reporting (or is found stuck), or one of several does and the rest can't stand in for it ([control.md](control.md#several-probes-in-a-zone) has the rule), or the zone is set to stop when any probe fails. Its dimmers go to 0 at once, whatever the setting, but with no reading from that zone nothing can see whether the dimmer really turned them off. If 5 minutes pass and it still isn't reporting, the **Lost probe response** select decides what happens:

| Setting | What happens | Covers a dimmer channel stuck on? |
|---|---|---|
| **SCRAM (everything off)** (default) | SCRAM trips: every dimmer and relay off, latched until reset. | Yes: the relay cuts mains to the whole dimmer. |
| **Stepped (its dimmers off, SCRAM if unconfirmed)** | Its dimmers stay at 0 and everything else keeps heating, as long as each of them is also linked to another live zone whose dimmers are all at 0. That zone then sees any heat, and the runaway and over-temperature rules trip SCRAM. If that's not the case, or stops being the case, SCRAM trips. | Yes, through the other zone. |
| **Only its own dimmers off** | Its dimmers stay at 0, everything else keeps heating, nothing latches. | **No.** It trusts the dimmer. |

With Stepped or Only its own dimmers off, the event log notes the lost probe once, and again when it's back. The dimmers then resume by themselves.

Stepped only helps where a dimmer has a second zone linked to it (for example a basking lamp linked to the basking zone and the cool end, regulating on the hottest). A dimmer with only its own zone has nothing to confirm it's off, so Stepped trips SCRAM for it, just like the default.

With the independent watcher fitted, it still cuts the heat if a *watched* probe is silent for 10 minutes. It watches only the probes of zones a dimmer heats, worked out by the controller and sent to it, so a probe no dimmer uses never stops the heat there either. It goes by the links, not the mode: a dimmer that's Off but still linked to a zone counts as heating it, so unlink a vivarium you've unplugged rather than just turning its dimmer Off. With every probe silent it cuts after 2 minutes, whatever **Lost probe response** says. A probe the others are standing in for is taken off its list, for the same reason (see [watcher.md](watcher.md)).

## Self-tests

The controller checks its own safety hardware, with no extra wiring. The dimmer's zero-cross pulses only exist while mains reaches it, so they show whether the SCRAM relay is passing power. The ESP32's hardware pulse counter reads them on the dimmer's own pin without disturbing the dimmer.

| Check | When | On failure |
|---|---|---|
| SCRAM relay stuck closed (welded): relay off, but mains still at the dimmer | Every boot (the relay starts open), whenever no dimmer is active and no relay is on, after every trip, and a proof test on the **Self-test schedule** (12:07 daily by default) | "SCRAM relay fault" alarm. By default heating carries on under normal control, with the watcher's relay (if fitted) as the only cut-off until it's replaced; the **Welded SCRAM relay** setting can stop dimmers and relays instead |
| Watcher relay stuck closed or bypassed (if fitted): the watcher has opened, but mains still reaches the dimmer | Daily proof test | "SCRAM relay fault" alarm, "Watcher relay stuck closed" |
| No mains at the dimmer with the relay on: relay not closing, blown fuse, loose wire | Continuously while the relay is on | "SCRAM relay fault" alarm |
| Stuck probe: reading unchanged by even 0.1 °C for an hour while its lamps' output swung by 30 points or more | Continuously | Treated exactly like a lost probe |
| Clock battery: the DS3231 came up without valid time after being set before | At the first network time sync after boot | "Clock battery fault" alarm |
| Lamp or dimmer channel gives no heat: an Auto dimmer at 80 %+ for 20 min, 1 °C or more under target, and its zone not warming | Whenever that happens (at most every 2 h per dimmer) | The dimmer is switched off for 5 min. If its zone cools faster than it already was, the lamp works but can't keep up: "Dimmer N can't reach target". If nothing changes, the lamp gives no heat: "Dimmer N lamp or channel fault" (blown or unplugged lamp, or dead channel). Clears once the zone warms 1 °C with the dimmer on |
| Dimmer channel stuck on: every dimmer on a zone at 0 for 5 min, yet the zone rose 2 °C from its coolest within an hour and is above target | Continuously | SCRAM trip, naming the dimmer when it's the only one on that zone. A slower rise is taken for the room warming up. A heater on a relay (or anything else) that warms the zone this fast while its dimmers are at 0 looks the same, and trips it too |

- **Proof test** (on the [Self-test schedule](#self-test-schedule), 12:07 daily by default): lamps set to 0, SCRAM relay opened (pulses must stop), closed (pulses must return); with a watcher fitted, the watcher is then asked to open its relay (pulses must stop) and close it again. 15–35 s with the lamps and relays off; the PID state is held, so heating resumes where it was. It's postponed while a dimmer is self-tuning (12 hours at most). **Run self-test** runs it on demand.
- **What counts as mains at the dimmer:** the zero-cross pulse rate must be 80–135 per second (100 on 50 Hz mains, 120 on 60 Hz); under 5 means none. A rate in between or above, as an unconnected or noisy Z-C wire gives, is not judged at all, and a verdict must still hold on the next 1 s reading before it's reported, so interference can't raise "stuck closed" or flip it on and off. The **Dimmer mains (zero-cross)** sensor shows the rate.
- **Lamp checks use the heat itself**, so they need nothing extra but take time: a blown lamp shows up within about 25 minutes of its zone falling below target, a stuck channel within about 5 minutes of its zone overshooting.
- **Results:** every result goes to the event log. "Self-test" in HA shows "All OK" or lists the faults, and every fault counts as an alarm ("Alarms", "Any alarm", and the jobs' "any alarm" trigger).

## Self-test schedule

The relay proof test runs on **Self-test schedule**, a cron schedule: 12:07 every day by default. Relays are off for the 15–35 s it takes, so keep it clear of the times your relay jobs run.
Set it on the controller's page, **Tests** tab, under **Relay self-test** (every day, chosen days at a time, or custom cron), or
as the "Self-test schedule" text entity in Home Assistant. The fields are minute, hour,
day-of-month, month, day-of-week (0 or 7 is Sunday); `30 3 * * 0` is 03:30 on Sundays and
`0 12 1 * *` is noon on the 1st of each month. The minute must be a single number, so it runs at
most once an hour. Text the controller can't read is refused on the page; set from Home Assistant,
it raises an alarm saying why, and the last good schedule stays in use. **Run self-test** still runs
it at once. Each test takes the lamps and relays off for 15–35 s, so pick a quiet time.

## The Tests settings

On the **Tests** tab of the controller's page (and as config entities in Home Assistant, from
`packages/controller/tests.yaml`). The ranges are limited on purpose: nothing here can turn off a
check that trips SCRAM.

**Manual relay test** (for commissioning and fault finding): *Hold SCRAM relay open* or *Hold
SCRAM relay closed (outputs at 0)*. While it's on, every dimmer is held at 0 and the relays
are open, an alarm says so, and the scheduled proof test waits. Held closed, the relay closes
only once every output is at 0 and every relay has dropped, so it never makes onto a load;
a latched SCRAM still keeps it open. Watch **Dimmer mains (zero-cross)**: about 0 held open,
about 100 (50 Hz mains) held closed; the relay check judges both as usual. It's never restored at
boot and ends itself after 30 minutes.

| Setting | Default | Range | What it does |
|---|---|---|---|
| Welded SCRAM relay | Keep heating, raise an alarm | or: Stop dimmers and relays, raise an alarm | What a welded SCRAM relay does. "Stop" holds every dimmer at 0 and opens every relay until the relay is replaced |
| Lamp check | on | on / off | Off stops the lamp check and clears what it found (a stuck-on channel from the stuck-on check stays) |
| Lamp check: full power for | 20 min | 5–120 | How long a lamp at full power may go without warming its zone before it's checked |
| Lamp check: under target by | 1 °C | 0.5–3 | Only checked while the zone is at least this far under target |
| Lamp check: off for | 5 min | 2–15 | How long the lamp is switched off for the check |
| Lamp check: at most every | 2 h | 1–24 | At most one off-check per dimmer this often |
| Stuck-on check: dimmers off for | 5 min | 2–30 | Every dimmer on a zone at 0 this long … |
| Stuck-on check: rise of | 2 °C | 1–5 | … while the zone rises this much above its coolest, within an hour: SCRAM |
| Stuck probe check: unchanged for | 60 min | 15–240 | A probe that doesn't change this long while its lamps' output swings is treated as failed |
| Lost probe: respond after | 5 min | 1–30 | How long a used zone can be without the probes it needs before the **Lost probe response** applies |

The relay self-test's own setting, **Self-test schedule**, is above.
