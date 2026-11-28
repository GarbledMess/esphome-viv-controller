# Hardware and wiring

LOLIN S3 PRO pin map, verified against sch_s3_pro_v1.0.0. Every pin is a substitution in
`packages/hardware/lolin-s3-pro.yaml`; set any of them in your device config to change it.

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
