#pragma once
// What the controller logic needs from the outside world. viv_control.cpp implements these
// with ESPHome entities; the unit tests implement them with a simulated vivarium.

#include <string>

namespace esphome::viv_core {

/// One heater's PID loop.
class PidPort {
 public:
  virtual ~PidPort() = default;
  virtual float kp() const = 0;
  virtual float ki() const = 0;
  virtual float target() const = 0;  ///< NAN if none, or if it isn't set to heat
  /// PI gains (no derivative: the controller is PI only).
  virtual void set_gains(float kp, float ki) = 0;
  /// New target, heating mode.
  virtual void set_target(float target) = 0;
  virtual void reset_integral() = 0;
  virtual void set_integral(float value) = 0;
  /// Relay autotune: output switches between `positive` and `negative` around the target.
  virtual void start_autotune(float noise_band, float positive, float negative) = 0;
  /// Drops a running autotune: its gains stay as they were.
  virtual void stop_autotune() = 0;
  /// Feeds the PID its input (the heater's regulated temperature); it then reports a new
  /// demand through Controller::set_demand().
  virtual void feed(float regulated) = 0;
};

class ControllerIo {
 public:
  virtual ~ControllerIo() = default;
  /// Dimmer channel setting 0..1 (already corrected for the phase-angle power curve).
  virtual void set_dimmer(int heater, float setting) = 0;
  virtual void set_scram_relay(bool on) = 0;
  /// Asks the optional watcher to open its relay (scheduled proof test).
  virtual void set_watcher_test(bool on) = 0;
  virtual void set_aux(int aux, bool on) = 0;
  virtual void play(const std::string &tune) = 0;
  virtual void stop_sound() = 0;
  virtual bool sound_playing() const = 0;
  /// Something worth recording in the event log.
  virtual void event(const std::string &text) = 0;
  virtual void scram_reason(const std::string &text) = 0;
  /// Stores a heater's gains (the user-visible settings) after a self-tune.
  virtual void store_gains(int heater, float kp, float ki) = 0;
  /// Persistent state changed: save it.
  virtual void save() = 0;
  virtual PidPort &pid(int heater) = 0;
};

}  // namespace esphome::viv_core
