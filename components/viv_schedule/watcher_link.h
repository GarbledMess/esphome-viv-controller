#pragma once
// The controller's link to the independent watcher over Wi-Fi: sends it what to watch
// (viv_core/watch_config.h), asks how it is, and passes on "Reset watcher". When to do what is
// decided by viv_core/watch_sync.h; this does the HTTP.
//
// ESP-IDF's esp_http_client, on a task of its own: an exchange can take seconds (a watcher
// that's away costs the full timeout), and the control loop mustn't wait for it. It does digest
// authentication itself, against the watcher's web server login. Elsewhere (the host build used
// by the end-to-end tests) there's no link: the page says so.

#include "esphome/core/defines.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "esphome/components/json/json_util.h"
#include "esphome/components/viv_core/watch_config.h"
#include "esphome/components/viv_core/watch_sync.h"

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
  void set_server(const std::string &host, const std::string &username, const std::string &password) {
    this->host_ = host;
    this->username_ = username;
    this->password_ = password;
  }
  const std::string &host() const { return this->host_; }
  /// Starts the link's task (ESP-IDF only).
  void start();
  /// Main loop, every second: whether a watcher is fitted, and what it should watch.
  void update(bool fitted, const viv_core::watch::WatchConfig &c, uint32_t now);
  /// "Reset watcher" from the page: sent with the next exchange. False if there's no link.
  bool request_reset();
  /// It hasn't taken the latest settings for 10 min (while fitted).
  bool behind(uint32_t now);
  /// "in_step", "waiting", "unreachable", "off" (not fitted) or "none" (no link in this build).
  std::string sync_state(uint32_t now);
  WatcherStatus status();

 protected:
  void run_();
  void step_();
  bool send_(const std::string &body);
  bool ask_();
  bool reset_();
  /// One HTTP exchange; `reply` gets the body of a 200 answer.
  bool exchange_(const char *path, const char *content_type, const std::string &body, std::string &reply);

  std::string host_;
  std::string username_;
  std::string password_;
  bool started_{false};
  std::mutex mutex_;  // everything below
  viv_core::watch::WatchSync sync_;
  bool fitted_{false};
  std::string body_;  // the settings as JSON
  bool reset_wanted_{false};
  WatcherStatus status_;
};

}  // namespace viv_schedule
}  // namespace esphome
