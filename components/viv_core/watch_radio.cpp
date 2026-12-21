#include "watch_radio.h"

#include <algorithm>
#include <utility>

#include "watch_wire.h"

namespace esphome::viv_core::watch {

namespace {

constexpr std::array<uint8_t, 4> MAGIC{'V', 'W', 'R', '1'};
constexpr size_t AT_ROLE = 4;
constexpr size_t AT_NUMBER = 5;
constexpr size_t AT_ECHO = 13;
constexpr size_t AT_TAKEN = 21;
constexpr size_t AT_FRAME = 22;
constexpr size_t MAC_LEN = 16;
static_assert(AT_FRAME + MAC_LEN == RADIO_OVERHEAD);
static_assert(sizeof(WatchRecord) + WIRE_OVERHEAD + RADIO_OVERHEAD <= RADIO_MAX_PACKET, "the settings must fit");

void put_u64(std::vector<uint8_t> &out, uint64_t v) {
  for (int i = 0; i < 8; i++)
    out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

uint64_t get_u64(const uint8_t *p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++)
    v |= static_cast<uint64_t>(p[i]) << (8 * i);
  return v;
}

/// Compared in full whatever differs, so the time taken says nothing about the right MAC.
bool same(const RadioMac &a, const uint8_t *b) {
  uint8_t diff = 0;
  for (size_t i = 0; i < a.size(); i++)
    diff = static_cast<uint8_t>(diff | (a[i] ^ b[i]));
  return diff == 0;
}

}  // namespace

RadioEnd::RadioEnd(RadioRole role, Sign sign, Random random)
    : role_(role), sign_(std::move(sign)), random_(std::move(random)), mine_(this->random_()) {}

std::vector<uint8_t> RadioEnd::seal(const std::vector<uint8_t> &frame, bool taken) {
  if (frame.size() + RADIO_OVERHEAD > RADIO_MAX_PACKET)
    return {};
  // The controller gives out a new number with each request, so a late answer to an old one is old.
  if (this->role_ == RadioRole::CONTROLLER)
    this->mine_ = this->random_();
  std::vector<uint8_t> out(MAGIC.begin(), MAGIC.end());
  out.push_back(static_cast<uint8_t>(this->role_));
  put_u64(out, this->mine_);
  put_u64(out, this->theirs_);
  out.push_back(taken ? 1 : 0);
  out.insert(out.end(), frame.begin(), frame.end());
  const RadioMac mac = this->sign_(out.data(), out.size());
  out.insert(out.end(), mac.begin(), mac.end());
  return out;
}

bool RadioEnd::open(const uint8_t *data, size_t len, RadioMessage &out) {
  if (len < RADIO_OVERHEAD || len > RADIO_MAX_PACKET || !std::equal(MAGIC.begin(), MAGIC.end(), data))
    return false;
  const RadioRole other = this->role_ == RadioRole::CONTROLLER ? RadioRole::WATCHER : RadioRole::CONTROLLER;
  if (data[AT_ROLE] != static_cast<uint8_t>(other) || !same(this->sign_(data, len - MAC_LEN), data + len - MAC_LEN))
    return false;
  out.fresh = get_u64(data + AT_ECHO) == this->mine_;
  out.taken = data[AT_TAKEN] != 0;
  out.frame.assign(data + AT_FRAME, data + len - MAC_LEN);
  this->theirs_ = get_u64(data + AT_NUMBER);
  if (out.fresh)
    this->mine_ = this->random_();
  return true;
}

}  // namespace esphome::viv_core::watch
