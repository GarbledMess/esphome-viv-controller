#include "watch_wire.h"

#include <algorithm>
#include <cstring>

#include "modbus_sniff.h"

namespace esphome::viv_core::watch {

namespace {

constexpr int16_t NO_READING = INT16_MIN;
constexpr uint16_t NOT_HEARD = 0xFFFF;
constexpr uint8_t FLAG_ALLOWS = 1;
constexpr uint8_t FLAG_TRIPPED = 2;
constexpr uint8_t FLAG_PROOF_OPEN = 4;
constexpr uint8_t FLAG_BOX = 8;
constexpr uint8_t FLAG_UNASKED = 16;
constexpr uint8_t FLAG_WANTS_BOX = 32;
constexpr size_t BOX_PAYLOAD = 2;
constexpr uint8_t FLAG_HELD = 1;

/// Little-endian writer.
class Out {
 public:
  void u8(uint8_t v) { this->b.push_back(v); }
  void u16(uint16_t v) {
    this->u8(static_cast<uint8_t>(v & 0xFF));
    this->u8(static_cast<uint8_t>(v >> 8));
  }
  void u32(uint32_t v) {
    this->u16(static_cast<uint16_t>(v & 0xFFFF));
    this->u16(static_cast<uint16_t>(v >> 16));
  }
  /// Tenths of a degree, or NO_READING.
  void tenths(float v) { this->u16(static_cast<uint16_t>(std::isfinite(v) ? std::lround(v * 10.0f) : NO_READING)); }
  /// Up to `max` characters, with a length byte first.
  void text(const std::string &s, size_t max) {
    const size_t n = std::min(s.size(), max);
    this->u8(static_cast<uint8_t>(n));
    this->b.insert(this->b.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
  }
  std::vector<uint8_t> b;
};

/// Little-endian reader: any read past the end makes ok() false.
class In {
 public:
  explicit In(const std::vector<uint8_t> &b) : b_(b) {}
  uint8_t u8() {
    if (this->at_ >= this->b_.size()) {
      this->ok_ = false;
      return 0;
    }
    return this->b_[this->at_++];
  }
  uint16_t u16() {
    const uint8_t lo = this->u8();
    return static_cast<uint16_t>(lo | (this->u8() << 8));
  }
  uint32_t u32() {
    const uint16_t lo = this->u16();
    return lo | (static_cast<uint32_t>(this->u16()) << 16);
  }
  float tenths() {
    const auto v = static_cast<int16_t>(this->u16());
    return v == NO_READING ? NAN : static_cast<float>(v) / 10.0f;
  }
  std::string text() {
    const size_t n = this->u8();
    if (this->at_ + n > this->b_.size()) {
      this->ok_ = false;
      return "";
    }
    std::string s(this->b_.begin() + static_cast<std::ptrdiff_t>(this->at_),
                  this->b_.begin() + static_cast<std::ptrdiff_t>(this->at_ + n));
    this->at_ += n;
    return s;
  }
  /// Everything read, nothing over.
  bool done() const { return this->ok_ && this->at_ == this->b_.size(); }

 protected:
  const std::vector<uint8_t> &b_;
  size_t at_{0};
  bool ok_{true};
};

bool known_type(uint8_t t) {
  return (t >= static_cast<uint8_t>(WireType::CONFIG) && t <= static_cast<uint8_t>(WireType::RESET)) ||
         t == static_cast<uint8_t>(WireType::STATUS);
}

/// The most a message of type `t` carries.
size_t max_payload(uint8_t t) {
  if (t == static_cast<uint8_t>(WireType::CONFIG) || t == static_cast<uint8_t>(WireType::STATUS))
    return WIRE_MAX_PAYLOAD;
  return t == static_cast<uint8_t>(WireType::POLL) ? BOX_PAYLOAD : 0;
}

void write_probe(Out &o, const WireProbe &p) {
  o.u8(p.address);
  o.text(p.zone, WATCH_NAME_MAX);
  o.tenths(p.cut_off);
  o.tenths(p.temp);
  o.u16(p.age_s < 0 ? NOT_HEARD : static_cast<uint16_t>(std::min<int32_t>(p.age_s, NOT_HEARD - 1)));
  o.u8(p.held ? FLAG_HELD : 0);
}

WireProbe read_probe(In &in) {
  WireProbe p;
  p.address = in.u8();
  p.zone = in.text();
  p.cut_off = in.tenths();
  p.temp = in.tenths();
  const uint16_t age = in.u16();
  p.age_s = age == NOT_HEARD ? -1 : age;
  p.held = (in.u8() & FLAG_HELD) != 0;
  return p;
}

}  // namespace

std::vector<uint8_t> wire_frame(WireType type, const std::vector<uint8_t> &payload) {
  Out o;
  o.u8(WIRE_START);
  o.u8(static_cast<uint8_t>(type));
  o.u16(static_cast<uint16_t>(payload.size()));
  o.b.insert(o.b.end(), payload.begin(), payload.end());
  o.u16(modbus_crc(o.b.data() + 1, o.b.size() - 1));
  return o.b;
}

// ---------------------------------------------------------------------------
// Reading frames
// ---------------------------------------------------------------------------
void WireReader::arrived(uint32_t now) {
  if (this->step_ != Step::START && now - this->last_ms_ > 1000)
    this->drop_();
  this->last_ms_ = now;
}

bool WireReader::feed(uint8_t b) {
  switch (this->step_) {
    case Step::START:
      if (b == WIRE_START)
        this->step_ = Step::TYPE;
      return false;
    case Step::TYPE:
      this->type_byte_ = b;
      this->step_ = known_type(b) ? Step::LEN_LO : Step::START;
      return false;
    case Step::LEN_LO:
      this->len_ = b;
      this->step_ = Step::LEN_HI;
      return false;
    case Step::LEN_HI:
      this->len_ = static_cast<uint16_t>(this->len_ | (b << 8));
      this->payload_.clear();
      // No more than its type carries: a corrupted length would swallow the messages after it.
      if (this->len_ > max_payload(this->type_byte_))
        this->drop_();
      else
        this->step_ = this->len_ == 0 ? Step::CRC_LO : Step::PAYLOAD;
      return false;
    case Step::PAYLOAD:
      this->payload_.push_back(b);
      if (this->payload_.size() == this->len_)
        this->step_ = Step::CRC_LO;
      return false;
    case Step::CRC_LO:
      this->crc_lo_ = b;
      this->step_ = Step::CRC_HI;
      return false;
    default:
      return this->finish_(b);
  }
}

bool WireReader::finish_(uint8_t crc_hi) {
  std::vector<uint8_t> covered{this->type_byte_, static_cast<uint8_t>(this->len_ & 0xFF),
                               static_cast<uint8_t>(this->len_ >> 8)};
  covered.insert(covered.end(), this->payload_.begin(), this->payload_.end());
  const uint16_t crc = static_cast<uint16_t>(this->crc_lo_ | (crc_hi << 8));
  if (crc != modbus_crc(covered.data(), covered.size())) {
    this->drop_();
    return false;
  }
  this->type_ = static_cast<WireType>(this->type_byte_);
  this->step_ = Step::START;
  return true;
}

void WireReader::drop_() {
  this->dropped_++;
  this->payload_.clear();
  this->step_ = Step::START;
}

// ---------------------------------------------------------------------------
// Payloads
// ---------------------------------------------------------------------------
std::vector<uint8_t> config_payload(const WatchConfig &c) {
  const WatchRecord r = to_record(c);
  const auto *bytes = reinterpret_cast<const uint8_t *>(&r);
  return {bytes, bytes + sizeof(r)};
}

bool read_config(const std::vector<uint8_t> &p, WatchConfig &c) {
  if (p.size() != sizeof(WatchRecord))
    return false;
  WatchRecord r{};
  std::memcpy(&r, p.data(), sizeof(r));
  return from_record(r, c);
}

std::vector<uint8_t> box_payload(float temp) {
  Out o;
  o.tenths(temp);
  return o.b;
}

float read_box(const std::vector<uint8_t> &p) {
  In in(p);
  const float temp = in.tenths();
  return in.done() ? temp : NAN;
}

std::vector<uint8_t> status_payload(const WireStatus &s, size_t max) {
  Out o;
  o.u32(s.fingerprint);
  o.u8(static_cast<uint8_t>((s.allows ? FLAG_ALLOWS : 0) | (s.tripped ? FLAG_TRIPPED : 0) |
                            (s.proof_open ? FLAG_PROOF_OPEN : 0) | (s.has_box ? FLAG_BOX : 0) |
                            (s.unasked ? FLAG_UNASKED : 0) | (s.wants_box ? FLAG_WANTS_BOX : 0)));
  o.tenths(s.box_temp);
  o.tenths(s.box_cut_off);
  o.text(s.state, WIRE_STATE_MAX);
  const size_t count_at = o.b.size();
  o.u8(0);
  for (const WireProbe &p : s.probes) {
    const size_t before = o.b.size();
    write_probe(o, p);
    if (o.b.size() > max || o.b[count_at] == UINT8_MAX) {
      o.b.resize(before);
      break;
    }
    o.b[count_at]++;
  }
  return o.b;
}

bool read_status(const std::vector<uint8_t> &p, WireStatus &s) {
  In in(p);
  s.fingerprint = in.u32();
  const uint8_t flags = in.u8();
  s.allows = (flags & FLAG_ALLOWS) != 0;
  s.tripped = (flags & FLAG_TRIPPED) != 0;
  s.proof_open = (flags & FLAG_PROOF_OPEN) != 0;
  s.has_box = (flags & FLAG_BOX) != 0;
  s.unasked = (flags & FLAG_UNASKED) != 0;
  s.wants_box = (flags & FLAG_WANTS_BOX) != 0;
  s.box_temp = in.tenths();
  s.box_cut_off = in.tenths();
  s.state = in.text();
  const size_t n = in.u8();
  s.probes.clear();
  for (size_t i = 0; i < n; i++)
    s.probes.push_back(read_probe(in));
  return in.done();
}

}  // namespace esphome::viv_core::watch
