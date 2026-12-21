#pragma once
// How the wire to the independent watcher is doing, from the controller's end (pure C++,
// unit-tested). While it's down, the same messages also go over Wi-Fi (watch_radio.h).

#include <cstdint>

namespace esphome::viv_core::watch {

enum class WireState : uint8_t {
  STARTING,  ///< too soon to say
  OK,        ///< the watcher answers over it
  DEAF,      ///< the watcher speaks over it, but says it hears nothing (pin 42 -> its pin 7)
  GARBLED,   ///< something comes back, but nothing valid
  SILENT,    ///< nothing comes back
};

class LinkHealth {
 public:
  /// No answer for this long: the wire is down.
  static constexpr uint32_t DOWN_AFTER = 10 * 1000;
  /// The warning stays until the wire has worked for this long, so a loose one doesn't blink.
  static constexpr uint32_t WARN_HOLD = 60 * 1000;
  /// Nothing by wire or by Wi-Fi for this long: no contact.
  static constexpr uint32_t LOST_AFTER = 30 * 1000;

  /// Start (again): at start-up, or when the watcher is fitted.
  void begin(uint32_t now);
  void wire_bytes(uint32_t now) { this->bytes_.mark(now); }
  void wire_unasked(uint32_t now) { this->unasked_.mark(now); }
  void wire_answered(uint32_t now) { this->answered_.mark(now); }
  void wifi_answered(uint32_t now) { this->wifi_.mark(now); }
  /// Every pass or so: keeps the warning up to date.
  void update(uint32_t now);

  WireState wire(uint32_t now) const;
  /// The wire is down, so Wi-Fi is needed.
  bool wire_down(uint32_t now) const;
  /// Answers are coming over Wi-Fi.
  bool wifi(uint32_t now) const { return this->wifi_.within(now, DOWN_AFTER); }
  /// The wire is down, or was within the last minute.
  bool warn() const { return this->warn_; }
  /// Neither the wire nor Wi-Fi gets through.
  bool lost(uint32_t now) const;

 protected:
  struct Last {
    bool any{false};
    uint32_t ms{0};
    void mark(uint32_t now) {
      this->any = true;
      this->ms = now;
    }
    bool within(uint32_t now, uint32_t span) const { return this->any && now - this->ms < span; }
  };
  Last bytes_, unasked_, answered_, wifi_, down_, start_;
  bool warn_{false};
};

}  // namespace esphome::viv_core::watch
