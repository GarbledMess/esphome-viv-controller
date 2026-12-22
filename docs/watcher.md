# Independent watcher (optional)

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

A second, independent controller: an ESP32-C3 (`packages/viv-watcher.yaml`) with its own relay in series with the SCRAM relay. It covers what the main controller can't check in itself, such as a firmware bug or a wrong setting that leaves the SCRAM relay closed while a zone overheats.

## What it does

- **How it watches:** it only listens to the RS485 probe bus (it never transmits), tapping the RS485 board's TXD line alongside the main board. It sees every probe answer the main controller sends for, so it needs no probes of its own.
- **What it watches is automatic:** the probes of every zone that at least one dimmer heats, and nothing else. A probe no dimmer uses can't overheat anything, so it's ignored, and an unused or unplugged probe never holds heating up. Link a dimmer to a zone, or add a zone and link it, and the watcher starts watching its probes; unlink or remove it and the watcher lets it go. Nothing needs turning on or off on the watcher. In a zone with several probes it watches each one with that zone's cut-off (shown by address: "Hot end #2", "Hot end #5"). If the zone's SCRAM is set to follow its coolest, its average or one chosen probe, a probe that doesn't decide it by itself is held to 58 °C instead, unless you set the zone a watcher cut-off of its own.
- **Probes that may be silent:** a lost probe the others stand in for ([control.md](control.md#several-probes-in-a-zone)), and the probes of a zone whose dimmers are all **Off** (an unplugged vivarium, say). Those are still held to the cut-off whenever they answer, but their silence cuts nothing. When it matters again, a silent one has 10 minutes to be heard. A lost probe that *can't* be stood in for still cuts the power after 10 minutes.
- **Calibrated probes** ([control.md](control.md#calibrating-the-probes)): the watcher hears what each probe itself reads, so the controller moves the cut-off it sends by the probe's correction (never above 58 °C), and both act at the same real temperature. The controller's page shows the corrected figures; the watcher's own page and messages show what the probe itself reads.
- **At most 16 probes** in all, as on the controller.
- **When it cuts power:** a watched zone at or above its **watcher cut-off**, a watched probe silent for 10 minutes, or, while any probe must answer, the bus quiet for 2 minutes (no probe has answered at all: the main controller has stopped polling, or every probe is lost). A cut latches, survives restarts, and is cleared with **Reset watcher** (on the controller's page, or in HA or on the watcher's own page). The main controller sees the cut on its "Watcher allows heating" line and turns everything off at once, and trips its own SCRAM too when the watcher stays open for a minute; press SCRAM reset there as well.
- **Restarting or updating the watcher while a dimmer is on** opens its relay, and the main controller turns everything off with it. If the watcher allows heating again within a minute, heating resumes by itself. If it doesn't, or it opens again within the hour, the controller takes it for a cut and trips SCRAM: press SCRAM reset afterwards.
- **At start-up** its relay stays open until it has heard every watched probe and the bus, so heating can't start until it's watching. With no dimmer linked anywhere, or every one Off, there's nothing to protect, so it allows heating without waiting for the bus.
- **Controller box (optional):** with `packages/watcher-box-sensor.yaml` and an AHT20 on its pins 3 and 4, it also cuts power if the controller box reaches its **controller box cut-off** (65 °C by default). With no sensor of its own reading, it uses the main board's ("Allowing heating (box reading from the controller)"), and the main board uses the watcher's in the same way. With neither, heating carries on. See [hardware.md](hardware.md#controller-box-fans-and-sensor-optional).
- **Proof test:** the main controller's scheduled self-test asks it to open (over the wire from LOLIN pin 42), checks mains is gone from the dimmer, then lets it close again.

## Settings: all on the controller's page

Everything is set on the main controller's page, **Tests → Independent watcher**:

| Setting | Default | What it does |
|---|---|---|
| Fitted | off | Turn on once the watcher is wired in. The controller then sends it its settings and checks its "allows heating" line |
| Controller box cut-off | 65 °C (40–70) | The watcher cuts power at this box temperature, by its own box sensor or, if that isn't reading, the main board's |
| Each watched zone's **cut-off** | its zone's max + SCRAM margin + 2 °C, at most 58 °C | Leave it blank for the default, which follows the zone's max and the SCRAM margin. A cut-off of its own must be above the zone's max and 25–58 °C |

By default the controller trips first and the watcher is the back-up, except where max + SCRAM margin is 58 °C or more: then both act at 58 °C, the highest either allows (the probes read to 60 °C).

The card also shows the watcher's state ("Allowing heating", "Waiting for Hot end probe", "Cut: …"), whether it allows heating (the line the controller acts on), each watched zone's probe, cut-off and what the watcher last read from it, and whether the watcher has the latest settings:

- **Up to date:** it holds exactly what the controller would send now.
- **Waiting for the watcher to take them:** sent (or being sent), not yet confirmed.
- **No answer from the watcher:** nothing valid by wire or over Wi-Fi.

**Link** says how the two are talking: **Wire**, or **Wi-Fi, because the wire is down**, with which way the wire has failed:

- **Nothing arrives on pin 18:** not a single byte for 10 seconds. A watcher on this version's firmware sends its state every 3 seconds even when it hears nothing, so the fault is between its pin 10 and pin 18, or it isn't running.
- **Something arrives on pin 18, but nothing valid:** a poor connection, or firmware that doesn't match.
- **Pin 18 works, but nothing reaches the watcher from pin 42:** the watcher says so itself. The fault is between LOLIN pin 42 and its pin 7.

The watcher's own log (its USB-C port) says every minute when it has heard nothing valid from the controller (on its pin 7), and how many bytes came anyway, so the two ends can be checked apart. "Watcher hears the controller", in HA and on its own page, says the same without a cable.

If the watcher hasn't taken the latest settings 10 minutes after they changed (or after start-up, or after "Fitted" was turned on), the controller raises the alarm **"Watcher hasn't taken the latest settings"** (on the page and in HA's "Alarms" and "Any alarm"). It doesn't stop heating: the watcher goes on with the settings it has.

## How the settings get there

They go over a wire pair of their own, not the network, so the watcher needs no Wi-Fi for any of this while the wire works:

- **LOLIN pin 42 → C3 pin 7:** the controller's messages: the settings, the proof test's "open" and "close", and Reset.
- **C3 pin 10 → LOLIN pin 18:** the watcher's answer to every message: which settings it holds (by fingerprint), its state, whether it allows heating, and what it last read from each probe. After 5 seconds of hearing nothing it sends the same by itself, marked as not an answer.

It's plain serial at 9600 baud. Every message carries a checksum (the same CRC as Modbus), so noise or a loose Dupont can only lose a message, never make one up; anything lost is simply sent again. The controller sends the settings as soon as anything changes and every 5 seconds until the watcher confirms it holds them, and asks it how it is every 2 seconds. If the watcher has no box sensor reading of its own, that question carries the main board's. The format is in `components/viv_core/watch_wire.h`.

The watcher keeps the settings in flash and applies them after any restart, so it goes on watching with the wire unplugged; the wire is only needed to change them, for the proof test and for the page. The wire carries no safety decision: the watcher still decides everything itself, from what it hears on the probe bus and, only if it has no working box sensor, the box temperature it's told. While the proof test wants it open, the controller repeats "open" every second, and the watcher closes again by itself 5 seconds after the last one, so a wire pulled out mid-test can't leave it open.

## Wi-Fi when the wire fails

If the watcher hasn't answered over the wire for 10 seconds, the controller sends everything over Wi-Fi as well: settings, the proof test and Reset. It goes on trying the wire, and uses it again as soon as it works.

- **It never does so quietly.** The alarm **"Watcher's wire is failing: using Wi-Fi instead"** (on the page, in HA's "Alarms" and "Any alarm", and on the buzzer if it's set to sound for alarms) stays for as long as the wire is down, and until it has worked for a minute. If Wi-Fi doesn't get through either for 30 seconds, it's **"No contact with the watcher, by wire or Wi-Fi"**. Neither stops heating.
- **What doesn't use Wi-Fi:** the "allows heating" line (C3 6 → LOLIN 39) and the watcher's own relay. The watcher still decides everything from the probe bus.
- **What it needs:** both boards on the same network, able to reach each other. Client or device isolation on the Wi-Fi blocks it. Both broadcast on UDP port 18512, so there are no addresses to set.
- **Security:** every message is signed with a key made from the `web_password` secret, which must be the same on both boards, and a recorded message can't be used again. The contents (temperatures, zone names) aren't encrypted.
- **More than one controller on the network:** give each controller and its watcher a word of their own, the same on both, or a watcher could take another controller's settings while its wire is down. In both devices' files: `substitutions:` → `watcher_pair: arty`.
- **Many zones:** with more than about 11 watched probes with long names, the page shows no watcher reading for the last ones while on Wi-Fi. They're still watched.

The code is `components/viv_radio` (sending), `components/viv_core/watch_radio.h` (signing) and `link_health.h` (when).

## Safeguards on the watcher

The watcher is the independent check, so it doesn't take the controller's word for everything. These are enforced on the watcher itself (`components/viv_core/watch_logic.cpp` and `watch_config.cpp`, unit-tested):

- **Cut-offs are clamped** to 25–58 °C (and the box's to 40–70 °C), whatever it's sent. Repeated or impossible probe addresses are dropped, and at most 16 probes are kept.
- **A probe can't be dropped at once.** When new settings leave out a probe the watcher has heard in the last 10 minutes, it goes on watching that probe for 15 minutes before letting it go. So a mistaken or bad update can't blind it straight away. A second update in that time doesn't restart or end the 15 minutes; putting the probe back ends it. During those 15 minutes the probe is held to its old cut-off but not to the 10-minute silence rule, because after a zone is removed the controller stops polling its probe, and that silence is expected. A probe that was already silent, or never heard, is dropped at once.
- **A probe added while it's running** has 10 minutes to be heard before it counts as silent, rather than stopping heating at once. At start-up every watched probe must be heard first, as before.
- **A box temperature from the controller** is used only while the watcher's own sensor isn't reading, and only for 2 minutes after it was sent. It can make the watcher cut, never stop it cutting on a probe.
- Its own cut, latch and reset work as before; the controller can only pass on a reset you ask for.

What it can't do: if the controller is wrong about which dimmers heat which zones, the watcher's list is wrong in the same way (15 minutes later, for a probe that's dropped). The hold-off is lost if the watcher restarts during it. Its cut-offs, the bus and silence checks, and its relay are still its own.

## Wiring

5 V and GND from the 5 V rail; watcher GPIO20 ← RS485 board TXD (the same wire as the LOLIN's pin 41); GPIO5 → its DFR0251 relay; GPIO6 → the LOLIN pin printed 39 ("allows heating"); GPIO7 ← the LOLIN pin printed 42 and GPIO10 → the LOLIN pin printed 18 (the serial pair above). Its relay's COM and NO go between the supply live and the SCRAM relay's COM. Pins suit an ESP32-C3 SuperMini; override the `pin_` substitutions for another board.

## Turning it off

Set **Fitted** off on the controller's page (it's off until you fit one) and put a link in place of the watcher relay's contacts. The relay is then free for another use.

## Its own page and Home Assistant

It's an ESPHome device of its own: adopt it in HA for its state ("Allowing heating", "Waiting for…", "Cut: …"), "Watcher allows heating", "Watcher tripped" and the "Reset watcher" button; its own web page has the same, as a fall-back. Built from the command line it needs a `watcher_api_encryption_key` in `packages/standalone/secrets.yaml`; from an ESPHome instance it gets its own key there. Its page uses the same `web_username` and `web_password` secrets as the controller's. None of this is needed for it to work: it's all on the controller's page, over the wire.
