#pragma once
#include "mastertronic_pi_selftest.h"
#include <array>
#include <cmath>
#include <cstring>

namespace mastertronic {

inline std::string hex_byte(unsigned value) {
  char text[8];
  std::snprintf(text,sizeof(text),"0x%02X",value&255u);
  return text;
}

inline const char *result_name(unsigned code) {
  const char *names[]={"OK","Rejected","Busy","Invalid session","Invalid parameter","I/O error"};
  return code<=MT_IO_ERR ? names[code] : "Unknown result";
}

inline const char *command_name(unsigned op) {
  const char *names[]={"None","HELLO","STATUS","ARM","CLEAR","START","STOP","KILL",
                       "LIGHT_READ","LINE","DISARM","PUMPS","MOVE"};
  return op<=MT_MOVE ? names[op] : "Unknown command";
}

inline const char *move_result(unsigned code) {
  const char *names[]={"Moving","Reached","Cancelled","Marker not found","No travel",
    "Other contact changed","Move Y home first","Check factory offsets","Check syringe ADC",
    "Stopped short or overshot","Move timed out","Select X station first","Select carousel vial first"};
  return code<=MT_SELECT_VIAL ? names[code] : "Unknown move result";
}

inline std::string fault_text(unsigned fault) {
  if (!fault) return "None";
  std::string s;
  auto add=[&](const char *name) { if (!s.empty()) s+=", "; s+=name; };
  if (fault&MT_LEAK) add("Leak");
  if (fault&MT_LOST) add("Heartbeat lost");
  if (fault&MT_CORRUPT) add("UART corruption");
  if (fault&MT_TIMEOUT) add("Stepper timeout");
  if (fault&MT_LIMIT) add("Axis protection");
  if (fault&~(MT_LEAK|MT_LOST|MT_CORRUPT|MT_TIMEOUT|MT_LIMIT)) add("Unknown fault");
  return s;
}

inline std::string output_list(unsigned bits) {
  std::string s;
  for (unsigned i=0;i<MT_COUNT;++i) if (bits&MT_BIT(i)) {
    if (!s.empty()) s+=", ";
    s+=output_name(i);
  }
  return s.empty() ? "Off" : s;
}

// ESPHome persists one fixed-width array. Never store motion permission or position.
using References=std::array<uint32_t,16>;
// Independent ESPHome preference. Zero selects the page 63 factory offset.
using Depths=std::array<uint32_t,3>;
inline const char *station_name(unsigned station) {
  const char *names[]={"Unknown","Vial","Rinse","Chamber"};
  return names[station<=3 ? station : 0];
}
enum Reference { ZERO_ADC, KNOWN_ADC, MICROLITERS, OPT_SENSOR, DARK, RED, GREEN, BLUE,
                 X_HOME, Y_RAISED, TRAY_HOME, VIAL, RINSE, CHAMBER, REF_END };
static_assert(REF_END<=References{}.size(),"Reference storage is full");

inline bool valid_adc(unsigned adc) { return adc>=32 && adc<=4063; }
constexpr unsigned adc_jitter=5;
inline bool near_adc(unsigned adc,unsigned mark,unsigned margin=adc_jitter) {
  return valid_adc(adc) && valid_adc(mark) && std::abs(int(adc)-int(mark))<=int(margin);
}

inline bool set_syringe_reference(References &ref,unsigned position,float ml) {
  if (!valid_adc(ref[ZERO_ADC]) || !valid_adc(position) || !(ml>=0.01f && ml<=0.8f) ||
      position<ref[ZERO_ADC]+20) return false;
  ref[KNOWN_ADC]=position;
  ref[MICROLITERS]=unsigned(ml*1000.f+0.5f);
  return true;
}

inline float syringe_ml(const References &ref,unsigned adc) {
  const unsigned a=ref[ZERO_ADC], b=ref[KNOWN_ADC], v=ref[MICROLITERS];
  // Volume uses the entire 12-bit reading. A missing conversion is not zero.
  if (!valid_adc(a) || adc>4095) return NAN;
  if (adc<=a) return 0.f;
  if (!valid_adc(b) || b<a+20 || !v || v>800) return NAN;
  return (adc-a)*float(v)/(1000.f*(b-a));
}

// A contact pattern is an observation, never proof of an absolute position.
inline std::string reference_text(const References &ref, unsigned inputs, bool matches_only) {
  const char *names[]={"X home","Y raised","Tray home","Vial","Rinse","Chamber"};
  std::string out;
  for (unsigned i=X_HOME;i<REF_END;++i) {
    if (!ref[i]) continue;
    const unsigned mask=i==X_HOME ? MT_X_SW : i==Y_RAISED ? MT_Y_SW :
                        i==TRAY_HOME ? (MT_HOME|MT_INDEX) : MT_CONTACTS;
    if (matches_only && ((ref[i]^inputs)&mask)) continue;
    if (!out.empty()) out+=", ";
    out+=names[i-X_HOME];
    if (!matches_only) out+=" "+hex_byte(ref[i]&mask);
  }
  return out.empty() ? "None" : out;
}

struct Optics {
  unsigned sensor=0, valid=0;
  std::string recovery;
  bool available=false, complete=false;
  uint16_t count[4]{};
  void clear() { *this={}; }
  void invalidate(unsigned channel) {
    valid&=~MT_BIT(channel);
    complete=false;
  }
  bool store(unsigned channel,uint32_t raw,bool scanning) {
    const unsigned signature=raw>>16;
    if (!(signature&255u) || !(signature>>8) || (scanning && channel && signature!=sensor)) return false;
    if (sensor!=signature) clear();
    sensor=signature;
    available=true;
    count[channel]=uint16_t(raw);
    valid|=MT_BIT(channel);
    complete=scanning && channel==3 && valid==15;
    return true;
  }
  std::string summary() const {
    if (!complete) return "No complete scan";
    return "D "+std::to_string(count[0])+" R "+std::to_string(count[1])+
           " G "+std::to_string(count[2])+" B "+std::to_string(count[3]);
  }
  bool save(References &ref) const {
    if (!complete || !sensor) return false;
    for (unsigned i=1;i<=3;++i)
      if (count[i]<=count[0] || count[i]==65535) return false;
    ref[OPT_SENSOR]=sensor;
    for (unsigned i=0;i<=3;++i) ref[DARK+i]=count[i];
    return true;
  }
  float relative(const References &ref,unsigned i) const {
    if (!complete || i<1 || i>3 || sensor!=ref[OPT_SENSOR] ||
        ref[DARK+i]<=ref[DARK] || count[i]==65535) return NAN;
    return 100.f*(int(count[i])-int(count[0]))/(ref[DARK+i]-ref[DARK]);
  }
};

// LINE accepts one 16-byte printable ASCII row. Remember each confirmed row
// separately so a status refresh never floods UART or repeats a failed write.
struct Display {
  bool enabled=false, manual=false, failed=false;
  std::string wanted[2], sent[2];

  static bool valid(const std::string &text) {
    if (text.size()>16) return false;
    for (unsigned char c:text) if (c<32 || c>126) return false;
    return true;
  }
  void set(std::string top,std::string bottom) {
    top.resize(16,' '); bottom.resize(16,' ');
    wanted[0]=top; wanted[1]=bottom;
  }
  void reset() { sent[0].clear(); sent[1].clear(); failed=false; }
  void status(std::string top,std::string bottom) {
    if (enabled && !manual) set(top,bottom);
  }
  void show_rgb(const Optics &o) {
    status("D"+std::to_string(o.count[0])+" R"+std::to_string(o.count[1]),
           "G"+std::to_string(o.count[2])+" B"+std::to_string(o.count[3]));
  }
  static MtFrame row(unsigned i,const std::string &text) {
    MtFrame q{};
    q.op=MT_LINE; q.channel=i;
    auto *p=reinterpret_cast<uint8_t*>(&q)+offsetof(MtFrame,a);
    std::memset(p,' ',16);
    std::memcpy(p,text.data(),text.size()>16 ? 16 : text.size());
    return q;
  }
  bool prepare(MtFrame &q) const {
    if (!enabled || failed) return false;
    for (unsigned i=0;i<2;++i) if (!wanted[i].empty() && wanted[i]!=sent[i]) {
      q=row(i,wanted[i]);
      return true;
    }
    return false;
  }
  void confirm(const MtFrame &q,bool ok) {
    if (!ok) { failed=true; return; }
    sent[q.channel].assign(reinterpret_cast<const char*>(&q)+offsetof(MtFrame,a),16);
  }
};

}  // namespace mastertronic
