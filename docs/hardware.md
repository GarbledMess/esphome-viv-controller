# Hardware and wiring

> [!CAUTION]
> **Mains electricity and heat: this can kill people and animals and start fires.** It's a hobby
> project, not a certified product. You use it entirely at your own risk, and you alone are
> responsible for anything that goes wrong. Read the [full warning](../README.md) first.

LOLIN S3 PRO pin map, verified against sch_s3_pro_v1.0.0 and the board itself. The board labels
each pin with its GPIO number on the underside, so "pin 4" below means the pin printed **4**.
Everything that switches mains (the dimmer and all five relays) is on the 3V3…VIN header and the
low-voltage parts (DS3231, RS485 board, watcher) on the other, to keep the wiring apart. Pins 9 and
10 are printed "SDA" and "SCL" but that is only a label: here they drive Relay 3 and Relay 4,
and the DS3231 is on 1 and 2.
Every pin is a substitution in `packages/hardware/lolin-s3-pro.yaml`; set any of them in your
device config to change it.

| Function | Pin printed on the LOLIN | Connects to (as printed on that module) |
|---|---|---|
| Dimmer zero-cross | 4 | Dimmer **Z-C** |
| Dimmer channels (dimmers 1–4) | 5, 6, 7, 15 | Dimmer **D1**, **D2**, **D3**, **D4** |
| SCRAM relay (on the dimmer's live feed) | 16 | DFR0251 #1 **D** |
| Relay 1–4 | 17, 8, SDA 9, SCL 10 | DFR0251 #2–#5 **D** |
| RS485 TX / RX | 40 / 41 | RS485 board **RXD** / **TXD** |
| I²C SDA / SCL (DS3231) | 1 / 2 | DS3231 **D** / **C** |
| Watcher "allows heating" (optional) | 39 (input) | C3 SuperMini **6** |
| Serial to the watcher (optional) | 42 (out) | C3 SuperMini **7** |
| Serial from the watcher (optional) | 18 (in) | C3 SuperMini **10**. 18 glitches high at power-up, harmless on an input |
| Box fans 1 and 2 (optional, box-fans.yaml) | TXD0 43, RXD0 44 | Fan control wires (fan + to 5 V, − to GND) |
| Box sensor (optional, box-fans.yaml) | 1 / 2 (shared with the DS3231) | AHT20 module **SDA** / **SCL**, its power from 3V3 |
| Piezo buzzer (optional) | 3 | PS1240, other leg to GND (3 is a strapping pin, so nothing with a pull resistor goes on it) |
| 5 V in | VIN | IRM-20-5 **+V** |
| 3.3 V out | 3V3 | Dimmer **VCC**, DS3231 **+**, RS485 board **Vin**, box sensor (if fitted) |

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
| AHT20+BMP280 module (box sensor) | VCC, GND, SCL, SDA (as printed: the order varies between makers) | |
| Pi Hut 30 mm 5 V fan | 5 V, GND, control (the listing doesn't give the wire colours: check yours) | |

The RS485 board is **isolated**: its bus-side ⏚ is not connected to its TTL-side GND. Wire ⏚
to the GND rail so the bus shares a reference with the probes (they take their 5 V and GND from
the controller). Keep its Vin on 3V3, so its TXD (into the LOLIN and the watcher) is 3.3 V. Its
"B+" is the B line (B− on most boards).

Mains: supply live → 10 A time-delay inlet fuse (covers everything in the box) → live bus → (watcher relay COM→NO, if fitted; otherwise a link) → SCRAM relay COM→NO → **switched live**. The switched live feeds the dimmer's AC-IN live and every relay's COM, so a SCRAM trip or a watcher cut removes power from the dimmers and all four aux outputs: any aux can run a heat source. If your dimmer board has more than one AC-IN terminal, feed them all from the switched live. Only the IRM-20-5 (through F1, a 1 A time-delay fuse for its own branch) and the watcher relay take the unswitched live from the live bus. The relays are self-tested (see [safety.md](safety.md)). The full wiring and design diagrams are in [design-and-wiring.html](design-and-wiring.html).

Probe ports: four GX16-4 panel connectors (pins on the box), all on the one RS485 bus.

| Pin | Signal |
|---|---|
| 1 | 5 V, through that port's 200 mA PTC (Multicomp MC36187, CPC FF02654, or any RXEF020) |
| 2 | GND |
| 3 | RS485 A |
| 4 | RS485 B |

- Any port takes one probe or a star hub at the vivarium feeding several. Every probe needs its own address, across all ports (8 at most, for the 5 V supply). A zone on the controller's page uses one or several of them, by address.
- Keep the total cable under about 50 m. No termination resistors.
- Probes can be plugged in and out with the power on. GX16 pins can touch 5 V to GND as they mate, which that port's PTC is there to limit. Not yet tested on the real box: do the Probe ports step under Commissioning in [design-and-wiring.html](design-and-wiring.html#commissioning) first.
- Check 5 V at the furthest probe (4.8 V or more). A PTC drops a little with several probes behind it, so spread big stars across ports.

Power rails:
- **Dimmer, DS3231 and RS485 board VCC → 3V3.**
- **DFR0251 "+" → 5 V.**
- Common ground throughout.
- Relays use the **NO** contacts.
- **Don't use the LOLIN I²C socket with a STEMMA QT/Qwiic cable.** Its pin order is different.

## Controller box fans and sensor (optional)

`packages/hardware/box-fans.yaml` on the main board, and `packages/watcher-box-sensor.yaml` on the
watcher. Leave either out and nothing else changes. Add them in your device's file next to the main
package:

```yaml
packages:
  viv: github://GarbledMess/esphome-viv-controller/packages/viv-controller.yaml@main
  box_fans: github://GarbledMess/esphome-viv-controller/packages/hardware/box-fans.yaml@main
```

and on the watcher:

```yaml
packages:
  watcher: github://GarbledMess/esphome-viv-controller/packages/viv-watcher.yaml@main
  box_sensor: github://GarbledMess/esphome-viv-controller/packages/watcher-box-sensor.yaml@main
```

**Sensor.** An AHT20 (an AHT20+BMP280 module is fine; the BMP280 isn't used). The AHT20's I²C
address is fixed at 0x38, so it can share the DS3231's bus (0x68); the BMP280 sits at 0x76 or
0x77, also clear. Power it from 3.3 V so its pull-ups hold SDA and SCL at 3.3 V. Anywhere inside
the box will do.

**Fans.** 5 V fans with their own control wire, such as the Pi Hut 30 mm "software controllable"
fan (0.2 A max each): + to 5 V, − to GND, control wire to pin 43 (and 44 for a second; pin 18
now carries the watcher's answers, so two is the most). Both fan pins switch together. Before relying on it, measure what the control wire
draws at 3.3 V: the listing doesn't say, and a LOLIN pin is only meant for a few mA.

| Setting (main board) | Default | What it does |
|---|---|---|
| Box fans on at | 40 °C | Fans on at this temperature, off 3 °C below it |
| Box fans always on | off | Runs them regardless |
| Box SCRAM at | 60 °C (40–70) | The box at or above this trips SCRAM, latched like any other trip |

Both box sensors are optional, and **one is enough for both boards**. Each board goes by its own sensor
while that reads. If it has none, or its own has been silent for 2 minutes, it goes by the other board's,
passed on over the link between them (the wire, or Wi-Fi while the wire is down):

| Sensor on | Box fans and "Box SCRAM at" | Watcher's cut-off |
|---|---|---|
| Both | main board's | watcher's own |
| Main board only | main board's | main board's |
| Watcher only | watcher's | watcher's own |
| Neither | fans always on, no box SCRAM | none |

- **It needs** the watcher wired in and "Independent watcher fitted" on, and both boards on a version that
  shares. A board on an older version just goes on as before.
- **With only the watcher's sensor,** still include `box-fans.yaml` on the main board for the fans and
  the box SCRAM. The log says at start-up that the main board's AHT20 failed, and "Controller box
  temperature" is unavailable; that's harmless.
- **What's shown:** "Box fans" and the SCRAM reason say "by the watcher's sensor", and the watcher's state
  says "Allowing heating (box reading from the controller)".
- **One sensor is one point of failure:** if it reads wrong, both boards are wrong. With one each, they
  check the box independently.

With no reading from either for 2 minutes, the fans run all the time. A missing or silent sensor never
stops heating, on either board.

| Setting (watcher, on the controller's page: Tests, Independent watcher) | Default | What it does |
|---|---|---|
| Controller box cut-off ("Watcher box cut-off") | 65 °C (40–70) | The watcher cuts dimmer power at this box temperature |

The controller sends the cut-off to the watcher with the rest of its settings. The
watcher acts only on a reading at the cut-off or above. If its own sensor hasn't been heard for
10 minutes and the main board's isn't standing in, it goes on allowing heating and its state reads
"Allowing heating (no box sensor reading)". Its sensor goes on the C3
SuperMini's pins 3 (SDA) and 4 (SCL), which sit next to its 3.3 and G pins, so the module's four
wires go to four adjacent pins.

70 °C is the ceiling for both cut-offs because the DS3231 (commercial grade) and the IRM-20-5 are
both rated to 70 °C. Keep "Box SCRAM at" above "Box fans on at", and the watcher's cut-off above
"Box SCRAM at", so the fans act first, then the controller, then the watcher.
