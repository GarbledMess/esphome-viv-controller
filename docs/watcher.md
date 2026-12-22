# Independent watcher (optional)

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

A second, independent controller: an ESP32-C3 (`packages/viv-watcher.yaml`) with its own relay in series with the SCRAM relay. It covers what the main controller can't check in itself, such as a firmware bug or a wrong setting that leaves the SCRAM relay closed while a zone overheats.

## What it does

- **How it watches:** it only listens to the RS485 probe bus (it never transmits), tapping the RS485 board's TXD line alongside the main board. It sees every probe answer the main controller sends for, so it needs no probes of its own.
- **What it watches is automatic:** the probes of every zone that at least one dimmer heats, and nothing else. A probe no dimmer uses can't overheat anything, so it's ignored, and an unused or unplugged probe never holds heating up. Link a dimmer to a zone, or add a zone and link it, and the watcher starts watching its probes; unlink or remove it and the watcher lets it go. Nothing needs turning on or off on the watcher. In a zone with several probes it watches each one, all with that zone's cut-off (shown by address: "Hot end #2", "Hot end #5").
- **A lost probe the others stand in for** ([control.md](control.md#several-probes-in-a-zone)) is taken off the watcher's list, or its 10-minute silence would cut the power although the controller has decided it's safe to carry on. It goes back on the list when it answers again. The zone's other probes are still watched. A lost probe that *can't* be stood in for stays on the list, so the watcher still cuts the power for it.
- **At most 16 probes** in all, as on the controller.
- **When it cuts power:** a watched zone at or above its **watcher cut-off**, a watched probe silent for 10 minutes, or the bus quiet for 2 minutes (the main controller has stopped polling). A cut latches, survives restarts, and is cleared with **Reset watcher** (on the controller's page, or in HA or on the watcher's own page). The main controller sees the cut on its "Watcher allows heating" line and trips its own SCRAM too; press SCRAM reset there as well.
- **At start-up** its relay stays open until it has heard every watched probe and the bus, so heating can't start until it's watching. With no dimmer linked anywhere there's nothing to protect, so it allows heating without waiting for the bus. Once it has watched a probe, a quiet bus cuts power even if every dimmer has since been unlinked.
- **Controller box (optional):** with `packages/watcher-box-sensor.yaml` and an AHT20 on its pins 3 and 4, it also cuts power if the controller box reaches its **controller box cut-off** (65 °C by default). With no sensor there, or one that stops answering, heating carries on and the state reads "Allowing heating (no box sensor reading)". See [hardware.md](hardware.md#controller-box-fans-and-sensor-optional).
- **Proof test:** the main controller's scheduled self-test asks it to open (over the wire from LOLIN pin 42), checks mains is gone from the dimmer, then lets it close again.

## Settings: all on the controller's page

Everything is set on the main controller's page, **Tests → Independent watcher**:

| Setting | Default | What it does |
|---|---|---|
| Fitted | off | Turn on once the watcher is wired in. The controller then sends it its settings and checks its "allows heating" line |
| Controller box cut-off | 65 °C (40–70) | The watcher's own box sensor, if it has one, cuts power at this |
| Each watched zone's **cut-off** | its zone's max + SCRAM margin + 2 °C, at most 58 °C | Leave it blank for the default, which follows the zone's max and the SCRAM margin. A cut-off of its own must be above the zone's max and 25–58 °C |

The default keeps what the old fixed cut-offs (57, 52 and 48 °C) meant: they were the three starting zones' SCRAM points (max 45, 40 and 36 °C + the default 10 °C SCRAM margin) plus 2 °C, so the controller always trips first and the watcher is the back-up. 58 °C is the controller's own SCRAM ceiling (the probes read to 60 °C).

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

It's plain serial at 9600 baud. Every message carries a checksum (the same CRC as Modbus), so noise or a loose Dupont can only lose a message, never make one up; anything lost is simply sent again. The controller sends the settings as soon as anything changes and every 5 seconds until the watcher confirms it holds them, and asks it how it is every 2 seconds. The format is in `components/viv_core/watch_wire.h`.

The watcher keeps the settings in flash and applies them after any restart, so it goes on watching with the wire unplugged; the wire is only needed to change them, for the proof test and for the page. The wire carries no safety decision: the watcher still decides everything from what it hears on the probe bus. While the proof test wants it open, the controller repeats "open" every second, and the watcher closes again by itself 5 seconds after the last one, so a wire pulled out mid-test can't leave it open.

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
- Its own cut, latch and reset work as before; the controller can only pass on a reset you ask for.

What it can't do: if the controller is wrong about which dimmers heat which zones, the watcher's list is wrong in the same way (15 minutes later, for a probe that's dropped). The hold-off is lost if the watcher restarts during it. Its cut-offs, the bus and silence checks, and its relay are still its own.

## Wiring

5 V and GND from the 5 V rail; watcher GPIO20 ← RS485 board TXD (the same wire as the LOLIN's pin 41); GPIO5 → its DFR0251 relay; GPIO6 → the LOLIN pin printed 39 ("allows heating"); GPIO7 ← the LOLIN pin printed 42 and GPIO10 → the LOLIN pin printed 18 (the serial pair above). Its relay's COM and NO go between the supply live and the SCRAM relay's COM. Pins suit an ESP32-C3 SuperMini; override the `pin_` substitutions for another board.

## Turning it off

Set **Fitted** off on the controller's page (it's off until you fit one) and put a link in place of the watcher relay's contacts. The relay is then free for another use.

## Its own page and Home Assistant

It's an ESPHome device of its own: adopt it in HA for its state ("Allowing heating", "Waiting for…", "Cut: …"), "Watcher allows heating", "Watcher tripped" and the "Reset watcher" button; its own web page has the same, as a fall-back. Built from the command line it needs a `watcher_api_encryption_key` in `packages/standalone/secrets.yaml`; from an ESPHome instance it gets its own key there. Its page uses the same `web_username` and `web_password` secrets as the controller's. None of this is needed for it to work: it's all on the controller's page, over the wire.

## Updating from the firmware with a fixed probe list

The watcher used to have its own list of three probes in YAML, each with "Zone N watched" and "Zone N watcher cut-off" entities on its own page. They're gone:

1. **Add one wire:** C3 pin 10 → LOLIN pin 18 (power off first). The existing LOLIN 42 → C3 7 wire stays, but now carries serial instead of an on/off level. If you had a third box fan on pin 18, it comes off: two box fans are the most now.
2. Update the **controller** first, then the **watcher**. (Until both are updated the page shows "No reply from the watcher", and the alarm comes after 10 minutes. The scheduled proof test can't open an old watcher, so it reports the watcher step as failed until then.)
3. On its first boot with this firmware, the watcher carries on with what it had: the probes at addresses 1, 2 and 3 whose "Zone N watched" was on, with their stored cut-offs (and the stored box cut-off). That's only until the controller sends its settings, which it does within seconds; from then on the watcher watches exactly the probes of heated zones. If the old YAML gave the probes other addresses, set `old_addresses: [..]` under `viv_watcher:` for that first boot.
4. The controller doesn't import the old cut-offs: every zone starts with the default (max + SCRAM margin + 2 °C), which is what the old defaults were. If you'd changed a cut-off on the watcher, set it again on the controller's page.
5. Home Assistant drops the old "Zone N watched", "Zone N watcher cut-off", "Controller box watched", "Controller box watcher cut-off" and "Zone N temperature (watcher)" entities from the watcher; delete them in HA if it keeps them as unavailable. The controller gains "Watcher box cut-off".
