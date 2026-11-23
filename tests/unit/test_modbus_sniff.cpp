#include <doctest/doctest.h>

#include <cstdlib>
#include <vector>

#include "modbus_sniff.h"

using namespace esphome::viv_core::watch;

namespace {
std::vector<uint8_t> frame(std::vector<uint8_t> f) {
  const uint16_t c = modbus_crc(f.data(), f.size());
  f.push_back(static_cast<uint8_t>(c & 0xFF));
  f.push_back(static_cast<uint8_t>(c >> 8));
  return f;
}
}  // namespace

TEST_CASE("modbus CRC (known value)") {
  const uint8_t req[] = {0x01, 0x04, 0x00, 0x01, 0x00, 0x02};
  CHECK(modbus_crc(req, sizeof(req)) == 0x0B20);  // sent as 20 0B: the XY-MD0x read request
}

TEST_CASE("sniffer finds the probes' replies among requests, errors and noise") {
  ModbusSniffer s;
  ModbusSniffer::Reply r;
  std::vector<uint8_t> stream;
  srand(1);
  for (int k = 0; k < 300; k++) {
    const auto a = static_cast<uint8_t>(1 + k % 3);
    const auto t = static_cast<int16_t>(200 + k);
    const auto h = static_cast<uint16_t>(550 + k);
    const auto req = frame({a, 0x04, 0x00, 0x01, 0x00, 0x02});
    const auto rep = frame({a, 0x04, 0x04, static_cast<uint8_t>(t >> 8), static_cast<uint8_t>(t),
                            static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h)});
    if (k % 2 == 0)
      stream.insert(stream.end(), req.begin(), req.end());
    if (k % 17 == 0)
      for (int n = 0; n < 3; n++)
        stream.push_back(static_cast<uint8_t>(rand() & 0xFF));
    if (k % 29 == 0) {
      const auto e = frame({a, 0x84, 0x02});
      stream.insert(stream.end(), e.begin(), e.end());
    }
    stream.insert(stream.end(), rep.begin(), rep.end());
  }
  int replies = 0;
  int bad = 0;
  for (uint8_t b : stream) {
    if (!s.feed(b, r))
      continue;
    replies++;
    const auto t = static_cast<int16_t>((r.data[0] << 8) | r.data[1]);
    if (r.count != 4 || r.addr < 1 || r.addr > 3 || t < 200 || t > 500)
      bad++;
  }
  CHECK(replies >= 290);
  CHECK(bad == 0);
  CHECK(s.frames() > 0);
}
