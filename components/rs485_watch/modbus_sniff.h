#pragma once
// Listens to a Modbus RTU bus without ever transmitting, and picks out the probes' answers to
// "read input registers" (function 0x04). Frames are found by their CRC, so it needs no timing:
// it works on bytes read in bursts from a UART buffer, and resynchronises by itself after noise.
// Pure C++ so it can be tested on a PC.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome {
namespace rs485_watch {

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
    while (this->n_ >= 5) {
      const uint8_t fn = this->buf_[1];
      if (fn == 0x04 && this->n_ >= 3) {
        const size_t reply_len = 5 + (size_t) this->buf_[2];
        if (this->buf_[2] > 0 && this->buf_[2] <= 32 && this->n_ >= reply_len && this->crc_ok_(reply_len)) {
          out.addr = this->buf_[0];
          out.count = this->buf_[2];
          memcpy(out.data, this->buf_ + 3, out.count);
          this->frames_++;
          this->drop_(reply_len);
          got = true;
          continue;
        }
        if (this->n_ >= 8 && this->crc_ok_(8)) {  // a request: addr 04 reg reg count count crc crc
          this->frames_++;
          this->drop_(8);
          continue;
        }
        // Not complete yet? Wait while it could still become a reply or a request.
        if (this->n_ < 8 || (this->buf_[2] > 0 && this->buf_[2] <= 32 && this->n_ < 5 + (size_t) this->buf_[2]))
          break;
      } else if ((fn & 0x80) && this->crc_ok_(5)) {  // error reply
        this->frames_++;
        this->drop_(5);
        continue;
      }
      if (fn != 0x04 && !(fn & 0x80) && this->n_ < 8)
        break;
      if (fn != 0x04 && this->n_ >= 8 && this->crc_ok_(8)) {  // some other 8-byte request
        this->frames_++;
        this->drop_(8);
        continue;
      }
      this->drop_(1);  // no frame starts here: slide on
    }
    return got;
  }
  uint32_t frames() const { return this->frames_; }

 protected:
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

}  // namespace rs485_watch
}  // namespace esphome
