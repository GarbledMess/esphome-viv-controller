# Hardware and wiring

LOLIN S3 PRO pin map, verified against sch_s3_pro_v1.0.0 and the board itself. The board labels
each pin with its GPIO number on the underside, so "pin 4" below means the pin printed **4**.
Everything that switches mains (the dimmer and all five relays) is on the 3V3…VIN header and the
low-voltage parts (DS3231, RS485 board, watcher) on the other, to keep the wiring apart. Pins 9 and
10 are printed "SDA" and "SCL" but that is only a label: here they drive Aux 3 and Aux 4,
and the DS3231 is on 1 and 2.
Every pin is a substitution in `packages/hardware/lolin-s3-pro.yaml`; set any of them in your
device config to change it.

| Function | Pin printed on the LOLIN | Connects to (as printed on that module) |
|---|---|---|
| Dimmer zero-cross | 4 | Dimmer **Z-C** |
| Dimmer channels (heaters 1–4) | 5, 6, 7, 15 | Dimmer **D1**, **D2**, **D3**, **D4** |
| SCRAM relay (on the dimmer's live feed) | 16 | DFR0251 #1 **D** |
| Aux 1–4 | 17, 8, SDA 9, SCL 10 | DFR0251 #2–#5 **D** |
| (leave empty) | 18 | Glitches high at power-up, so it drives nothing |
| RS485 TX / RX | 40 / 41 | RS485 board **RXD** / **TXD** |
| I²C SDA / SCL (DS3231) | 1 / 2 | DS3231 **D** / **C** |
| Watcher "allows heating" (optional) | 39 (input) | C3 SuperMini **6** |
| Watcher proof-test request (optional) | 42 | C3 SuperMini **7** |
| Piezo buzzer (optional) | 3 | PS1240, other leg to GND (3 is a strapping pin, so nothing with a pull resistor goes on it) |
| 5 V in | VIN | IRM-20-5 **+V** |
| 3.3 V out | 3V3 | Dimmer **VCC**, DS3231 **+**, RS485 board **Vin** |

Module pin order, as printed:

| Module | Pins, end to end | Orientation |
|---|---|---|
| LOLIN S3 PRO | GND, 1, 2, TXD0 43, RXD0 44, 42, 41, 40, 39, 38 RGB, 0, 13 MISO, 12 SCK, 11 MOSI, GND, GND / 3V3, EN, 4, 5, 6, 7, 15, 16, 17, 18, 8, 3, SDA 9, SCL 10, 3V3, VIN | Labels on the underside; GND and 3V3 at the LOLIN logo end, USB-C at the other. From above with USB-C towards you, the 3V3…VIN header is on the left |
| RobotDyn 4-ch dimmer (logic) | VCC, GND, Z-C, D1, D2, D3, D4 | VCC at the end beside the "AC Dimmer - 4 channels" text |
| RS485 board (isolated) | TTL: Vin, TXD, RXD, GND · bus: A+, B+, ⏚ | Vin beside the "power" LED; A+ beside the mounting hole |
| DS3231 (Pi type) | +, −, D, C, NC | + on the square pad |
| DFR0251 relay | D, +, − · COM, NO, NC | |
| ESP32-C3 SuperMini (watcher) | 5V, G, 3.3, 4, 3, 2, 1, 0 / 5, 6, 7, 8, 9, 10, 20, 21 | Labels on the underside; 5V and 5 at the USB-C end. From above with USB-C away from you, the 5V, G … 0 row is on the right |
| IRM-20-5 | AC/L, AC/N (mains) · +V, −V (5 V) | Marked on the case |
| XY-MD02 probe | +, −, A+, B− | |

The RS485 board is **isolated**: its bus-side ⏚ is not connected to its TTL-side GND. Wire ⏚
to the GND rail so the bus shares a reference with the probes (they take their 5 V and GND from
the controller). Keep its Vin on 3V3, so its TXD (into the LOLIN and the watcher) is 3.3 V. Its
"B+" is the B line (B− on most boards).

Mains: supply live → (watcher relay COM→NO, if fitted; otherwise a link) → SCRAM relay COM→NO → dimmer AC-IN live. If your dimmer board has more than one AC-IN terminal, feed them all from the SCRAM relay's NO. The relays are self-tested (see [safety.md](safety.md)). The full wiring and design diagrams are in [design-and-wiring.html](design-and-wiring.html).

Probe ports: four GX16-4 panel connectors (pins on the box), all on the one RS485 bus.

| Pin | Signal |
|---|---|
| 1 | 5 V, through that port's 200 mA PTC (Multicomp MC36187, CPC FF02654, or any RXEF020) |
| 2 | GND |
| 3 | RS485 A |
| 4 | RS485 B |

- Any port takes one probe or a star hub at the vivarium feeding several. Every probe needs its own address, across all ports (8 at most).
- Keep the total cable under about 50 m. No termination resistors.
- Switch off before plugging or unplugging a probe: GX16 pins can short 5 V to GND as they mate. The PTC limits it to that port either way.
- Check 5 V at the furthest probe (4.8 V or more). A PTC drops a little with several probes behind it, so spread big stars across ports.

Power rails:
- **Dimmer, DS3231 and RS485 board VCC → 3V3.**
- **DFR0251 "+" → 5 V.**
- Common ground throughout.
- Relays use the **NO** contacts.
- **Don't use the LOLIN I²C socket with a STEMMA QT/Qwiic cable.** Its pin order is different.
