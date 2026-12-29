// Offline AN3155 fixture. No serial port or ESPHome installation required.
#include "../esphome/mastertronic_backup.h"
#include <algorithm>
#include <cassert>
#include <deque>
#include <iostream>
#include <vector>

using Bytes = std::vector<uint8_t>;
using mt_backup::Reader;

struct Bus {
  std::deque<uint8_t> rx;
  std::vector<Bytes> tx;
  int available() { return static_cast<int>(rx.size()); }
  void write_array(const uint8_t *data, size_t count) { tx.emplace_back(data, data + count); }
  bool read_array(uint8_t *out, size_t n) {
    assert(rx.size() >= n);
    for (size_t i = 0; i < n; ++i) {
      out[i] = rx.front();
      rx.pop_front();
    }
    return true;
  }
};

struct Fixture {
  Bus bus;
  Reader reader;
  uint32_t now{2500};
  std::string request(int part = 0, int ticket = 5) { return reader.request(&bus, ticket, part, now); }
  void feed(Bytes data = {}, unsigned advance = 5) {
    bus.rx.insert(bus.rx.end(), data.begin(), data.end());
    now += advance;
    reader.poll(&bus, now);
  }
  void start() {
    feed();
    assert(bus.tx.empty());
    assert(request(-1) == "invalid" && request(130) == "invalid");
    assert(request(0, 0) == "invalid" && request(1) == "sequence" && bus.tx.empty());
    assert(request() == "waiting" && request() == "waiting" && request(0, 6) == "occupied");
    assert(bus.tx.size() == 1 && bus.tx.back() == Bytes{0x7F});
  }
  void identify(uint8_t low = 0x40) {
    start();
    feed({0x79});
    assert(bus.tx.back() == Bytes({2, 0xFD}));
    feed({0x79, 1, 4});
    assert(bus.tx.size() == 2);
    feed({low, 0x79});
  }
  void stopped(const char *error, size_t n) {
    assert(request() == error);
    feed({0x79});
    assert(request(1) == error && reader.hex_data().empty() && bus.tx.size() == n);
  }
};

static void failure_cases() {
  Fixture quiet;
  quiet.feed({0x40, 0x23});
  assert(quiet.request() == "not_quiet" && quiet.bus.tx.empty());
  Fixture timeout;
  timeout.start();
  timeout.feed({}, 1600);
  timeout.stopped("sync_timeout", 1);
  Fixture other;
  other.identify(0x41);
  other.stopped("wrong_id", 2);
  Fixture bad;
  bad.start();
  bad.feed({0x79, 0x79});
  bad.stopped("unexpected_rx", 1);
  for (int i = 0; i < 3; ++i) {
    Fixture locked;
    locked.identify();
    if (i == 2)
      locked.feed({0x1F, 0x1F});
    else {
      locked.feed({0x1F});
      if (i == 1)
        locked.feed({0x1F});
      else
        locked.feed({}, 150);
    }
    locked.stopped(i ? "read_double_nack" : "read_nack", 3);
  }
  Fixture addr;
  addr.identify();
  addr.feed({0x79});
  addr.feed({0x1F});
  addr.stopped("nack", 4);
  Fixture partial;
  partial.identify();
  partial.feed({0x79});
  partial.feed({0x79});
  partial.feed({0x79, 0x22, 0x00});
  partial.feed({}, 1700);
  partial.stopped("rx_timeout", 5);
}

int main() {
  failure_cases();
  Fixture f;
  f.identify();
  assert(f.reader.pid() == 0x440);
  for (int part = 0; part < 130; ++part) {
    assert(f.request(part) == "waiting");
    if (part != 129)
      assert(f.request(part + 1) == "sequence");
    bool options = part >= 128;
    for (unsigned block = 0; block < (options ? 1u : 4u); ++block) {
      assert(f.bus.tx.back() == Bytes({0x11, 0xEE}));
      f.feed({0x79});
      auto address = f.bus.tx.back();
      assert(address.size() == 5);
      unsigned target = options ? 0x1FFFF800u : 0x08000000u + (part % 64) * 1024u + block * 256u;
      unsigned actual = 0;
      uint8_t sum = 0;
      for (int j = 0; j < 4; ++j) {
        actual = (actual << 8) | address[j];
        sum ^= address[j];
      }
      assert(actual == target && sum == address[4]);
      f.feed({0x79});
      assert(f.bus.tx.back() == (options ? Bytes{15, 240} : Bytes{255, 0}));
      Bytes packet{0x79};
      for (unsigned i = 0; i < (options ? 16u : 256u); ++i)
        packet.push_back(static_cast<uint8_t>(options ? (i % 2 ? 0x55 : 0xAA) : (i + (target >> 8))));
      if (part % 64 == 0 && !block && !options) {
        Bytes vectors{0xe0, 0x0b, 0, 0x20, 0xc9, 0, 0, 8};
        std::copy(vectors.begin(), vectors.end(), packet.begin() + 1);
      }
      if (block % 2) {
        f.feed(Bytes(packet.begin(), packet.begin() + 71));
        assert(f.request(part) == "waiting" && f.reader.hex_data().empty());
        f.feed(Bytes(packet.begin() + 71, packet.end()));
      } else {
        f.feed(packet);
      }
    }
    assert(f.request(part) == "ready" && f.request(part) == "ready");
    assert(f.reader.hex_data().size() == (options ? 32 : 2048));
    std::cout << f.reader.hex_data() << '\n';
  }
  assert(f.request(0) == "sequence");
  assert(f.bus.tx.size() == 2 + 3 * (512 + 2));
}
