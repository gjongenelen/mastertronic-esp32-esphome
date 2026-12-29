#pragma once
#include "mastertronic_pi.h"
#include "mastertronic_pi_flash.h"

#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_system.h"
#include "esphome/core/preferences.h"
#include "esphome/components/uart/uart_component.h"
#endif

namespace mastertronic::service {
// Persist the requested mode and, before the first erase, a recovery lock.
// Rebooting the ESP never pulses NRST or resumes an upload.
struct Guard {
  uint32_t mode=0;  // 0 application, 1 bootloader, 2 incomplete programming
  char target[65]{}, tail[65]{};
};

#ifdef ESP_PLATFORM
class Pins {
  static constexpr gpio_num_t BOOT = GPIO_NUM_26, RESET = GPIO_NUM_27;
  esphome::ESPPreferenceObject prefs;
 public:
  Guard load() {
    prefs=esphome::global_preferences->make_preference<Guard>(0x4d545042);
    Guard g{};
    prefs.load(&g);
    g.target[64]=g.tail[64]=0;
    return g;
  }
  bool save(const Guard &g) {
    return prefs.save(&g) && esphome::global_preferences->sync();
  }
  bool setup(bool rom) {
    // Select GPIO mode explicitly. gpio_config enables open drain before output.
    gpio_config_t reset_cfg{};
    reset_cfg.pin_bit_mask=1ULL<<RESET;
    reset_cfg.mode=GPIO_MODE_INPUT_OUTPUT_OD;
    gpio_config_t boot_cfg{};
    boot_cfg.pin_bit_mask=1ULL<<BOOT;
    boot_cfg.mode=GPIO_MODE_INPUT_OUTPUT;
    // Preload the latches before enabling outputs. RESET is never driven high.
    return gpio_set_level(RESET,1)==ESP_OK &&
           gpio_config(&reset_cfg)==ESP_OK &&
           gpio_set_level(BOOT,rom)==ESP_OK &&
           gpio_config(&boot_cfg)==ESP_OK;
  }
  bool select(bool rom) { return gpio_set_level(BOOT,rom)==ESP_OK; }
  bool reset(bool low) { return gpio_set_level(RESET,!low)==ESP_OK; }
  bool levels(bool rom, bool low) {
    return gpio_get_level(BOOT)==int(rom) && gpio_get_level(RESET)==int(!low);
  }
  template<class Bus> bool parity(Bus *bus, bool rom) {
    bus->flush();
    // NRST is held low. Keep ESPHome's existing driver, event queue and
    // RX task alive while switching between application and ROM parity.
    const auto port=static_cast<uart_port_t>(bus->get_hw_serial_number());
    const auto parity=rom ? UART_PARITY_EVEN : UART_PARITY_DISABLE;
    uart_parity_t actual;
    if (uart_set_parity(port,parity)!=ESP_OK ||
        uart_get_parity(port,&actual)!=ESP_OK || actual!=parity) return false;
    bus->set_parity(rom ? esphome::uart::UART_CONFIG_PARITY_EVEN : esphome::uart::UART_CONFIG_PARITY_NONE);
    return !bus->is_failed();
  }
};
inline Pins pins;
#endif

class BootControl {
  enum Mode { app, select_boot, holding, settling, rom, interrupted } mode=app;
  Guard guard{};
  bool enabled=false, healthy=false;
  uint32_t since=0;
  const char *reason="reset_required";
 public:
  Programmer flash;
  bool active() const { return mode!=app; }
  bool bootloader() const { return enabled; }
  bool locked() const { return guard.mode==2; }
  const char *status() const {
    if (mode==app) return "application";
    if (mode==interrupted) return reason;
    if (mode==rom) return flash.status();
    return enabled ? "entering" : "restarting";
  }
  std::string label() const {
    if (mode==rom && flash.state==Programmer::ready) return "Bootloader ready";
    if (mode==rom && flash.state==Programmer::verified) return "Firmware verified";
    if (mode==interrupted || mode==rom) return std::string("MCU - ")+status();
    return enabled ? "Entering bootloader" : "Restarting MCU";
  }
  template<class HW> void setup(Controller &m, HW &pins) {
    guard=pins.load();
    enabled=guard.mode!=0;
    healthy=pins.setup(enabled);
    if (enabled || !healthy) {
      m.suspend(); mode=interrupted;
      reason=healthy ? "reset_required" : "gpio_error";
    }
  }
 private:
  template<class HW> bool persist(HW &pins, unsigned value) {
    Guard g{}; g.mode=value;
    if (value==2) {
      if (flash.target.size()!=64 || flash.tail.size()!=64) return false;
      std::memcpy(g.target,flash.target.c_str(),65);
      std::memcpy(g.tail,flash.tail.c_str(),65);
    }
    if (!pins.save(g)) return false;
    guard=g;
    return true;
  }
  template<class HW> void stop_transition(HW &pins, const char *error) {
    pins.reset(false);
    reason=error; mode=interrupted;
  }
 public:
  template<class HW>
  bool change(Controller &m, HW &pins, bool to_rom, uint32_t now, bool force=false) {
    if (!force && to_rom==enabled) return true;
    if (mode==select_boot || mode==holding || mode==settling || flash.busy())
      return deny(m,"MCU busy, reset blocked");
    if (locked() && !to_rom) return deny(m,"Recovery required before normal boot");
    if (!healthy) return deny(m,"Check BOOT and RESET wiring");
    if (mode==app && !m.can_reset()) return deny(m,"Disable motion and wait first");
    if (to_rom && !enabled && !persist(pins,1)) return deny(m,"Cannot save boot mode");
    m.suspend();
    flash.clear();
    enabled=to_rom; mode=select_boot; since=now;
    m.last_result=to_rom ? "Bootloader requested" : "MCU reset requested";
    if (!pins.select(enabled)) { stop_transition(pins,"boot_pin"); return false; }
    return true;
  }
  template<class Bus> const char *request(Bus *bus,uint32_t now,int ticket,
                             const std::string &op,int pos,const std::string &data) {
    if (mode!=rom || op=="status") return status();
    if (locked() && op=="begin" &&
        (data.size()!=192 || data.compare(128,64,guard.target) || data.compare(64,64,guard.tail)))
      return "recovery_image_required";
    return flash.request(bus,now,ticket,op,pos,data);
  }
  template<class Bus, class HW> void poll(Controller &m, Bus *bus, HW &pins, uint32_t now) {
    const uint32_t elapsed=now-since;
    switch (mode) {
      case app: case interrupted: return;
      case select_boot:
        if (elapsed < 500) return;
        if (!pins.levels(enabled,false) || !pins.reset(true)) return stop_transition(pins,"check_wiring");
        mode=holding; since=now; return;
      case holding:
        if (elapsed < 500) return;
        if (!pins.levels(enabled,true) || !pins.parity(bus,enabled))
          return stop_transition(pins,"reset_or_uart");
        if (!pins.reset(false)) return stop_transition(pins,"reset_pin");
        mode=settling; since=now; return;
      case settling: {
        // Drain the old session and reset noise without any MTIO traffic.
        uint8_t bytes[64];
        const int n=bus->available();
        if (n<0 || (n && !bus->read_array(bytes,n>64 ? 64:n))) return stop_transition(pins,"uart");
        if (elapsed<2000) return;
        if (!pins.levels(enabled,false) || n) return stop_transition(pins,"check_wiring");
        if (enabled) {
          mode=rom; flash.start(bus,now);
        } else {
          if (guard.mode && !persist(pins,0)) return stop_transition(pins,"storage_error");
          mode=app; m.resume(now);
        }
        return;
      }
      case rom:
        flash.poll(bus,now);
        if (flash.state==Programmer::prepared) {
          if (!locked() && !persist(pins,2)) return flash.fail("storage_error");
          flash.authorize(bus,now);
        }
        if (locked() && (flash.state==Programmer::ready || flash.state==Programmer::verified)) {
          // A fresh scan after an ESP restart can also prove completion.
          if (flash.current==guard.target && flash.tail==guard.tail) {
            if (!persist(pins,1)) return flash.fail("storage_error");
            flash.state=Programmer::verified;
          }
        }
        return;
    }
  }
 private:
  bool deny(Controller &m, const char *text) { m.last_result=text; return false; }
};
inline BootControl boot;
}  // namespace mastertronic::service
