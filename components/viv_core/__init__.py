"""Plain C++ logic shared by the vivarium components: no ESPHome headers, so it builds and runs on
a PC under the unit tests (tests/unit) exactly as it does on the device.

  controller, zone_guard, lamp_check, relay_check, output_stage, self_tune, buzzer_policy,
  zone_math, power_curve, text, timing   -> esphome::viv_core           (used by viv_control)
  schedule                               -> esphome::viv_core::schedule (used by viv_schedule)
  jobs                                   -> esphome::viv_core::jobs     (used by viv_schedule)
  rlog                                   -> esphome::viv_core::rlog     (used by viv_schedule)
  watch_logic, modbus_sniff              -> esphome::viv_core::watch    (used by viv_watcher)

Not configured from YAML: the other components load it.
"""

CODEOWNERS = ["@GarbledMess"]
