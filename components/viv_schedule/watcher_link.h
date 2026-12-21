#pragma once
// The controller's wired link to the independent watcher: a UART from LOLIN pin 42 to the C3's
// pin 7, and back from the C3's pin 10 to LOLIN pin 18 (viv_core/watch_wire.h has the frames).
// It sends the watcher what to watch (viv_core/watch_config.h), asks how it is, passes on "Reset
// watcher", and opens it for the scheduled proof test. When to send or ask is decided by
// viv_core/watch_sync.h.
//
// While the wire is down (viv_core/link_health.h) every message also goes over Wi-Fi (viv_radio), and
// the controller raises an alarm for as long as it lasts. The wire is still tried every time.
//
// Everything runs on the main loop; the web server's task only reads status() and sync_state(),
// under the mutex. A build without the `watcher:` block (the host build used by the end-to-end
// tests) has no VIV_WATCHER_LINK: no wire, so it sends nothing and hears nothing.

#include "esphome/core/defines.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "esphome/components/switch/switch.h"
#ifdef VIV_WATCHER_LINK
#include "esphome/components/uart/uart.h"
#endif
#ifdef VIV_WATCHER_RADIO
#include "esphome/components/viv_radio/viv_radio.h"
#endif
#include "esphome/components/viv_core/link_health.h"
#include "esphome/components/viv_core/watch_config.h"
#include "esphome/components/viv_core/watch_sync.h"
#include "esphome/components/viv_core/watch_wire.h"

namespace esphome {
namespace viv_schedule {

/// One probe as the watcher last reported it.
struct WatcherProbe {
  uint8_t address{0};
  std::string zone;
  float cut_off{NAN};
  float temp{NAN};
  int32_t age_s{-1};  ///< since it was last heard, -1 if not yet
  bool held{false};   ///< dropped from the settings, still watched for its hold-off
};

/// How the watcher last said it was.
struct WatcherStatus {
  bool known{false};
  std::string state;
  bool allows{false};
  bool tripped{false};
  std::vector<WatcherProbe> probes;
  bool box{false};
  float box_temp{NAN};
  float box_cut_off{NAN};
};

class WatcherLink {
 public:
#ifdef VIV_WATCHER_LINK
  void set_uart(uart::UARTComponent *uart) { this->uart_ = uart; }
#endif
#ifdef VIV_WATCHER_RADIO
  void set_radio(viv_radio::VivRadio *radio);
#endif
  /// Main loop, every pass: reads the watcher's answers and sends whatever is due.
  void loop(uint32_t now);
  /// Main loop, every second: whether a watcher is fitted, and what it should watch.
  void update(bool fitted, const viv_core::watch::WatchConfig &c, uint32_t now);
  /// "Reset watcher" from the page: sent with the next pass. False if no watcher is fitted.
  bool request_reset();
  /// The scheduled proof test wants the watcher open (or closed again).
  void set_proof_open(bool open);
  /// It hasn't taken the latest settings for 10 min (while fitted).
  bool behind(uint32_t now);
  /// "in_step", "waiting", "unreachable" (no answer, by wire or Wi-Fi) or "off" (not fitted).
  std::string sync_state(uint32_t now);
  /// "ok", "starting", "deaf" (it speaks on pin 18, but says it hears nothing from pin 42),
  /// "garbled" (something comes back on pin 18, but nothing valid) or "silent" (nothing does).
  std::string wire_state(uint32_t now);
  /// Its answers are coming over Wi-Fi.
  bool wifi(uint32_t now);
  /// For the alarms: the wire is down (or was within the last minute); nothing gets through at all.
  bool wire_warning();
  bool lost(uint32_t now);
  WatcherStatus status();

 protected:
  void read_(uint32_t now);
  void on_status_(const viv_core::watch::WireStatus &s, bool by_wifi, uint32_t now);
#ifdef VIV_WATCHER_RADIO
  void on_radio_(const viv_core::watch::RadioMessage &m);
#endif
  void send_(viv_core::watch::WireType type, const std::vector<uint8_t> &payload = {});
  void step_(uint32_t now);
  void send_due_(uint32_t now);

#ifdef VIV_WATCHER_LINK
  uart::UARTComponent *uart_{nullptr};
#endif
#ifdef VIV_WATCHER_RADIO
  viv_radio::VivRadio *radio_{nullptr};
#endif
  viv_core::watch::WireType radio_sent_{viv_core::watch::WireType::NONE};  // the last one over Wi-Fi
  viv_core::watch::WireReader reader_;
  std::vector<uint8_t> config_;  // CONFIG's payload: what it should watch now
  bool proof_open_{false};
  bool proof_changed_{false};
  uint32_t proof_sent_ms_{0};
  bool waiting_{false};  // a request is out, not yet answered
  uint32_t asked_ms_{0};
  uint32_t step_ms_{0};

  std::mutex mutex_;  // everything below
  viv_core::watch::WatchSync sync_{viv_core::watch::SyncTiming{2000, 5000, 10000, 10 * 60 * 1000}};
  bool fitted_{false};
  bool reset_wanted_{false};
  viv_core::watch::LinkHealth health_;  // changed only on the main loop
  WatcherStatus status_;
};

/// "Watcher proof test": the controller's proof test turns it on to open the watcher
/// (packages/hardware/lolin-s3-pro.yaml, id watcher_test). Internal: not for Home Assistant.
class WatcherTestSwitch : public switch_::Switch {
 public:
  void set_link(WatcherLink *link) { this->link_ = link; }

 protected:
  void write_state(bool state) override;
  WatcherLink *link_{nullptr};
};

}  // namespace viv_schedule
}  // namespace esphome
