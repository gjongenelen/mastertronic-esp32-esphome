#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mt_backup {

// AN3155 §§2, 3.3, 3.4. No generic command, address, or data forwarding.
// One session per ESP boot. Only one page stays in RAM. The caller must
// receive a page before the next page can be started.
class Reader {
 public:
  // 0..63, 64..127: two independent forward passes over main flash.
  // 128, 129: two separate read-only snapshots of the 16 option bytes.
  template<class Bus>
  const char *request(Bus *bus, int32_t ticket, int32_t part, uint32_t now) {
    if (ticket <= 0 || part < 0 || part >= 130)
      return "invalid";
    if (ticket_ && ticket != ticket_)
      return "occupied";
    if (error_)
      return error_;
    if (!ticket_) {
      if (part != 0)
        return "sequence";
      if (now < 1000 || now - last_rx_ < 500 || bus->available())
        return "not_quiet";
      ticket_ = ticket;
      part_ = 0;
      const uint8_t sync[] = {0x7F};
      send(bus, sync, Stage::sync, 1, now);
      return "waiting";
    }
    if (part == part_) {
      if (stage_ != Stage::ready)
        return "waiting";
      delivered_ = true;
      return "ready";
    }
    if (part != part_ + 1 || !delivered_ || stage_ != Stage::ready)
      return "sequence";
    if (bus->available()) {
      fail("unexpected_rx");
      return error_;
    }
    part_ = part;
    used_ = 0;
    delivered_ = false;
    read_command(bus, now);
    return "waiting";
  }

  template<class Bus> void poll(Bus *bus, uint32_t now) {
    if (error_)
      return;
    const int available = bus->available();
    if (available < 0) {
      fail("uart");
      return;
    }
    if (!ticket_) {
      if (available > 0) {
        last_rx_ = now;
        const size_t count = static_cast<size_t>(available);
        if (!bus->read_array(rx_.data(), count > rx_.size() ? rx_.size() : count))
          fail("uart");
      }
      return;
    }
    if (stage_ == Stage::ready) {
      if (available)
        fail("unexpected_rx");
      return;
    }
    if (stage_ == Stage::denied) {
      // F030x8 ROM v2.1 can deliver a second NACK on an RDP refusal.
      if (available > 0) {
        uint8_t second = 0;
        const bool pair = available == 1 && bus->read_array(&second, 1) && second == 0x1F;
        fail(pair ? "read_double_nack" : "unexpected_rx");
      } else if (now - since_ >= 100) {
        fail("read_nack");
      }
      return;
    }
    if (now - since_ >= 1500) {
      fail(stage_ == Stage::sync ? "sync_timeout" : "rx_timeout");
      return;
    }
    if (!available)
      return;
    // At most an ACK and one complete data block can arrive together.
    const size_t count = static_cast<size_t>(available);
    if (count > rx_.size() - received_ || !bus->read_array(rx_.data() + received_, count)) {
      fail("uart");
      return;
    }
    received_ += count;
    if (rx_[0] != 0x79) {
      if (stage_ == Stage::read && rx_[0] == 0x1F && part_ == 0 && used_ == 0) {
        if (received_ == 1) {
          stage_ = Stage::denied;
          since_ = now;
        } else {
          fail(received_ == 2 && rx_[1] == 0x1F ? "read_double_nack" : "unexpected_rx");
        }
      } else {
        fail(rx_[0] == 0x1F ? "nack" : "unexpected_rx");
      }
      return;
    }
    if (received_ < expected_)
      return;
    if (received_ != expected_) {
      fail("unexpected_rx");
      return;
    }
    switch (stage_) {
      case Stage::sync: {
        const uint8_t get_id[] = {0x02, 0xFD};
        send(bus, get_id, Stage::identify, 5, now);
        break;
      }
      case Stage::identify:
        if (rx_[1] != 1 || rx_[4] != 0x79) {
          fail("id_format");
          return;
        }
        pid_ = (uint16_t(rx_[2]) << 8) | rx_[3];
        if (pid_ != 0x0440) {
          fail("wrong_id");
          return;
        }
        read_command(bus, now);
        break;
      case Stage::read: {
        const uint32_t address = options() ? 0x1FFFF800u :
            0x08000000u + uint32_t(part_ % 64) * 1024u + uint32_t(used_);
        const uint8_t a = address >> 24, b = uint8_t(address >> 16),
                      c = uint8_t(address >> 8), d = uint8_t(address);
        const uint8_t location[] = {a, b, c, d, uint8_t(a ^ b ^ c ^ d)};
        send(bus, location, Stage::address, 1, now);
        break;
      }
      case Stage::address: {
        const uint8_t n = options() ? 15 : 255;
        const uint8_t length[] = {n, uint8_t(~n)};
        send(bus, length, Stage::data, size_t(n) + 2, now);
        break;
      }
      case Stage::data:
        for (size_t i = 1; i < received_; ++i)
          page_[used_++] = rx_[i];
        if (options() || used_ == page_.size())
          stage_ = Stage::ready;
        else
          read_command(bus, now);
        break;
      default:
        fail("unexpected_rx");
    }
  }

  uint16_t pid() const { return pid_; }
  std::string hex_data() const {
    if (error_ || stage_ != Stage::ready)
      return {};
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * used_);
    for (size_t i = 0; i < used_; ++i) {
      out.push_back(digits[page_[i] >> 4]);
      out.push_back(digits[page_[i] & 15]);
    }
    return out;
  }

 private:
  enum class Stage { idle, sync, identify, read, address, data, ready, denied };
  Stage stage_{Stage::idle};
  std::array<uint8_t, 257> rx_{};
  std::array<uint8_t, 1024> page_{};
  size_t used_{}, received_{}, expected_{};
  int32_t ticket_{}, part_{};
  uint32_t since_{}, last_rx_{};
  uint16_t pid_{};
  bool delivered_{};
  const char *error_{};

  bool options() const { return part_ >= 128; }
  void fail(const char *error) { error_ = error; }

  template<class Bus, size_t N>
  void send(Bus *bus, const uint8_t (&bytes)[N], Stage next, size_t expected, uint32_t now) {
    stage_ = next;
    received_ = 0;
    expected_ = expected;
    since_ = now;
    bus->write_array(bytes, N);
  }
  template<class Bus> void read_command(Bus *bus, uint32_t now) {
    const uint8_t read[] = {0x11, 0xEE};
    send(bus, read, Stage::read, 1, now);
  }
};

inline Reader reader;
}  // namespace mt_backup
