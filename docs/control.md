# Control: zones, dimmers, tuning and schedules

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

## How control works

- **Zones** are the parts of a vivarium that are kept at a temperature, each with **one or more** XY-MD0x probes. You add, change and remove them on the controller's page (**Zones**), with no rebuild; up to 16. Each zone has:
  - a **name**, and a stable **id** that never changes or gets reused (jobs and Home Assistant's actions name a zone by it)
  - its **probes**: up to 8, by Modbus address (2–247), and 16 in all. A probe belongs to one zone. How a zone uses several is [below](#several-probes-in-a-zone)
  - **A silent probe nothing uses** (no dimmer that isn't Off heats its zone) is only asked about once a minute, so an unplugged or spare probe doesn't fill the bus and the log with timeouts. A probe a dimmer uses is asked every 5 s, so a glitch clears well before it counts as lost (30 s), and any probe that answers is read every 5 s.
  - a **schedule** (up to 12 points per day)
  - a **min temperature** (5–50 °C) and a **max temperature** (20–55 °C), at least 1 °C apart
- **Dimmers 1–4** are the four dimmer channels, fixed by the hardware.
  - **Linking:** each dimmer can heat **any combination of zones**, and a zone can be heated by several dimmers: tick them under **Dimmers → Heats** on the page. A new controller has no zones and no links.
  - **Mode:** Off, Auto or Manual.
  - **Regulation:** an Auto dimmer regulates on the **average**, **coolest** or **hottest** of its linked zones ("Dimmer N regulates on"), against that zone's target (or the average target).
  - **Shared zones:** when several Auto dimmers regulate the same zone, their efforts add up. Each dimmer's gains are divided by the number of Auto dimmers on its busiest zone, so two lamps on one zone push no harder together than one would alone. In simulation, two self-tuned dimmers on one zone without this oscillated by up to 12.5 °C peak to peak.
- **Limits** apply in every mode:
  - **Within 1 °C of a zone's max**, every dimmer linked to that zone throttles down to 0.
  - **Below a zone's min**, its linked Auto dimmers go to full output until the zone is 0.5 °C above min. The max limit still wins.
  - **Targets** are always kept between min and max − 1 °C.
- **SCRAM** cuts all dimmer and relay power when any zone reaches **max + SCRAM margin** (10 °C by default, adjustable 2–20 °C). The trip point never goes above **58 °C**, inside the probes' rated range (−40 to +60 °C); zone max is limited to 55 °C.
- **Soft start:** dimmer output rises at most 25 % a second (0 to full in 4 s), so cold lamps warm up gradually with no inrush. Output falls instantly.

## Several probes in a zone

Each zone's **Settings** say how it uses its probes. With one probe they make no difference.

| Setting | Default | Choices |
|---|---|---|
| **Heating follows** | The hottest probe | The hottest, the coolest, the average, or one you pick |
| **SCRAM follows** | The hottest probe | The same. This is the temperature held against the zone's max, and that trips SCRAM |
| **If one probe fails** | Carry on with the rest | Or: stop heating the zone |
| **Only if they're within** | 5 °C (1–20) | How much hotter than the rest the failed probe may have been for them to stand in for it |

**When one probe is lost** (silent for 30 s, or stuck) there's always an alarm naming it. Then, with
**Carry on with the rest**:

- The controller knows how far apart the zone's probes have been: the most that each has read above
  each other one in the last 24 hours, kept over restarts.
- If a probe that still works was never further below the lost one than **Only if they're within**,
  the rest stand in and the zone keeps heating. The spot the lost probe was in could then be hotter
  than the page shows by up to about that much, so keep the zone's max that far below what your
  animal can bear.
- If the lost one had been hotter than all the rest by more than that, they can't see what it saw:
  the zone's dimmers go to 0 at once, and if it's still lost after 5 minutes the
  **Lost probe response** applies ([safety.md](safety.md#lost-probe-response)).
- A lost probe that had been the cooler one never stops the heating.
- If the probes haven't been seen working together yet (a probe just added, say), nothing is known
  about the gap, so they can't stand in.

A single probe chosen for **Heating follows** or **SCRAM follows** is replaced by the hottest of the
others while it's lost and they stand in. The over-temperature limit is stricter than the setting
when a zone has stopped: any probe still working in it can trip SCRAM.

Humidity is the average of the probes that work, or the chosen one's if heating follows one you pick. The zone's graphs, jobs (`z1t`), the SD card log and
Home Assistant all use the temperature that heating follows; in a zone with several probes, each probe's
own reading is logged, graphed (the zone's **History** tab) and in Home Assistant as well.

## PID tuning: automatic, nothing to do

Each Auto dimmer is a standard PI controller: it adjusts the lamp until its zone sits on the target. Two things make it behave the same all year without anyone tuning it.

**Output is lamp power, not dimmer setting.** A phase-angle dimmer's power isn't proportional to its setting: for a resistive lamp, the same step changes power about three times more at 50 % than at 20 %. Left alone, a dimmer tuned while holding at 20 % in summer would respond roughly three times harder at 50 % in winter, enough to make it oscillate. The firmware converts the power it wants into the right dimmer setting, so the controller sees the same response at any operating point. "Dimmer N output", manual % and minimum boost are all lamp power. In simulation, this alone took vivariums that oscillated in winter (and some in summer) to settling identically in both.

**Each dimmer measures its own vivarium and tunes itself:**

- **Out of the box** every dimmer runs on safe default gains (Kp 0.07, Ki 0.0001): stable in every vivarium simulated, but slow to settle.
- **A dimmer retunes itself** when any of these is true:
  - it has never been tuned, or its zone links changed;
  - at the same target (within 1 °C), it now needs clearly more or less lamp power to hold it than when it was tuned (more than 15 percentage points). Typical causes are a change of season, a colder room or a different lamp;
  - 60 days have passed since its last tune (backstop).
- **When it runs:** only once it has held its target for 20 minutes with its schedule flat for at least the next 4 hours, and one dimmer at a time. Auto dimmers sharing a zone with it hold their output during the test, so it measures this dimmer alone. The test is dropped, and the old gains kept, if the dimmer leaves Auto, loses power or its reading, or its target moves by 1 °C or more, so a test never holds a zone at its day temperature into the night. One that runs past 12 hours is dropped too, and isn't tried again until something changes. The "holding power changed" check only compares like with like: same target, and the same dimmers sharing its zones as when it was tuned.
- **The test:** ESPHome's built-in relay test. It holds the target and steps the lamp's power up and down by the same amount either side of the level holding it (e.g. 0–34 % around 17 % in summer, 46–100 % around 73 % in winter), then measures how the zone responds. Expect a deliberate swing around the target, typically ±0.5 °C and up to about ±1.5 °C in a small vivarium with a slow-reacting probe, for 1–10 hours.
- **The result** is converted to the Ziegler–Nichols PI rule and saved as that dimmer's Kp/Ki, kept across reboots. The controller is PI only: there is no derivative term and no Kd setting. The event log records each start, with the reason, and each result. "Dimmer N autotune running" shows a test in progress.

Optional controls: **Automatic PID tuning** (on by default) turns self-tuning off, and **Dimmer N retune now** forces a fresh test. While something overrides the PID (minimum boost, the max throttle, SCRAM or a stale probe), its integral tracks the power the lamp is actually getting. When the override ends it carries on from there, with no jump and no wind-up. In testing, the old approach (zeroing the integral) could lock into an 18–23 °C cycle between boost and PID after a sudden cold room; tracking settled. The integral never goes negative, because a lamp can't cool. A reboot cancels a running test; it starts again at the next suitable hold.

## Schedules

Each point means: *at this time, start moving to this temperature over the ramp duration, using this ramp style*. If a new point starts while a ramp is still running, the next ramp starts from the current value.

| Style | Shape |
|---|---|
| `step` | Jumps immediately |
| `linear` | Straight line |
| `smooth` | S-curve: slow start and finish |
| `ease-in` | Slow start, faster finish (sunrise-like) |
| `ease-out` | Fast start, gentle settle |

The text format is what Home Assistant's `set_zone_schedule` action takes:

```
07:30=34/ease-in/90;19:30=24/smooth/90
```

Format: `HH:MM=temperature/style/ramp-minutes`, with points separated by `;`.
- Temperatures from 5 to 65 °C.
- Ramps from 0 to 720 minutes.
- Up to 12 points per zone.
- An invalid schedule is rejected, and the old one is kept.

If the clock isn't set, each zone uses the **coolest temperature in its schedule**.

## Finding probes and giving them addresses

ESPHome's own `modbus` component does all the work on the probe bus: sending each request, waiting
for the answer, checking it, and timing the gaps between requests (the same 200 ms wait and 100 ms
gap the first firmware used). The controller only decides what to ask it: each zone's probe every
5 seconds, address 1 for new probes, and the addresses below.

**Probes** on the page lists every probe on the bus, with its reading and the zone that uses it.
After a restart, addresses 1 to 32 (where the controller puts probes) are each asked once, so the
probes plugged in show up within about 10 seconds. From then on only the addresses a probe has had
are asked, one every 2 seconds in turn, so one that's unplugged soon shows as not answering. (Each
silent address costs a warning in ESPHome's `modbus` log, so silent addresses aren't asked for ever;
that log is turned down to errors. The controller's own `viv_control.probes` log says when a probe
is given an address and whether it confirmed it. To see every frame on the bus, set the logger to
`VERBOSE` and `modbus: VERBOSE`.)
**Find probes** asks every address from 1 to 247, in between the zones' own readings (which carry
on as normal), and takes about a minute and a half.

**Adding a probe:** plug it in. Every XY-MD02 comes set to address 1, and the controller checks
address 1 every 3 seconds. When a probe answers there three times running (and once addresses 1 to
32 have all been asked since start-up), it's told to take the lowest free address: one no zone uses
and that isn't kept for another probe (2, then 3, …). It's told once, and not again until it has
been unplugged. The page shows it as **New probe**, "Set to address 5". If the probe doesn't confirm
it, the page says so; the address is kept for it anyway, since a probe can store an address and the
confirmation still be lost.

An XY-MD02 only uses its new address from its next power-up, and has no restart command, but that
doesn't need a step of its own: once the page says it's set, take the probe out and put the next new
one in. When you connect them all where they belong, each comes up at its own address, ready for
**Add as zone**. Address 1 is never a zone's, and nothing is given it, so it's
always free for the next new probe.

Probes already connected, in zones or not, can stay connected while you add new ones: they keep
being read, and a new probe is never given an address one of them has.

**Plug new probes in one at a time.** Two or more new ones plugged in together all answer at address
1 at once, so their replies collide and fail their checksum: nothing there answers cleanly, and
nothing is given out until all but one are unplugged. (XY-MD02s have no serial number or other way
to tell them apart on the bus.)

**Addresses kept for probes:** every address a probe has answered at, and every address given to a
probe that hasn't answered there yet, is kept for that probe, over restarts too, so a probe on the
shelf never finds another at its address. The page lists the ones whose probe isn't answering now,
under **Kept for probes not plugged in**, each with a **Free** button for when that probe is gone
for good. (Firmware before this kept a single list, which could hold addresses a probe never
took; its addresses show here as "given to a probe, never answered there", ready to be freed.)

You can still give any probe another address yourself (**Change its address to**, 2–247), as long
as that address isn't kept for another probe.

Changing the address of a probe a zone uses takes the zone with it: the zone's dimmers are at 0
until the probe, powered up again, answers at its new address.

A new controller has no zones and no jobs: there are none until you add them. Earlier firmware
set up Zone 1–3 and a "Lights" job by itself on every controller; the first start with this one
removes them where they're still as that firmware made them (a zone still named "Zone N", the job's
text unchanged). Their dimmers go to 0 first. A zone you renamed or a job you changed is kept.

`packages/probe-readdress.yaml` (a one-off firmware just for re-addressing) is no longer needed,
but still works.

A zone set up on address 1 by earlier firmware keeps working, but while one does, new probes aren't
given addresses: move it (**Change its address to**) to turn that back on.

## Calibrating the probes

Probes don't all read the same. Each can have a **correction**, added to everything it reads: up to
20 °C and 50 % RH either way, in tenths. There are two ways to set them, both on **Probes**:

- **One at a time:** open the probe and change its **Correction**. One that reads 2 °C too hot needs
  -2; 0 is no correction. What the probe itself reads is shown underneath.
- **Match probes:** tick the probes and press **Match**. It works out each one's correction so they
  all read the same: their average, or what a meter beside them shows. Temperature and humidity are
  chosen separately, and humidity is left alone unless you ask. Ticking one probe and typing in the
  meter's reading corrects just that one.

To compare probes, put them right beside each other, away from lamps and draughts, and leave them
for half an hour first. Matching them to each other makes them agree; only a meter you trust makes
them right.

- **It applies everywhere:** heating, min and max, SCRAM, jobs, graphs, the SD card and Home
  Assistant all use the corrected reading. What was logged before stays as it was.
- **It belongs to the probe:** kept by address over restarts, it goes with the probe to another
  zone or a new address, and is dropped when its address is freed.
- **Changing it isn't taken for heat.** The reading jumps, so the checks that compare it with an
  earlier one (a dimmer stuck on, the lamp check, a self-tune) start again. If the corrected
  temperature is really over the trip point, SCRAM trips at once.
- **A probe that itself reads 58 °C always trips SCRAM,** whatever its correction, because the probes
  are only rated to 60 °C. With a correction of -10 °C the power is therefore cut at 48 °C corrected at
  the latest, even if the zone's max is higher. The page says so from -3 °C.
- **It's one correction for every temperature.** If a probe is right when cool but wrong when hot,
  set it at the temperature that matters most, near the zone's daytime target.

A wrong correction makes a zone that much hotter or cooler than the page says, and moves SCRAM
and the watcher's cut-off with it.

## Names

Everything can be given a name of its own, up to 24 characters (40 for a job): zones and jobs (their own forms),
and dimmers, relays and probes (**Name**, at the top of each one's settings). The name is kept
on the controller and used everywhere: the page, the event log, alarms, SCRAM's reasons and job
labels. Clearing a dimmer's or relay's name puts it back to its own ("Dimmer 2", "Relay 1"); a probe
with no name is called by its address. A probe keeps its name when its address changes, and adding
a named probe as a zone starts the zone with the probe's name. A new probe is named once it has an
address of its own.

Home Assistant's dimmer and relay entities take the name at the next build ("Basking lamp
mode" for what was "Dimmer 1 mode"), as the zones' and jobs' do: the page says Home Assistant is
behind until then. A renamed entity is a new one to Home Assistant (a new entity id): automations
and dashboards using the old one need changing, and the old one is left unavailable to remove. No two
dimmers or relays can share a name, or take another's own name ("Dimmer 2").

The page's sections (Overview's status, the Settings sections, each dimmer's and relay's
settings) come from the controller (`/api/sections`, recorded when the firmware is built), not from
ESPHome's web server, which from ESPHome 2026.12 no longer makes them.

## Adding, changing and removing zones

Zones are a list kept on the controller, not in YAML: **Zones → Add zone** on the page asks for a
name and which probes are in it. A new zone starts with the first zone's schedule and no dimmer;
tick the dimmers that heat it under **Dimmers**. Open a zone's **Settings** to rename it, change its
probes and how it uses them, or change its min and max.

- **A probe added to a zone** counts as lost until it answers, so with no other probe that can stand
  in for it, the zone's dimmers go to 0 until it does (see
  [safety.md](safety.md#lost-probe-response)). Plug it in and give it its address first.
- **Removing a zone** sets every dimmer that heats it to 0 first, then drops their links, then the
  zone. A dimmer left heating no zone stays at 0 ("Dimmer N has no zone linked" if it isn't Off).
  Its schedule and history go with it. A job that reads it shows an error until you change the job.
- **Ids are stable:** zones keep their ids when others come and go, so dimmer links, jobs
  (`z4t`), each zone's stored schedule and each dimmer's self-tune record stay with the right zone.
  A dimmer retunes only when the zones it heats change, not when another zone is added or removed.
- **The independent watcher** follows the list by itself (see [watcher.md](watcher.md)): it
  watches the probes of every zone a dimmer heats, sent to it over the wire between them when the zones or links
  change. A probe it stops watching is kept watched for 15 minutes first.
- **The SD card log's columns** are the zones (and the probes of those with several) at start-up: one added since is logged from the
  next restart, and a removed one logs blanks until then.

The controller polls each zone's probe every 5 s itself (function 0x04, registers 0x0001–0x0002:
temperature and humidity ×10), on the RS485 bus at 9600 baud.

Dimmers and relays are fixed by the board: 4 of each, set in `packages/controller/vivarium.yaml`.
Each dimmer's tuning and each relay's statistics are stored separately, so they stay put whatever
happens to the zones.
