#!/usr/bin/env python3
"""Generates the body of reptile-thermostat.yaml (everything after the hardware
section) so the per-zone / per-heater entities stay consistent."""

NZ = 3   # zones = probes
NS = 4   # heat sources = dimmer channels
NJ = 8   # jobs (aux relays / Home Assistant actions on a schedule or condition)

out = []
w = out.append

DEF_DAY = [34, 30, 28]
DEF_NIGHT = [24, 24, 22]
DEF_MIN = [20, 20, 18]
DEF_MAX = [45, 40, 36]

w("""# -----------------------------------------------------------------------------
# Model
#   Zone N  = probe N (temperature/humidity), with day/night target, min, max.
#   Heater M = dimmer channel M. Each heater can be linked to any set of zones;
#   each zone can be linked to any set of heaters.
#   A heater in Auto regulates on the average / coolest / hottest of its
#   linked zones against that zone's (or the average) target.
#   Max limit: linked heaters throttle to 0 over the last 1 C below max.
#   Min limit: linked heaters in Auto go to full output until min + 0.5 C.
#   SCRAM: any zone reaching max + SCRAM margin cuts all heater power.
# -----------------------------------------------------------------------------

# -----------------------------------------------------------------------------
# Runtime state
# -----------------------------------------------------------------------------
globals:
  # SCRAM latch survives reboots: a trip stays tripped until manually reset.
  - id: scram_latched
    type: bool
    restore_value: true
    initial_value: "false"
  - id: scram_closed
    type: bool
    initial_value: "false"
  - id: scram_close_ms
    type: uint32_t
    initial_value: "0"
  - id: boot_ms
    type: uint32_t
    initial_value: "0"
  - id: time_valid
    type: bool
    initial_value: "false"
  # Per heater (index 0 = heater 1)
  - id: pid_demand
    type: std::array<float, 4>
    initial_value: "{0.0f, 0.0f, 0.0f, 0.0f}"
  - id: applied_level
    type: std::array<float, 4>
    initial_value: "{0.0f, 0.0f, 0.0f, 0.0f}"
  - id: ctrl_target
    type: std::array<float, 4>
    initial_value: "{NAN, NAN, NAN, NAN}"
  - id: min_boost
    type: std::array<bool, 4>
    initial_value: "{false, false, false, false}"
  # Self-tests
  - id: relay_fault            # 0 OK, 1 SCRAM relay stuck closed, 2 no mains at dimmer with relay on
    type: int
    initial_value: "0"
  - id: relay_cmd_last
    type: bool
    initial_value: "false"
  - id: relay_cmd_ms
    type: uint32_t
    initial_value: "0"
  - id: watcher_was_open
    type: bool
    initial_value: "false"
  - id: relay_test_phase       # 0 idle, 1 outputs to 0, 2 relay opened, 3 relay closed again
    type: int
    initial_value: "0"
  - id: relay_test_t
    type: uint32_t
    initial_value: "0"
  - id: relay_test_day
    type: int
    initial_value: "-1"
  - id: relay_test_request
    type: bool
    initial_value: "false"
  - id: probe_stuck
    type: std::array<bool, 3>
    initial_value: "{false, false, false}"
  - id: stuck_val
    type: std::array<float, 3>
    initial_value: "{NAN, NAN, NAN}"
  - id: stuck_since
    type: std::array<uint32_t, 3>
    initial_value: "{0, 0, 0}"
  - id: stuck_pmin
    type: std::array<float, 3>
    initial_value: "{0, 0, 0}"
  - id: stuck_pmax
    type: std::array<float, 3>
    initial_value: "{0, 0, 0}"
  - id: clock_ok_at_boot
    type: bool
    initial_value: "true"
  - id: rtc_ever_set           # the DS3231 has been set from network time at least once
    type: bool
    restore_value: true
    initial_value: "false"
  - id: clock_battery_fault
    type: bool
    initial_value: "false"
  - id: any_alarm
    type: bool
    initial_value: "false"
  # Buzzer
  - id: buzz_next              # when to sound the current alarm again (0 = not due)
    type: uint32_t
    initial_value: "0"
  - id: buzz_silenced          # what was showing when "Silence buzzer" was pressed
    type: std::string
  - id: buzz_heard             # alarms already sounded, so a new one sounds at once
    type: std::string
  - id: alarm_text             # what's wrong, for the "Alarms" entity and job messages ({alarms})
    type: std::string
  - id: override_level
    type: std::array<float, 4>
    initial_value: "{-1, -1, -1, -1}"
  # Gains last written to each PID (stored gains / number of heaters sharing its zones).
  - id: applied_kp
    type: std::array<float, 4>
    initial_value: "{-1, -1, -1, -1}"
  - id: applied_ki
    type: std::array<float, 4>
    initial_value: "{-1, -1, -1, -1}"
  # While one heater self-tunes, Auto heaters sharing its zones hold this output (-1 = no).
  - id: freeze_level
    type: std::array<float, 4>
    initial_value: "{-1, -1, -1, -1}"
  - id: tuning_heater
    type: int
    initial_value: "-1"
  - id: tune_request
    type: std::array<bool, 4>
    initial_value: "{false, false, false, false}"
  - id: tune_peers_start
    type: std::array<uint8_t, 4>
    initial_value: "{0, 0, 0, 0}"
  # Other Auto heaters that shared this heater's zones when it was tuned (bit k = heater k+1).
  - id: tuned_peers
    type: std::array<uint8_t, 4>
    restore_value: true
    initial_value: "{0, 0, 0, 0}"
  - id: autotune_active
    type: std::array<bool, 4>
    initial_value: "{false, false, false, false}"
  - id: autotune_start_ms
    type: std::array<uint32_t, 4>
    initial_value: "{0, 0, 0, 0}"
  # Zone links each heater was last tuned with (bit z = zone z+1); 0xFF = never tuned.
  # A heater retunes itself automatically when its links differ from this.
  - id: tuned_links
    type: std::array<uint8_t, 4>
    restore_value: true
    initial_value: "{0xFF, 0xFF, 0xFF, 0xFF}"
  - id: tune_hold_since
    type: std::array<uint32_t, 4>
    initial_value: "{0, 0, 0, 0}"
  # What each heater was tuned at: holding power, target and UTC day. Used to retune when
  # conditions change (season, lamp) and as a 60-day backstop.
  - id: tuned_hold
    type: std::array<float, 4>
    restore_value: true
    initial_value: "{0, 0, 0, 0}"
  - id: tuned_target
    type: std::array<float, 4>
    restore_value: true
    initial_value: "{0, 0, 0, 0}"
  - id: tuned_day
    type: std::array<uint32_t, 4>
    restore_value: true
    initial_value: "{0, 0, 0, 0}"
  - id: tune_start_power
    type: std::array<float, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: hold_power
    type: std::array<float, 4>
    initial_value: "{-1, -1, -1, -1}"
  # Lamp and dimmer checks, from the heat itself (no extra parts)
  - id: dim_fault              # 0 OK, 1 no heat (lamp or channel dead), 2 can't reach target, 3 stuck on
    type: std::array<int, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: chk_phase              # 0 watching, 1 full power and not warming, 2 switched off to check
    type: std::array<int, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: chk_since
    type: std::array<uint32_t, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: chk_temp
    type: std::array<float, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: chk_slope              # how fast the zone was moving (C/min) just before the off-check
    type: std::array<float, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: chk_next               # no new off-check before this (millis)
    type: std::array<uint32_t, 4>
    initial_value: "{0, 0, 0, 0}"
  - id: fault_temp             # lowest temperature since "no heat" was found (clears on a 1 C rise)
    type: std::array<float, 4>
    initial_value: "{0, 0, 0, 0}"
  # Per zone (index 0 = zone 1)
  - id: zone_target
    type: std::array<float, 3>
    initial_value: "{NAN, NAN, NAN}"
  - id: probe_last_ok
    type: std::array<uint32_t, 3>
    initial_value: "{0, 0, 0}"
  - id: probe_fault_since
    type: std::array<uint32_t, 3>
    initial_value: "{0, 0, 0}"
  - id: zone_off_since
    type: std::array<uint32_t, 3>
    initial_value: "{0, 0, 0}"
  - id: zone_off_temp
    type: std::array<float, 3>
    initial_value: "{NAN, NAN, NAN}"

# -----------------------------------------------------------------------------
# Sensors. Probe register map (XY-MD family): input reg 0x0001 = temp x10,
# 0x0002 = RH x10, function code 0x04.
# -----------------------------------------------------------------------------
sensor:""")

for z in range(1, NZ + 1):
    w(f"""  - platform: modbus_controller
    modbus_controller_id: probe{z}
    id: z{z}_temp
    name: "Zone {z} temperature"
    register_type: read
    address: 0x0001
    value_type: S_WORD
    unit_of_measurement: "°C"
    device_class: temperature
    state_class: measurement
    accuracy_decimals: 1
    filters:
      - multiply: 0.1
    on_value:
      - lambda: 'if (!std::isnan(x) && x > -20.0f && x < 90.0f) id(probe_last_ok)[{z-1}] = millis();'
  - platform: modbus_controller
    modbus_controller_id: probe{z}
    id: z{z}_humidity
    name: "Zone {z} humidity"
    register_type: read
    address: 0x0002
    value_type: U_WORD
    unit_of_measurement: "%"
    device_class: humidity
    state_class: measurement
    accuracy_decimals: 1
    filters:
      - multiply: 0.1
  - platform: template
    id: z{z}_target_sensor
    name: "Zone {z} current target"
    unit_of_measurement: "°C"
    device_class: temperature
    accuracy_decimals: 1
    update_interval: 30s
    lambda: "return id(zone_target)[{z-1}];\"""".replace('\\"', '"'))

for h in range(1, NS + 1):
    w(f"""  # Heater {h}: the regulated value (aggregate of linked zones) feeding its PID
  - platform: template
    id: h{h}_ctrl_temp
    name: "Heater {h} regulated temperature"
    unit_of_measurement: "°C"
    device_class: temperature
    accuracy_decimals: 1
    update_interval: never
  - platform: template
    id: h{h}_output
    name: "Heater {h} output"
    unit_of_measurement: "%"
    accuracy_decimals: 0
    state_class: measurement
    update_interval: 10s
    lambda: "return id(applied_level)[{h-1}] * 100.0f;"
  - platform: pid
    climate_id: h{h}_pid
    name: "Heater {h} PID error"
    type: ERROR""")

w("""  - platform: uptime
    name: "Uptime"
  - platform: wifi_signal
    name: "WiFi signal"
    update_interval: 60s

# Plays tunes on the optional piezo buzzer
rtttl:
  id: buzzer
  output: buzzer_out
  gain: 100%

# -----------------------------------------------------------------------------
# Outputs
# -----------------------------------------------------------------------------
output:
  # Optional piezo buzzer (TDK PS1240) between ${pin_buzzer} and GND. Silent until "Buzzer" is set.
  - platform: ledc
    id: buzzer_out
    pin: ${pin_buzzer}
  # Physical dimmer channels. Strongest pin drive gives the MOC3021 LEDs as
  # much current as the board's series resistors allow at 3.3 V.""")
for h in range(1, NS + 1):
    w(f"""  - platform: ac_dimmer
    id: dim{h}
    gate_pin:
      number: ${{pin_dim{h}}}
      drive_strength: 40mA
    zero_cross_pin:
      number: ${{pin_zero_cross}}
      mode: INPUT
      allow_other_uses: true
    method: leading pulse""")
w("""  # PID outputs only record demand; the output stage decides what reaches the dimmer.""")
for h in range(1, NS + 1):
    w(f"""  - platform: template
    id: h{h}_pid_out
    type: float
    write_action:
      - lambda: "id(pid_demand)[{h-1}] = state;\"""".replace('\\"', '"'))

w("""
# -----------------------------------------------------------------------------
# One PID per heater
# -----------------------------------------------------------------------------
climate:""")
for h in range(1, NS + 1):
    w(f"""  - platform: pid
    id: h{h}_pid
    name: "Heater {h} PID"
    sensor: h{h}_ctrl_temp
    default_target_temperature: 25
    heat_output: h{h}_pid_out
    visual:
      min_temperature: 15
      max_temperature: 60
      temperature_step: 0.5
    # Gentle defaults, stable across a wide range of vivariums in simulation.
    # Use "Heater N PID autotune" to measure this vivarium and set proper gains.
    control_parameters:
      kp: 0.07
      ki: 0.0001
      kd: 0.0
      min_integral: 0     # heat only: a lamp cannot cool, so no negative integral
      max_integral: 1
      output_averaging_samples: 3""")

w("""
# -----------------------------------------------------------------------------
# Relays (DFR0251, active-high, NO contacts). Internal: state exposed read-only.
# Heater-zone links: one switch per pair, stored on the device.
# -----------------------------------------------------------------------------
switch:
  - platform: template
    id: auto_tune
    name: "Automatic PID tuning"
    icon: mdi:tune-variant
    entity_category: config
    optimistic: true
    restore_mode: RESTORE_DEFAULT_ON""")
w("""  - platform: template
    id: watcher_fitted
    name: "Independent watcher fitted"
    icon: mdi:shield-check-outline
    entity_category: config
    optimistic: true
    restore_mode: RESTORE_DEFAULT_OFF
  # Asks the watcher to open its relay, for the daily proof test (only driven when it's fitted)
  - platform: gpio
    id: watcher_test
    pin: ${pin_watcher_test}
    restore_mode: ALWAYS_OFF
    internal: true""")
for sid, pin in [("scram_relay", "pin_scram"), ("aux1_relay", "pin_aux1"),
                 ("aux2_relay", "pin_aux2"), ("aux3_relay", "pin_aux3"), ("aux4_relay", "pin_aux4")]:
    w(f"""  - platform: gpio
    id: {sid}
    pin: ${{{pin}}}
    restore_mode: ALWAYS_OFF
    internal: true""")
DEF_LINK = {(1, 1), (2, 2), (3, 3)}
for h in range(1, NS + 1):
    for z in range(1, NZ + 1):
        rm = "RESTORE_DEFAULT_ON" if (h, z) in DEF_LINK else "RESTORE_DEFAULT_OFF"
        w(f"""  - platform: template
    id: link_h{h}_z{z}
    name: "Heater {h} linked to zone {z}"
    icon: mdi:link-variant
    entity_category: config
    optimistic: true
    restore_mode: {rm}""")
for n in range(1, NJ + 1):
    w(f"""  - platform: template
    id: job{n}_en
    name: "Job {n} enabled"
    icon: mdi:play-pause
    optimistic: true
    restore_mode: RESTORE_DEFAULT_OFF""")

w("""
binary_sensor:
  - platform: template
    name: "SCRAM relay fault"
    device_class: problem
    lambda: "return id(relay_fault) != 0;"
  - platform: template
    name: "Clock battery fault"
    device_class: problem
    lambda: "return id(clock_battery_fault);"
  - platform: template
    name: "Any alarm"
    device_class: problem
    lambda: "return id(any_alarm);"
  # Independent watcher (optional ESP32-C3 with its own relay in series): high = it allows heating
  - platform: gpio
    id: watcher_ok
    name: "Watcher allows heating"
    entity_category: diagnostic
    pin:
      number: ${pin_watcher_ok}
      mode:
        input: true
        pulldown: true
    filters:
      - delayed_on_off: 300ms
  - platform: template
    name: "Heater 1 autotune running"
    lambda: "return id(autotune_active)[0];"
  - platform: template
    name: "Heater 2 autotune running"
    lambda: "return id(autotune_active)[1];"
  - platform: template
    name: "Heater 3 autotune running"
    lambda: "return id(autotune_active)[2];"
  - platform: template
    name: "Heater 4 autotune running"
    lambda: "return id(autotune_active)[3];"
  - platform: template
    name: "Heater power (SCRAM closed)"
    device_class: power
    lambda: "return id(scram_closed);"
  - platform: template
    name: "SCRAM tripped"
    device_class: problem
    lambda: "return id(scram_latched);"
  - platform: template
    name: "Clock not set"
    device_class: problem
    lambda: "return !id(time_valid);\"""".replace('\\"', '"'))
for z in range(1, NZ + 1):
    i = z - 1
    w(f"""  - platform: template
    name: "Zone {z} probe fault"
    device_class: problem
    on_state:
      - lambda: 'id(sched)->log_event(std::string("Zone {z} probe fault ") + (x ? "raised" : "cleared"));'
    lambda: "return id(probe_stuck)[{i}] || id(probe_last_ok)[{i}] == 0 || millis() - id(probe_last_ok)[{i}] > 30000;"
  - platform: template
    name: "Zone {z} below min"
    device_class: cold
    on_state:
      - lambda: 'id(sched)->log_event(std::string("Zone {z} below min ") + (x ? "raised" : "cleared"));'
    lambda: "return !std::isnan(id(z{z}_temp).state) && id(z{z}_temp).state < id(z{z}_min).state;"
  - platform: template
    name: "Zone {z} at max limit"
    device_class: heat
    on_state:
      - lambda: 'id(sched)->log_event(std::string("Zone {z} at max limit ") + (x ? "raised" : "cleared"));'
    lambda: "return !std::isnan(id(z{z}_temp).state) && id(z{z}_temp).state >= id(z{z}_max).state - 1.0f;\"""".replace('\\"', '"'))
for h in range(1, NS + 1):
    i = h - 1
    w(f"""  - platform: template
    name: "Heater {h} lamp or dimmer fault"
    device_class: problem
    on_state:
      - lambda: 'id(sched)->log_event(std::string("Heater {h} lamp or dimmer fault ") + (x ? "raised" : "cleared"));'
    lambda: "return id(dim_fault)[{i}] == 1 || id(dim_fault)[{i}] == 3;"
  - platform: template
    name: "Heater {h} can't reach target"
    device_class: problem
    lambda: "return id(dim_fault)[{i}] == 2;"
  - platform: template
    name: "Heater {h} has no zone linked"
    device_class: problem
    lambda: |-
      const auto m = id(h{h}_mode).active_index();
      const bool active = m.has_value() && *m != 0;
      return active && !id(link_h{h}_z1).state && !id(link_h{h}_z2).state && !id(link_h{h}_z3).state;""")
for a in range(1, 5):
    w(f"""  - platform: template
    name: "Aux {a} relay"
    device_class: power
    lambda: "return id(aux{a}_relay).state;\"""".replace('\\"', '"'))

w("""
text_sensor:
  - platform: template
    name: "Self-test"
    icon: mdi:clipboard-check-outline
    update_interval: 10s
    lambda: |-
      std::string r;
      auto add = [&](const char *m) { if (!r.empty()) r += "; "; r += m; };
      if (id(relay_fault) == 1) add("SCRAM relay stuck closed");
      if (id(relay_fault) == 2) add("No mains at dimmer with SCRAM on");
      for (int z = 0; z < 3; z++) if (id(probe_stuck)[z]) { char b[24]; snprintf(b, sizeof(b), "Zone %d probe stuck", z + 1); add(b); }
      if (id(clock_battery_fault)) add("Clock lost time: check DS3231 battery");
      if (id(relay_fault) == 3) add("Watcher relay stuck closed");
      for (int h = 0; h < 4; h++) {
        const int f = id(dim_fault)[h];
        if (f != 1 && f != 3) continue;
        char b[96];
        snprintf(b, sizeof(b), "Heater %d %s", h + 1, f == 1 ? "gives no heat (lamp blown or unplugged, or dimmer channel dead)" : "dimmer channel stuck on");
        add(b);
      }
      return r.empty() ? std::string("All OK") : r;
  - platform: template
    name: "Alarms"
    icon: mdi:alert-outline
    update_interval: 10s
    lambda: 'return id(alarm_text).empty() ? std::string("None") : id(alarm_text);'
  - platform: template
    id: scram_reason
    name: "SCRAM reason"
    icon: mdi:alert-octagon
  - platform: version
    name: "Firmware version"

# -----------------------------------------------------------------------------
# Modes
# -----------------------------------------------------------------------------
select:
  - platform: template
    id: buzzer_mode
    name: "Buzzer"
    icon: mdi:volume-high
    entity_category: config
    options: ["Off (not fitted)", "Jobs only", "Jobs and SCRAM", "Jobs, SCRAM and alarms"]
    initial_option: "Off (not fitted)"
    optimistic: true
    restore_value: true""")
for h in range(1, NS + 1):
    w(f"""  - platform: template
    id: h{h}_mode
    name: "Heater {h} mode"
    options: ["Off", "Auto", "Manual"]
    initial_option: "Off"
    optimistic: true
    restore_value: true
  - platform: template
    id: h{h}_regulate
    name: "Heater {h} regulates on"
    entity_category: config
    options: ["Average of linked zones", "Coolest linked zone", "Hottest linked zone"]
    initial_option: "Hottest linked zone"
    optimistic: true
    restore_value: true""")
for a in range(1, 5):
    w(f"""  - platform: template
    id: aux{a}_mode
    name: "Aux {a} mode"
    options: ["Off", "On", "Jobs"]
    initial_option: "Jobs"
    optimistic: true
    restore_value: true""")


def num(id_, name, unit, mn, mx, step, init, cat=True, extra=""):
    c = "\n    entity_category: config" if cat else ""
    u = f'\n    unit_of_measurement: "{unit}"' if unit else ""
    w(f"""  - platform: template
    id: {id_}
    name: "{name}"{c}{u}
    min_value: {mn}
    max_value: {mx}
    step: {step}
    initial_value: {init}
    optimistic: true
    restore_value: true{extra}""")


w("""
# -----------------------------------------------------------------------------
# Settings (stored on the device, restored after power loss)
# -----------------------------------------------------------------------------
number:""")
num("buzzer_volume", "Buzzer volume", "%", 10, 100, 10, 100,
    extra="""
    on_value:
      - lambda: 'id(buzzer).set_gain(x / 100.0f);'""")
for z in range(1, NZ + 1):
    i = z - 1
    num(f"z{z}_min", f"Zone {z} min temperature", "°C", 5, 50, 0.5, DEF_MIN[i])
    num(f"z{z}_max", f"Zone {z} max temperature", "°C", 20, 55, 0.5, DEF_MAX[i])
num("scram_margin", "SCRAM margin above zone max", "°C", 2, 20, 0.5, 10)
for h in range(1, NS + 1):
    num(f"h{h}_manual", f"Heater {h} manual output", "%", 0, 100, 1, 0, cat=False)
for h in range(1, NS + 1):
    num(f"h{h}_kp", f"Heater {h} PID Kp", "", 0, 2, 0.0001, 0.07,
        extra="")
    num(f"h{h}_ki", f"Heater {h} PID Ki", "", 0, 0.05, 0.000001, 0.0001,
        extra="")
    num(f"h{h}_kd", f"Heater {h} PID Kd", "", 0, 50, 0.01, 0,
        extra="")


w("""
# Jobs: one line of text each (see README "Jobs"). Editable on the /schedule page or from HA.
text:""")
for n in range(1, NJ + 1):
    init = '\n    initial_value: "name=Lights;run=window;from=08:00;to=20:00;do=aux1"' if n == 1 else ""
    w(f"""  - platform: template
    id: job{n}_def
    name: "Job {n}"
    icon: mdi:script-text-outline
    entity_category: config
    mode: text
    optimistic: true
    restore_value: true
    max_length: 255{init}""")

# ---------------------------------------------------------------------------
# Lambda helpers shared by the loops (written once, pasted per loop)
# ---------------------------------------------------------------------------
ARRAYS = """          sensor::Sensor *ztemp[3] = {id(z1_temp), id(z2_temp), id(z3_temp)};
          number::Number *zmin[3] = {id(z1_min), id(z2_min), id(z3_min)};
          number::Number *zmax[3] = {id(z1_max), id(z2_max), id(z3_max)};
          select::Select *hmode[4] = {id(h1_mode), id(h2_mode), id(h3_mode), id(h4_mode)};
          switch_::Switch *link[4][3] = {
            {id(link_h1_z1), id(link_h1_z2), id(link_h1_z3)},
            {id(link_h2_z1), id(link_h2_z2), id(link_h2_z3)},
            {id(link_h3_z1), id(link_h3_z2), id(link_h3_z3)},
            {id(link_h4_z1), id(link_h4_z2), id(link_h4_z3)}};
          auto fresh = [&](int z) {   // reporting in the last 30 s, and not stuck
            return !id(probe_stuck)[z] && id(probe_last_ok)[z] != 0 && (now - id(probe_last_ok)[z]) < 30000;
          };
          auto mode_of = [&](int h) {   // 0 Off, 1 Auto, 2 Manual
            const auto m = hmode[h]->active_index();
            return m.has_value() ? (int) *m : 0;
          };"""

w("""
# -----------------------------------------------------------------------------
# Schedule engine, 24 h history and self-hosted UI at /schedule
# Schedule text: HH:MM=temp/style/ramp;...  styles: step, linear, smooth,
# ease-in, ease-out. Each point = at TIME start moving to TEMP over RAMP min.
# -----------------------------------------------------------------------------
reptile_schedule:
  id: sched
  time_id: rtc_time
  update_interval: 60s
  zones:""")
DEF_SCHED = ["07:30=34/ease-in/90;19:30=24/smooth/90",
             "07:30=30/ease-in/90;19:30=24/smooth/90",
             "07:30=28/ease-in/90;19:30=22/smooth/90"]
for z in range(1, NZ + 1):
    w(f"""    - name: "Zone {z}"
      temperature: z{z}_temp
      target: z{z}_target_sensor
      humidity: z{z}_humidity
      min: z{z}_min
      max: z{z}_max
      default_schedule: "{DEF_SCHED[z-1]}"
      schedule_text:
        name: "Zone {z} schedule\"""".replace('\\"', '"'))
w("  heaters:")
for h in range(1, NS + 1):
    w(f"""    - name: "Heater {h}"
      output: h{h}_output""")
w("""  relays:
    - name: "SCRAM"
      switch: scram_relay""")
for a in range(1, 5):
    w(f"""    - name: "Aux {a}"
      switch: aux{a}_relay""")
w("""  jobs:""")
for n in range(1, NJ + 1):
    w(f"""    - definition: job{n}_def
      enabled: job{n}_en
      running:
        name: "Job {n} running"
      status:
        name: "Job {n} status\"""".replace('\\"', '"'))
w("""  # Mains at the dimmer: its zero-cross pulses, counted in hardware on the same pin as the
  # dimmer (~100 Hz with the SCRAM relay closed, 0 open). Used by the relay self-tests.
  zero_cross_pin: ${pin_zero_cross}
  zero_cross_rate:
    name: "Dimmer mains (zero-cross)"
  # Onboard microSD slot (LOLIN S3 PRO). Detected automatically: logs go to
  # the card whenever one is inserted; control never depends on it.
  sd_card:
    cs_pin: 46
    clk_pin: 12
    mosi_pin: 11
    miso_pin: 13
    present:
      name: "SD card present"
    free_space:
      name: "SD card free space"
""")

w("""
button:
  - platform: template
    name: "Silence buzzer"
    icon: mdi:volume-off
    on_press:
      - lambda: |-
          id(buzz_silenced) = id(scram_latched) ? std::string("SCRAM; ") + id(alarm_text) : id(alarm_text);
          id(buzz_next) = 0;
          id(buzzer).stop();
          id(sched)->log_event("Buzzer silenced");
  - platform: template
    name: "Test buzzer"
    icon: mdi:bullhorn-outline
    entity_category: config
    on_press:
      - lambda: 'id(buzzer).play(esphome::reptile_jobs::buzzer_tune("chime"));' 
  - platform: template
    name: "SCRAM reset"
    icon: mdi:restart-alert
    on_press:
      - lambda: |-
          id(scram_latched) = false;
          id(scram_reason).publish_state("Reset by user");
          ESP_LOGW("scram", "SCRAM latch cleared by user");
          id(sched)->log_event("SCRAM reset by user");
          id(buzzer).stop();
  - platform: template
    name: "SCRAM test (trip now)"
    icon: mdi:alert-octagon
    on_press:
      - script.execute:
          id: scram_trip
          reason: "Manual test trip"
  - platform: template
    name: "Run self-test"
    icon: mdi:clipboard-check-outline
    entity_category: diagnostic
    on_press:
      # SCRAM relay proof test, then the watcher's relay if one is fitted
      - lambda: "id(relay_test_request) = true;"
  - platform: restart
    name: "Restart"
""")
for n in range(1, NJ + 1):
    w(f"""  - platform: template
    name: "Job {n} run now"
    icon: mdi:play
    on_press:
      - lambda: "id(sched)->job_run_now({n - 1});\"""".replace('\\"', '"'))
for h in range(1, NS + 1):
    w(f"""  - platform: template
    name: "Heater {h} retune now"
    icon: mdi:tune-variant
    entity_category: config
    on_press:
      - lambda: |-
          // Queued: the self-tune interval starts it as soon as the heater is in Auto with power
          // and a live probe (it doesn't wait for a flat schedule).
          id(tune_request)[{h - 1}] = true;
          id(sched)->log_event("Heater {h} retune requested");""")
w("""

# -----------------------------------------------------------------------------
# SCRAM: cuts both heater feeds, latches until manual reset.
# -----------------------------------------------------------------------------
script:
  - id: scram_trip
    mode: queued
    parameters:
      reason: string
    then:
      - lambda: |-
          // Outputs to zero first, then open the relays.
          id(dim1).set_level(0); id(dim2).set_level(0);
          id(dim3).set_level(0); id(dim4).set_level(0);
          for (auto &l : id(applied_level)) l = 0.0f;
          id(scram_relay).turn_off();
          const bool first = !id(scram_latched);
          id(scram_closed) = false;
          id(scram_latched) = true;
          if (first) {
            id(scram_reason).publish_state(reason);
            ESP_LOGE("scram", "SCRAM TRIP: %s", reason.c_str());
            id(sched)->log_event("SCRAM TRIP: " + reason);
          }

# -----------------------------------------------------------------------------
# Control loops
# -----------------------------------------------------------------------------
interval:
  # --- PID self-tuning: start automatically, capture the result, store PI gains ---
  - interval: 10s
    then:
      - lambda: |-
          const uint32_t now = millis();
          pid::PIDClimate *pids[4] = {id(h1_pid), id(h2_pid), id(h3_pid), id(h4_pid)};
          number::Number *nkp[4] = {id(h1_kp), id(h2_kp), id(h3_kp), id(h4_kp)};
          number::Number *nki[4] = {id(h1_ki), id(h2_ki), id(h3_ki), id(h4_ki)};
          number::Number *nkd[4] = {id(h1_kd), id(h2_kd), id(h3_kd), id(h4_kd)};
          select::Select *hmode[4] = {id(h1_mode), id(h2_mode), id(h3_mode), id(h4_mode)};
          sensor::Sensor *ctrl[4] = {id(h1_ctrl_temp), id(h2_ctrl_temp), id(h3_ctrl_temp), id(h4_ctrl_temp)};
          switch_::Switch *link[4][3] = {
            {id(link_h1_z1), id(link_h1_z2), id(link_h1_z3)},
            {id(link_h2_z1), id(link_h2_z2), id(link_h2_z3)},
            {id(link_h3_z1), id(link_h3_z2), id(link_h3_z3)},
            {id(link_h4_z1), id(link_h4_z2), id(link_h4_z3)}};
          auto links_of = [&](int h) {
            uint8_t m = 0;
            for (int z = 0; z < 3; z++) if (link[h][z]->state) m |= 1 << z;
            return m;
          };
          auto is_auto = [&](int h) { const auto m = hmode[h]->active_index(); return m.has_value() && *m == 1; };
          // Other Auto heaters sharing at least one zone with heater h
          auto peers_of = [&](int h) {
            uint8_t p = 0;
            for (int k = 0; k < 4; k++)
              if (k != h && is_auto(k) && (links_of(k) & links_of(h))) p |= 1 << k;
            return p;
          };

          // 1. Finished tests. ESPHome applies Ziegler-Nichols PID gains to the PID when its
          //    relay test completes, so they differ from what we last wrote. Convert them to the
          //    Ziegler-Nichols PI rule (Ku = kp/0.6, Pu = 1.2 Ku/ki; kp = 0.45 Ku,
          //    ki = 0.54 Ku/Pu, no derivative) and store them as this heater's own gains (as if
          //    it heated alone; sharing is scaled for in the regulation loop).
          bool any_running = false;
          for (int h = 0; h < 4; h++) {
            if (!id(autotune_active)[h]) continue;
            if (fabsf(pids[h]->get_kp() - id(applied_kp)[h]) < 1e-7f &&
                fabsf(pids[h]->get_ki() - id(applied_ki)[h]) < 1e-9f) {
              any_running = true;
              continue;
            }
            const float kp = 0.75f * pids[h]->get_kp();
            const float ki = 0.45f * pids[h]->get_ki();
            nkp[h]->make_call().set_value(kp).perform();
            nki[h]->make_call().set_value(ki).perform();
            nkd[h]->make_call().set_value(0.0f).perform();
            id(applied_kp)[h] = -1;   // regulation loop writes the (scaled) gains next cycle
            id(applied_ki)[h] = -1;
            id(autotune_active)[h] = false;
            id(tuned_links)[h] = links_of(h);
            id(tuned_peers)[h] = id(tune_peers_start)[h];
            id(tuned_hold)[h] = id(tune_start_power)[h];
            id(tuned_target)[h] = pids[h]->target_temperature;
            id(tuned_day)[h] = (uint32_t) std::max(0L, id(sched)->utc_day());
            for (int k = 0; k < 4; k++) id(freeze_level)[k] = -1;
            id(tuning_heater) = -1;
            char b[112];
            snprintf(b, sizeof(b), "Heater %d self-tune done after %.1f h: kp %.4f, ki %.6f", h + 1,
                     (now - id(autotune_start_ms)[h]) / 3600000.0f, kp, ki);
            id(sched)->log_event(b);
          }
          // Heaters held for a test are released if the tuned heater leaves Auto or the test
          // runs past 12 h (they then regulate normally; the measurement may be less exact).
          const int th = id(tuning_heater);
          if (th >= 0 && (!is_auto(th) || now - id(autotune_start_ms)[th] > 12UL * 3600UL * 1000UL)) {
            bool any = false;
            for (int k = 0; k < 4; k++) { any |= id(freeze_level)[k] >= 0; id(freeze_level)[k] = -1; }
            if (any) id(sched)->log_event("Self-tune: heaters sharing its zones released");
          }

          // 2. Start a test when a heater needs one:
          //    - you pressed "retune now";
          //    - never tuned, or its zone links changed;
          //    - conditions changed: with the same heaters sharing its zones and at the same
          //      target (+-1 C), it now needs clearly different power to hold it than when tuned
          //      (season, room, lamp swapped);
          //    - 60 days since the last tune (backstop).
          //    Automatic starts wait until it has held its target for 20 min with its schedule
          //    flat for 4 h ahead. One heater at a time; Auto heaters sharing its zones hold
          //    their output during the test so it measures this heater alone.
          if (any_running || !id(scram_closed)) {
            for (int h = 0; h < 4; h++) id(tune_hold_since)[h] = 0;
            return;
          }
          for (int h = 0; h < 4; h++) {
            const uint8_t links = links_of(h);
            const float t = ctrl[h]->state, g = id(ctrl_target)[h];
            const bool live = is_auto(h) && links != 0 && !id(min_boost)[h] && !std::isnan(t) && !std::isnan(g);
            if (id(tune_request)[h] && !is_auto(h)) {
              id(tune_request)[h] = false;
              id(sched)->log_event("Retune request dropped: heater not in Auto");
            }
            const bool holding = live && fabsf(t - g) < 0.5f;
            if (!holding) { id(tune_hold_since)[h] = 0; id(hold_power)[h] = -1; }
            else {
              // Smoothed lamp power needed to hold the target (time constant ~3 min).
              id(hold_power)[h] = id(hold_power)[h] < 0 ? id(pid_demand)[h]
                                                        : 0.95f * id(hold_power)[h] + 0.05f * id(pid_demand)[h];
              if (id(tune_hold_since)[h] == 0) id(tune_hold_since)[h] = now;
            }
            if (id(applied_kp)[h] < 0) continue;   // gains not written yet (just booted / just tuned)
            const char *why = nullptr;
            if (id(tune_request)[h] && live) {
              why = "requested";
            } else {
              if (!id(auto_tune).state || !id(sched)->time_valid() || !holding) continue;
              if (now - id(tune_hold_since)[h] < 20UL * 60UL * 1000UL) continue;
              const long day = id(sched)->utc_day();
              if (links != id(tuned_links)[h]) why = id(tuned_links)[h] == 0xFF ? "first tune" : "zone links changed";
              else if (id(tuned_day)[h] == 0 || day - (long) id(tuned_day)[h] >= 60) why = "60 days since last tune";
              else if (peers_of(h) == id(tuned_peers)[h] && fabsf(g - id(tuned_target)[h]) < 1.0f &&
                       fabsf(id(hold_power)[h] - id(tuned_hold)[h]) > 0.15f)
                why = "holding power changed";
              if (why == nullptr) continue;
              bool flat = true;
              const float m0 = id(sched)->minute_of_day();
              for (int z = 0; z < 3 && flat; z++) {
                if (!(links & (1 << z))) continue;
                const float g0 = id(sched)->scheduled_target(z, m0);
                for (int k = 10; k <= 240; k += 10)
                  if (fabsf(id(sched)->scheduled_target(z, m0 + k) - g0) > 0.05f) { flat = false; break; }
              }
              if (!flat) continue;
            }
            // Relay test centred on the power holding the target now, so heating and cooling
            // half-cycles match and the zone swings evenly either side: in winter, say 46-100 %
            // around a 73 % hold, never 0-100 %. The target is held while the test runs.
            const float hp = id(hold_power)[h] >= 0 ? id(hold_power)[h] : id(pid_demand)[h];
            const float w = std::max(0.1f, std::min(hp, 1.0f - hp));
            const float pos = std::min(1.0f, hp + w), neg = std::max(0.0f, hp - w);
            const uint8_t peers = peers_of(h);
            for (int k = 0; k < 4; k++)
              if (peers & (1 << k)) id(freeze_level)[k] = id(pid_demand)[k];
            pids[h]->start_autotune(0.25f, pos, neg);
            id(autotune_active)[h] = true;
            id(tuning_heater) = h;
            id(tune_request)[h] = false;
            id(autotune_start_ms)[h] = now;
            id(tune_start_power)[h] = hp;
            id(tune_peers_start)[h] = peers;
            id(tune_hold_since)[h] = 0;
            char b[144];
            snprintf(b, sizeof(b), "Heater %d self-tune started (%s) at %.1f C: relay %.0f-%.0f %% power%s", h + 1,
                     why, pids[h]->target_temperature, neg * 100.0f, pos * 100.0f,
                     peers ? ", heaters sharing its zones held" : "");
            id(sched)->log_event(b);
            break;
          }
  # --- Zone targets from the schedule engine, clamped inside min..max-1 ---
  - interval: 30s
    then:
      - lambda: |-
          id(time_valid) = id(sched)->time_valid();
          number::Number *zmin[3] = {id(z1_min), id(z2_min), id(z3_min)};
          number::Number *zmax[3] = {id(z1_max), id(z2_max), id(z3_max)};
          for (int z = 0; z < 3; z++) {
            // No valid clock -> coolest scheduled value (handled by the engine).
            float target = id(sched)->current_target(z);
            if (std::isnan(target)) { id(zone_target)[z] = NAN; continue; }
            target = std::max(target, zmin[z]->state);
            target = std::min(target, zmax[z]->state - 1.0f);  // stay clear of the max throttle band
            id(zone_target)[z] = roundf(target * 10.0f) / 10.0f;
          }

  # --- Regulation: build each heater's regulated temperature and target ---
  - interval: 2s
    then:
      - lambda: |-
          const uint32_t now = millis();
""" + ARRAYS + """
          sensor::Sensor *ctrl[4] = {id(h1_ctrl_temp), id(h2_ctrl_temp), id(h3_ctrl_temp), id(h4_ctrl_temp)};
          select::Select *agg[4] = {id(h1_regulate), id(h2_regulate), id(h3_regulate), id(h4_regulate)};
          pid::PIDClimate *pids[4] = {id(h1_pid), id(h2_pid), id(h3_pid), id(h4_pid)};
          number::Number *nkp[4] = {id(h1_kp), id(h2_kp), id(h3_kp), id(h4_kp)};
          number::Number *nki[4] = {id(h1_ki), id(h2_ki), id(h3_ki), id(h4_ki)};
          number::Number *nkd[4] = {id(h1_kd), id(h2_kd), id(h3_kd), id(h4_kd)};
          // Heaters on the same zone add their effort. Each heater's stored gains describe it
          // heating alone, so divide them by the number of Auto heaters on its busiest zone.
          // Without this, two self-tuned heaters on one zone oscillated in simulation.
          int zone_heaters[3] = {0, 0, 0};
          for (int h = 0; h < 4; h++)
            if (mode_of(h) == 1)
              for (int z = 0; z < 3; z++) if (link[h][z]->state) zone_heaters[z]++;

          for (int h = 0; h < 4; h++) {
            if (!id(autotune_active)[h] && !std::isnan(nkp[h]->state) && !std::isnan(nki[h]->state)) {
              int share = 1;
              for (int z = 0; z < 3; z++) if (link[h][z]->state) share = std::max(share, zone_heaters[z]);
              const float kp = nkp[h]->state / share, ki = nki[h]->state / share;
              const float kd = std::isnan(nkd[h]->state) ? 0.0f : nkd[h]->state / share;
              if (kp != id(applied_kp)[h] || ki != id(applied_ki)[h] || fabsf(pids[h]->get_kp() - kp) > 1e-7f) {
                pids[h]->set_kp(kp);
                pids[h]->set_ki(ki);
                pids[h]->set_kd(kd);
                id(applied_kp)[h] = kp;
                id(applied_ki)[h] = ki;
              }
            }
            // Linked zones with a live reading and a valid target
            float sum_t = 0, sum_g = 0; int n = 0;
            float cool_t = NAN, cool_g = NAN, hot_t = NAN, hot_g = NAN;
            for (int z = 0; z < 3; z++) {
              if (!link[h][z]->state || !fresh(z)) continue;
              const float tz = ztemp[z]->state, gz = id(zone_target)[z];
              if (std::isnan(tz) || std::isnan(gz)) continue;
              sum_t += tz; sum_g += gz; n++;
              if (std::isnan(cool_t) || tz < cool_t) { cool_t = tz; cool_g = gz; }
              if (std::isnan(hot_t) || tz > hot_t) { hot_t = tz; hot_g = gz; }
            }
            float rt = NAN, rg = NAN;
            if (n > 0) {
              const auto a = agg[h]->active_index();
              const int mode = a.has_value() ? (int) *a : 2;  // 0 avg, 1 coolest, 2 hottest
              if (mode == 0) { rt = sum_t / n; rg = sum_g / n; }
              else if (mode == 1) { rt = cool_t; rg = cool_g; }
              else { rt = hot_t; rg = hot_g; }
            }
            id(ctrl_target)[h] = rg;

            // Target is held steady while an autotune runs.
            if (mode_of(h) == 1 && !std::isnan(rg) && !id(autotune_active)[h] &&
                (std::isnan(pids[h]->target_temperature) || fabsf(pids[h]->target_temperature - rg) >= 0.05f)) {
              auto call = pids[h]->make_call();
              call.set_target_temperature(rg);
              call.set_mode(climate::CLIMATE_MODE_HEAT);
              call.perform();
            }
            // Anti-windup by integrator tracking: while something overrides the PID (min boost,
            // max throttle, SCRAM or probe gates), set its integral so its output equals the
            // power the lamp is actually getting. When the override ends, it carries on from
            // there with no jump in either direction, and no wind-up while it was overridden.
            if (mode_of(h) != 1) {
              pids[h]->reset_integral_term();
            } else if (!id(autotune_active)[h] && id(relay_test_phase) == 0 && id(chk_phase)[h] != 2 && id(override_level)[h] >= 0.0f) {
              const float e = (std::isnan(rt) || std::isnan(rg)) ? 0.0f : rg - rt;
              pids[h]->set_starting_integral_term(
                  std::clamp(id(override_level)[h] - pids[h]->get_kp() * e, 0.0f, 1.0f));
            }
            // Publishing the regulated temperature runs the PID.
            ctrl[h]->publish_state(rt);
          }

  # --- Output stage: mode, min boost, max throttle, probe and SCRAM gating ---
  - interval: 500ms
    then:
      - lambda: |-
          const uint32_t now = millis();
""" + ARRAYS + """
          number::Number *manual[4] = {id(h1_manual), id(h2_manual), id(h3_manual), id(h4_manual)};
          output::FloatOutput *dims[4] = {id(dim1), id(dim2), id(dim3), id(dim4)};
          // Heaters only run with SCRAM closed and 2 s of relay contact settle time.
          const bool power_ok = id(scram_closed) && id(relay_test_phase) == 0 && (now - id(scram_close_ms) > 2000);

          for (int h = 0; h < 4; h++) {
            const int mode = mode_of(h);
            int linked = 0; bool all_fresh = true;
            bool any_below_min = false, all_above_min_hyst = true;
            float limit = 1.0f;
            for (int z = 0; z < 3; z++) {
              if (!link[h][z]->state) continue;
              linked++;
              if (!fresh(z)) { all_fresh = false; continue; }
              const float tz = ztemp[z]->state;
              if (std::isnan(tz)) { all_fresh = false; continue; }
              // Max throttle: full output allowed up to max - 1 C, zero at max.
              const float f = std::clamp(zmax[z]->state - tz, 0.0f, 1.0f);
              limit = std::min(limit, f);
              if (tz < zmin[z]->state) any_below_min = true;
              if (tz < zmin[z]->state + 0.5f) all_above_min_hyst = false;
            }

            // Min boost with 0.5 C hysteresis (Auto only)
            if (mode == 1 && any_below_min) id(min_boost)[h] = true;
            if (mode != 1 || all_above_min_hyst) id(min_boost)[h] = false;

            float level = 0.0f;
            // No linked live probe = no heat in any mode: nothing could catch an overheat.
            if (power_ok && linked > 0 && all_fresh) {
              if (mode == 1)
                level = id(min_boost)[h] ? 1.0f
                        : (id(freeze_level)[h] >= 0.0f ? id(freeze_level)[h]   // held while a zone-sharing heater self-tunes
                                                       : id(pid_demand)[h]);
              else if (mode == 2) level = manual[h]->state / 100.0f;
              level *= limit;   // max limit always wins
              // Lamp check: switched off for 5 minutes to see whether its zone cools.
              if (id(chk_phase)[h] == 2) level = 0.0f;
            }
            if (std::isnan(level) || level < 0.0f) level = 0.0f;
            if (level > 1.0f) level = 1.0f;
            // For tracking anti-windup: the power the PID is being overridden to, or -1 if the
            // PID is in charge. (The soft-start ramp below doesn't count as an override.)
            id(override_level)[h] = (mode == 1 && fabsf(level - id(pid_demand)[h]) > 0.01f) ? level : -1.0f;
            // Soft start: rise at most 25 %/s (0 to full in 4 s) so cold filaments warm
            // up gradually: no inrush through the TRIACs or SCRAM contacts. Falls are instant.
            if (level > id(applied_level)[h] + 0.125f) level = id(applied_level)[h] + 0.125f;
            id(applied_level)[h] = level;
            // Everything upstream works in lamp POWER (0..1). A phase-angle dimmer's power is
            // not proportional to its setting: for a resistive lamp P = L - sin(2 pi L) / (2 pi),
            // so the same step changes power ~3x more at 50 % than at 20 %. Invert that curve so
            // the controller sees the same response at any operating point (summer or winter).
            float lo = 0.0f, hi = 1.0f;
            if (level <= 0.0f) hi = 0.0f;
            else if (level >= 1.0f) lo = 1.0f;
            else for (int k = 0; k < 18; k++) {
              const float mid = 0.5f * (lo + hi);
              if (mid - sinf(6.2831853f * mid) / 6.2831853f < level) lo = mid; else hi = mid;
            }
            dims[h]->set_level(0.5f * (lo + hi));
          }

  # --- Safety supervisor ---
  - interval: 1s
    then:
      - lambda: |-
          const uint32_t now = millis();
""" + ARRAYS + """
          char buf[192];
          bool any_active = false;
          for (int h = 0; h < 4; h++) if (mode_of(h) != 0) any_active = true;

          for (int z = 0; z < 3; z++) {
            const float tz = ztemp[z]->state;
            bool linked_active = false, all_linked_off = true; int n_linked = 0;
            for (int h = 0; h < 4; h++) {
              if (!link[h][z]->state) continue;
              n_linked++;
              if (mode_of(h) != 0) linked_active = true;
              if (id(applied_level)[h] > 0.0f) all_linked_off = false;
            }

            // 1. Absolute over-temperature: always armed. The trip point never goes above
            //    58 C, inside the XY-MD0x probes' rated range (-40..+60 C), whatever the
            //    max and margin settings add up to.
            const float trip_at = std::min(zmax[z]->state + id(scram_margin).state, 58.0f);
            if (fresh(z) && !std::isnan(tz) && tz >= trip_at) {
              snprintf(buf, sizeof(buf), "Zone %d over-temperature (%.1f C)", z + 1, tz);
              id(scram_trip)->execute(std::string(buf));
              continue;
            }

            // 2. Probe lost for 5 min on a zone that an active heater is linked to.
            if (linked_active && !fresh(z)) {
              if (id(probe_fault_since)[z] == 0) id(probe_fault_since)[z] = now;
              else if (now - id(probe_fault_since)[z] > 5UL * 60UL * 1000UL) {
                snprintf(buf, sizeof(buf), "Zone %d probe lost for 5 minutes", z + 1);
                id(scram_trip)->execute(std::string(buf));
              }
            } else {
              id(probe_fault_since)[z] = 0;
            }

            // 3. Runaway: every heater linked to this zone commanded off for 5 min,
            //    yet the zone rose > 2 C and is above target -> probable shorted TRIAC.
            if (n_linked > 0 && fresh(z) && !std::isnan(tz) && id(scram_closed) && all_linked_off) {
              if (id(zone_off_since)[z] == 0) {
                id(zone_off_since)[z] = now;
                id(zone_off_temp)[z] = tz;
              } else if (now - id(zone_off_since)[z] > 5UL * 60UL * 1000UL &&
                         tz - id(zone_off_temp)[z] > 2.0f &&
                         !std::isnan(id(zone_target)[z]) && tz > id(zone_target)[z]) {
                // With one heater on this zone, that's the one stuck on: name it.
                int only = -1;
                for (int h = 0; h < 4; h++) if (link[h][z]->state) only = (n_linked == 1) ? h : -1;
                if (only >= 0) {
                  id(dim_fault)[only] = 3;
                  snprintf(buf, sizeof(buf), "Heater %d dimmer channel stuck on: zone %d kept rising with it off (%.1f C)", only + 1, z + 1, tz);
                } else {
                  snprintf(buf, sizeof(buf), "Zone %d rising with all its heaters off (%.1f C): a dimmer channel stuck on", z + 1, tz);
                }
                id(scram_trip)->execute(std::string(buf));
              }
            } else {
              id(zone_off_since)[z] = 0;
              id(zone_off_temp)[z] = NAN;
            }
          }

          // 4. Lamp and dimmer check, from the heat. An Auto heater at 80 %+ for 20 minutes,
          //    still a degree under target and not warming at all, is switched off for 5 minutes:
          //    if its zone cools faster than it already was, the lamp works but can't keep up
          //    ("can't reach target"); if nothing changes, the lamp gives no heat (blown,
          //    unplugged, or the channel's dead).
          //    A stuck-on channel is caught by rule 3 above. At most one off-check per 2 h.
          sensor::Sensor *ctrl[4] = {id(h1_ctrl_temp), id(h2_ctrl_temp), id(h3_ctrl_temp), id(h4_ctrl_temp)};
          const bool heat_ok = id(scram_closed) && id(relay_test_phase) == 0 && now - id(scram_close_ms) > 60000;
          for (int h = 0; h < 4; h++) {
            const float rt = ctrl[h]->state, rg = id(ctrl_target)[h], pa = id(applied_level)[h];
            int &ph = id(chk_phase)[h];
            const bool usable = heat_ok && mode_of(h) == 1 && !id(autotune_active)[h] && id(freeze_level)[h] < 0.0f &&
                                !std::isnan(rt) && !std::isnan(rg);
            // Clearing: a "no heat" heater whose zone climbs 1 C with it on; "can't reach target"
            // once it gets within 0.5 C.
            if (id(dim_fault)[h] == 1 && !std::isnan(rt)) {
              id(fault_temp)[h] = std::min(id(fault_temp)[h], rt);
              if (pa >= 0.3f && rt > id(fault_temp)[h] + 1.0f) {
                id(dim_fault)[h] = 0;
                snprintf(buf, sizeof(buf), "Heater %d heating again", h + 1);
                id(sched)->log_event(buf);
              }
            }
            if (id(dim_fault)[h] == 2 && !std::isnan(rt) && !std::isnan(rg) && rt >= rg - 0.5f) id(dim_fault)[h] = 0;
            if (!usable) {
              if (ph == 2) id(sched)->log_event("Lamp check stopped (heater left Auto, self-tune or SCRAM)");
              ph = 0;
              continue;
            }
            if (ph == 0) {
              if (pa >= 0.8f && rt < rg - 1.0f && (int32_t) (now - id(chk_next)[h]) >= 0) {
                ph = 1; id(chk_since)[h] = now; id(chk_temp)[h] = rt;
              }
            } else if (ph == 1) {
              if (pa < 0.7f || rt >= rg - 1.0f) {
                ph = 0;
              } else if (rt > id(chk_temp)[h] + 0.3f) {   // warming: fine, keep watching from here
                id(chk_since)[h] = now; id(chk_temp)[h] = rt;
              } else if (now - id(chk_since)[h] > 20UL * 60UL * 1000UL) {
                id(chk_slope)[h] = (rt - id(chk_temp)[h]) / ((now - id(chk_since)[h]) / 60000.0f);
                ph = 2; id(chk_since)[h] = now; id(chk_temp)[h] = rt;
                snprintf(buf, sizeof(buf), "Heater %d at full power for 20 min without warming: off for 5 min to check its lamp", h + 1);
                id(sched)->log_event(buf);
              }
            } else if (ph == 2 && now - id(chk_since)[h] > 5UL * 60UL * 1000UL) {
              // How much further it fell than the trend it was already on (a dead lamp's zone
              // was already cooling; a working lamp's zone falls faster once it's off).
              const float drop = id(chk_temp)[h] + id(chk_slope)[h] * ((now - id(chk_since)[h]) / 60000.0f) - rt;
              ph = 0;
              id(chk_next)[h] = now + 2UL * 3600UL * 1000UL;
              if (drop >= 0.3f) {
                id(dim_fault)[h] = 2;
                snprintf(buf, sizeof(buf), "Heater %d works (zone fell %.1f C more with it off) but can't reach target", h + 1, drop);
              } else {
                id(dim_fault)[h] = 1;
                id(fault_temp)[h] = rt;
                snprintf(buf, sizeof(buf), "SELF-TEST FAULT: heater %d gives no heat (switching it off changed nothing): lamp blown or unplugged, or dimmer channel dead", h + 1);
              }
              id(sched)->log_event(buf);
            }
          }

          // 5. Close SCRAM when safe: not latched, booted 15 s, every active heater
          //    linked to at least one zone, all those zones reporting, outputs at 0.
          if (!id(scram_latched) && !id(scram_closed) && any_active && (now - id(boot_ms)) > 15000) {
            bool ok = true;
            for (int h = 0; h < 4; h++) {
              if (id(applied_level)[h] > 0.0f) ok = false;
              if (mode_of(h) == 0) continue;
              int linked = 0;
              for (int z = 0; z < 3; z++) {
                if (!link[h][z]->state) continue;
                linked++;
                if (!fresh(z)) ok = false;
              }
              if (linked == 0) ok = false;
            }
            if (id(watcher_fitted).state && !id(watcher_ok).state) ok = false;   // the watcher must allow it too
            if (ok) {
              id(scram_relay)->turn_on();
              id(scram_closed) = true;
              id(scram_close_ms) = now;
              id(scram_reason).publish_state("Normal");
              ESP_LOGI("scram", "SCRAM closed: heater power enabled");
            }
          }

          // 6. No heater active: open SCRAM (not a trip, not latched).
          if (id(scram_closed) && !any_active) {
            id(scram_relay)->turn_off();
            id(scram_closed) = false;
            ESP_LOGI("scram", "SCRAM opened: no heaters active");
          }

          // 7. Stuck probe: a reading that hasn't changed by even 0.1 C for an hour while its
          //    heaters' output swung by 30 points or more can't be real. Treated like a lost
          //    probe (its heaters go to 0; SCRAM after 5 min if a linked heater stays active).
          for (int z = 0; z < 3; z++) {
            const float t = ztemp[z]->state;
            float p = 0.0f;
            for (int h = 0; h < 4; h++) if (link[h][z]->state && mode_of(h) != 0) p += id(applied_level)[h];
            if (std::isnan(t) || t != id(stuck_val)[z]) {
              id(stuck_val)[z] = t;
              id(stuck_since)[z] = now;
              id(stuck_pmin)[z] = id(stuck_pmax)[z] = p;
              if (id(probe_stuck)[z]) {
                id(probe_stuck)[z] = false;
                snprintf(buf, sizeof(buf), "Zone %d probe no longer stuck", z + 1);
                id(sched)->log_event(buf);
              }
            } else {
              id(stuck_pmin)[z] = std::min(id(stuck_pmin)[z], p);
              id(stuck_pmax)[z] = std::max(id(stuck_pmax)[z], p);
              if (!id(probe_stuck)[z] && now - id(stuck_since)[z] > 3600000UL &&
                  id(stuck_pmax)[z] - id(stuck_pmin)[z] > 0.3f) {
                id(probe_stuck)[z] = true;
                snprintf(buf, sizeof(buf), "Zone %d probe stuck at %.1f C for 1 h: treated as failed", z + 1, t);
                id(sched)->log_event(buf);
              }
            }
          }

          // 8. SCRAM relay check, all the time: the dimmer's zero-cross pulses only exist while
          //    the relay passes mains. Relay off but pulses present = stuck closed (welded).
          //    Relay on but no pulses = not closing, or a fuse or wire to the dimmer is open.
          //    Checked at every boot (the relay starts open), whenever it's off, and on every trip.
          {
            const bool on = id(scram_relay).state;
            // With a watcher fitted, its relay is in series: mains only reaches the dimmer when
            // both are closed. Its "allows heating" line says whether it has closed its relay.
            const bool fitted = id(watcher_fitted).state;
            const bool w_open = fitted && (!id(watcher_ok).state || id(watcher_test).state);
            const bool w_last = id(watcher_was_open);
            if (on != id(relay_cmd_last) || w_open != w_last) { id(relay_cmd_last) = on; id(watcher_was_open) = w_open; id(relay_cmd_ms) = now; }
            const float zc = id(sched)->zero_cross_hz();
            if (!std::isnan(zc) && now - id(relay_cmd_ms) > 4000 && now - id(boot_ms) > 6000) {
              int f = id(relay_fault);
              if (!on && zc > 20.0f) f = 1;
              else if (on && w_open && zc > 20.0f) f = 3;                 // the watcher's relay should have cut it
              else if (on && !w_open && zc < 5.0f) f = 2;
              else if ((f == 1 && !on && zc < 5.0f) || (f == 2 && on && zc > 20.0f) || (f == 3 && w_open && zc < 5.0f)) f = 0;
              if (f != id(relay_fault)) {
                id(relay_fault) = f;
                id(sched)->log_event(f == 1 ? "SELF-TEST FAULT: SCRAM relay stuck closed (dimmer has mains with the relay off). Replace it."
                                    : f == 2 ? "SELF-TEST FAULT: no mains at the dimmer with the SCRAM relay on (relay, fuse or wiring)"
                                    : f == 3 ? "SELF-TEST FAULT: watcher relay stuck closed or bypassed (mains at the dimmer with the watcher open)"
                                             : "Relay check OK again");
                ESP_LOGE("selftest", "SCRAM relay fault state %d", f);
              }
            }
          }

          // 9. Daily relay proof test (12:00, or on request) while heating: outputs to 0, open the
          //    SCRAM relay (pulses must stop), close it (pulses must return). With a watcher
          //    fitted, then ask it to open its relay (pulses must stop) and close it again.
          //    10-25 s without heat; PID integrals are held so heating resumes where it was.
          {
            int &ph = id(relay_test_phase);
            uint32_t &tt = id(relay_test_t);
            if (ph != 0 && (id(scram_latched) || !id(scram_closed))) {
              ph = 0;
              id(sched)->log_event("Relay self-test stopped: SCRAM opened");
            }
            if (ph == 0) {
              bool tuning = false;
              for (int h = 0; h < 4; h++) tuning |= id(autotune_active)[h];
              auto t = id(rtc_time).now();
              const bool due = id(relay_test_request) ||
                               (t.is_valid() && t.hour == 12 && t.day_of_year != id(relay_test_day));
              if (due && t.is_valid() && t.hour == 12) id(relay_test_day) = t.day_of_year;
              if (due) {
                id(relay_test_request) = false;
                if (!id(scram_closed) || id(scram_latched)) {
                  // Relay is open anyway: check 8 is already watching it.
                  id(sched)->log_event(id(relay_fault) == 1 ? "Relay self-test: FAILED (stuck closed)"
                                                             : "Relay self-test: relay open, no mains at dimmer: OK");
                } else if (tuning) {
                  id(relay_test_request) = true;   // try again after the self-tune
                } else {
                  ph = 1; tt = now;
                  id(sched)->log_event("Relay self-test started");
                }
              }
            } else if (ph == 1 && now - tt > 1500) {          // outputs are at 0 now
              id(scram_relay)->turn_off();
              ph = 2; tt = now;
            } else if (ph == 2 && now - tt > 5000) {          // check 8 has judged "off"
              id(scram_relay)->turn_on();
              id(scram_close_ms) = now;
              ph = 3; tt = now;
            } else if (ph == 3 && now - tt > 5000) {          // check 8 has judged "on"
              id(sched)->log_event(id(relay_fault) == 0 ? "Relay self-test: SCRAM relay passed"
                                   : id(relay_fault) == 1 ? "Relay self-test: SCRAM relay FAILED (stuck closed)"
                                                          : "Relay self-test: FAILED (no mains at dimmer with relay on)");
              if (id(watcher_fitted).state && id(relay_fault) == 0) {
                id(watcher_test)->turn_on();                   // watcher opens its relay
                ph = 4; tt = now;
              } else {
                ph = 0;
              }
            } else if (ph == 4 && now - tt > 5000) {          // check 8 has judged "watcher open"
              const float zc = id(sched)->zero_cross_hz();
              const bool opened = !std::isnan(zc) && zc < 5.0f;
              id(sched)->log_event(opened ? "Relay self-test: watcher relay opened" : "Relay self-test: watcher relay FAILED to cut mains");
              id(watcher_test)->turn_off();
              ph = 5; tt = now;
            } else if (ph == 5 && (id(watcher_ok).state || now - tt > 15000)) {
              if (id(watcher_ok).state) {
                id(scram_close_ms) = now;                      // watcher's contacts just closed: settle again
                id(sched)->log_event("Relay self-test: watcher back, passed");
              } else {
                id(sched)->log_event("Relay self-test: watcher didn't allow heating again within 15 s");
              }
              ph = 0;
            }
          }

          // 10. Watcher: if it cuts power on its own (not during the proof test), something it
          //     watches went badly wrong, or the bus went quiet: latch SCRAM here too.
          if (id(watcher_fitted).state && id(scram_closed) && !id(watcher_ok).state && !id(watcher_test).state &&
              id(relay_test_phase) == 0 && now - id(scram_close_ms) > 3000) {
            id(scram_trip)->execute(std::string("Independent watcher cut heater power"));
          }

          // 11. Everything the jobs can react to, and a one-line list of what's wrong.
          {
            std::string at;
            auto add = [&](const char *m) { if (!at.empty()) at += "; "; at += m; };
            char b[96];
            if (id(scram_latched)) { snprintf(b, sizeof(b), "SCRAM tripped: %s", id(scram_reason).state.c_str()); add(b); }
            for (int z = 0; z < 3; z++) {
              const float t = ztemp[z]->state;
              id(sched)->set_zone_fresh(z, fresh(z));
              if (!fresh(z) && now - id(boot_ms) > 60000) {   // probes get a minute to report after boot
                snprintf(b, sizeof(b), id(probe_stuck)[z] ? "Zone %d probe stuck" : "Zone %d probe not reporting", z + 1); add(b);
              } else if (!std::isnan(t) && t < zmin[z]->state) {
                snprintf(b, sizeof(b), "Zone %d below min (%.1f C)", z + 1, t); add(b);
              } else if (!std::isnan(t) && t >= zmax[z]->state - 1.0f) {
                snprintf(b, sizeof(b), "Zone %d at max (%.1f C)", z + 1, t); add(b);
              }
            }
            for (int h = 0; h < 4; h++) {
              const int f = id(dim_fault)[h];
              if (f) {
                snprintf(b, sizeof(b), "Heater %d %s", h + 1, f == 1 ? "gives no heat" : f == 2 ? "can't reach target" : "dimmer stuck on");
                add(b);
              }
            }
            if (id(relay_fault) == 1) add("SCRAM relay stuck closed");
            if (id(relay_fault) == 2) add("No mains at dimmer");
            if (id(relay_fault) == 3) add("Watcher relay stuck closed");
            if (id(watcher_fitted).state && !id(watcher_ok).state && !id(watcher_test).state) add("Watcher not allowing heating");
            const std::string jf = id(sched)->job_faults();
            if (!jf.empty()) add(jf.c_str());
            if (id(clock_battery_fault)) add("Clock battery");
            const bool any = !at.empty();
            if (any != id(any_alarm)) id(sched)->log_event(any ? "Alarm raised: " + at : std::string("All alarms cleared"));
            id(any_alarm) = any;
            id(alarm_text) = at;
            id(sched)->set_job_inputs(any, id(scram_latched), at);
          }

          // 12. Buzzer (optional piezo). SCRAM: urgent beeps every 30 s; an alarm: a short
          //     alert at once, again every 5 minutes. "Silence buzzer" quietens what's showing
          //     now; anything new sounds again. Jobs play their own sounds when they start.
          {
            const auto bi = id(buzzer_mode).active_index();
            const int bm = bi.has_value() ? (int) *bi : 0;   // 0 off, 1 jobs, 2 + SCRAM, 3 + alarms
            std::string now_txt = id(scram_latched) ? std::string("SCRAM; ") + id(alarm_text) : id(alarm_text);
            // Something new = an item not in what was silenced (or already heard).
            auto has_new = [](const std::string &cur, const std::string &old) {
              size_t p = 0;
              while (p < cur.size()) {
                size_t e = cur.find("; ", p);
                const std::string item = cur.substr(p, e == std::string::npos ? std::string::npos : e - p);
                if (!item.empty() && old.find(item) == std::string::npos) return true;
                if (e == std::string::npos) break;
                p = e + 2;
              }
              return false;
            };
            const bool scram_on = bm >= 2 && id(scram_latched);
            const bool alarm_on = bm >= 3 && !id(alarm_text).empty();
            if (!scram_on && !alarm_on) {
              id(buzz_next) = 0;
              id(buzz_heard) = "";
              if (now_txt.empty()) id(buzz_silenced) = "";
            } else {
              const bool fresh = has_new(now_txt, id(buzz_heard));
              const bool silenced = !has_new(now_txt, id(buzz_silenced));
              if (fresh) { id(buzz_next) = now; id(buzz_heard) = now_txt; }
              if (!silenced && id(buzz_next) != 0 && (int32_t) (now - id(buzz_next)) >= 0) {
                id(buzzer).play(esphome::reptile_jobs::buzzer_tune(scram_on ? "scram" : "alert"));
                id(buzz_next) = now + (scram_on ? 30000UL : 5UL * 60UL * 1000UL);
                if (id(buzz_next) == 0) id(buzz_next) = 1;
              }
            }
          }

  # --- Auxiliary relays: Off, On, or switched by jobs ---
  - interval: 1s
    then:
      - lambda: |-
          select::Select *modes[4] = {id(aux1_mode), id(aux2_mode), id(aux3_mode), id(aux4_mode)};
          switch_::Switch *relays[4] = {id(aux1_relay), id(aux2_relay), id(aux3_relay), id(aux4_relay)};
          for (int i = 0; i < 4; i++) {
            const auto idx = modes[i]->active_index();
            const int mode = idx.has_value() ? (int) *idx : 2;  // 0 Off, 1 On, 2 Jobs
            const bool want = mode == 1 || (mode == 2 && id(sched)->job_aux_demand(i));
            if (want != relays[i]->state) {
              if (want) relays[i]->turn_on(); else relays[i]->turn_off();
            }
          }
""")

print("\n".join(out))
