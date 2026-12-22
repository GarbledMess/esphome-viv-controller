#pragma once
// Every delay the controller uses, in milliseconds, and the two temperature limits its checks
// use. The defaults are the real values; the YAML "timing:" block can shorten them for tests (see
// tests/integration), and the Tests settings (TestSettings in controller.h) change some at run time.

#include <cstdint>

namespace esphome::viv_core {

static constexpr uint32_t SECOND_MS = 1000;
static constexpr uint32_t MINUTE_MS = 60 * SECOND_MS;
static constexpr uint32_t HOUR_MS = 60 * MINUTE_MS;

struct Timing {
  // Probes
  uint32_t probe_fresh = 30 * SECOND_MS;     ///< a probe that hasn't reported for this long is lost
  uint32_t probe_lost_trip = 5 * MINUTE_MS;  ///< lost this long with an active heater: SCRAM
  uint32_t probe_stuck = HOUR_MS;            ///< unchanged this long while its heaters swing: stuck
  uint32_t alarm_boot_grace = MINUTE_MS;     ///< probes get this long to report after boot

  // SCRAM relay
  uint32_t boot_close_delay = 15 * SECOND_MS;  ///< earliest the relay closes after boot
  uint32_t relay_settle = 2 * SECOND_MS;       ///< contact settle time before any output
  uint32_t relay_judge = 4 * SECOND_MS;        ///< mains check waits this long after a change
  uint32_t relay_boot_judge = 6 * SECOND_MS;   ///< and this long after boot
  uint32_t watcher_grace = 3 * SECOND_MS;      ///< after closing, before the watcher opening counts
  uint32_t watcher_back = MINUTE_MS;           ///< a restarting watcher has this long; then it has cut

  // Proof test of the relays (run on the Self-test schedule)
  uint32_t proof_outputs_off = 1500;
  uint32_t proof_relay_open = 7 * SECOND_MS;
  uint32_t proof_relay_closed = 7 * SECOND_MS;
  uint32_t proof_watcher_open = 7 * SECOND_MS;  ///< longer than the mains check takes to judge
  uint32_t proof_watcher_back = 15 * SECOND_MS;

  // Runaway (a channel stuck on): every heater on a zone at 0 this long while it rose this far
  uint32_t runaway = 5 * MINUTE_MS;
  float runaway_rise = 2.0f;          ///< °C
  uint32_t runaway_within = HOUR_MS;  ///< a slower rise is the room or the sun, not a lamp

  // Lamp check
  uint32_t lamp_settle = MINUTE_MS;      ///< heater power on this long before checks start
  uint32_t lamp_watch = 20 * MINUTE_MS;  ///< full power without warming this long: check it
  uint32_t lamp_off = 5 * MINUTE_MS;     ///< switched off this long to see the zone cool
  uint32_t lamp_retry = 2 * HOUR_MS;     ///< at most one off-check per heater this often
  float lamp_shortfall = 1.0f;           ///< °C under target before a lamp at full power is watched

  // Self-tuning
  uint32_t tune_hold = 20 * MINUTE_MS;  ///< target held this long before an automatic tune
  uint32_t tune_max = 12 * HOUR_MS;     ///< a test that takes longer is dropped

  // Buzzer
  uint32_t buzz_scram = 30 * SECOND_MS;
  uint32_t buzz_alarm = 5 * MINUTE_MS;

  // Self-tuning backstop: retune after this many days (days, not milliseconds)
  uint32_t retune_days = 60;
};

/// The manual relay test ends itself after this, so heating can't stay off by accident.
static constexpr uint32_t RELAY_TEST_MAX_MS = 30 * 60 * 1000;

/// True once more than `period` has passed since `since` (wrap-safe).
inline bool elapsed(uint32_t now, uint32_t since, uint32_t period) { return now - since > period; }

/// True once `now` has reached `deadline`. Only for deadlines less than 24 days either way: a
/// deadline that's long gone, or a 0 that means "none", reads as still to come.
inline bool reached(uint32_t now, uint32_t deadline) { return static_cast<int32_t>(now - deadline) >= 0; }

}  // namespace esphome::viv_core
