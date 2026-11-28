#pragma once
// Listens to a Modbus RTU bus without ever transmitting, and picks out the probes' answers to
// "read input registers" (function 0x04). Frames are found by their CRC, so it needs no timing:
// it works on bytes read in bursts from a UART buffer, and resynchronises by itself after noise.
// Pure C++ so it can be tested on a PC.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::viv_core::watch {

inline uint16_t modbus_crc(const uint8_t *d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++)
      crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

class ModbusSniffer {
 public:
  struct Reply {
    uint8_t addr;
    uint8_t count;  // data bytes
    uint8_t data[32];
  };
  /// Feed one byte. Returns true when it completed a reply to a read (function 0x04), in `out`.
  /// Any CRC-valid frame (request, reply or error reply) counts as bus activity: frames().
  bool feed(uint8_t b, Reply &out) {
    if (this->n_ == sizeof(this->buf_))
      this->drop_(1);
    this->buf_[this->n_++] = b;
    bool got = false;
    while (this->n_ >= MIN_FRAME) {
      const Match m = this->match_();
      if (m.wait)
        break;
      if (m.len == 0) {
        this->drop_(1);  // no frame starts here: slide on
        continue;
      }
      if (m.reply) {
        out.addr = this->buf_[0];
        out.count = this->buf_[2];
        memcpy(out.data, this->buf_ + 3, out.count);
        got = true;
      }
      this->frames_++;
      this->drop_(m.len);
    }
    return got;
  }
  uint32_t frames() const { return this->frames_; }

 protected:
  static constexpr uint8_t READ_INPUT = 0x04;
  static constexpr uint8_t ERROR_BIT = 0x80;
  static constexpr size_t MIN_FRAME = 5;    ///< an error reply: addr fn code crc crc
  static constexpr size_t REQUEST_LEN = 8;  ///< addr fn reg reg count count crc crc
  static constexpr uint8_t MAX_DATA = 32;

  struct Match {
    size_t len{0};      ///< bytes of the frame at the start of the buffer, 0 = none
    bool reply{false};  ///< it's a reply to a read
    bool wait{false};   ///< it could still become a frame: wait for more bytes
  };

  /// Is there a frame at the start of the buffer?
  Match match_() const {
    const uint8_t fn = this->buf_[1];
    if (fn == READ_INPUT)
      return this->match_read_();
    if ((fn & ERROR_BIT) && this->crc_ok_(MIN_FRAME))
      return {MIN_FRAME, false, false};
    if (!(fn & ERROR_BIT) && this->n_ < REQUEST_LEN)
      return {0, false, true};
    if (this->n_ >= REQUEST_LEN && this->crc_ok_(REQUEST_LEN))  // some other 8-byte request
      return {REQUEST_LEN, false, false};
    return {};
  }

  /// A read-input-registers frame: the reply (by its byte count) or the request.
  Match match_read_() const {
    const uint8_t count = this->buf_[2];
    const bool count_ok = count > 0 && count <= MAX_DATA;
    const size_t reply_len = MIN_FRAME + count;
    if (count_ok && this->n_ >= reply_len && this->crc_ok_(reply_len))
      return {reply_len, true, false};
    if (this->n_ >= REQUEST_LEN && this->crc_ok_(REQUEST_LEN))
      return {REQUEST_LEN, false, false};
    // Not complete yet? Wait while it could still become a reply or a request.
    const bool could_grow = this->n_ < REQUEST_LEN || (count_ok && this->n_ < reply_len);
    return {0, false, could_grow};
  }

  bool crc_ok_(size_t len) const {
    const uint16_t c = modbus_crc(this->buf_, len - 2);
    return this->buf_[len - 2] == (c & 0xFF) && this->buf_[len - 1] == (c >> 8);
  }
  void drop_(size_t k) {
    memmove(this->buf_, this->buf_ + k, this->n_ - k);
    this->n_ -= k;
  }
  uint8_t buf_[64];
  size_t n_{0};
  uint32_t frames_{0};
};

}  // namespace esphome::viv_core::watch
