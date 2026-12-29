#pragma once
#include "mastertronic_pi.h"
#ifdef ESP_PLATFORM
#include "esphome/core/preferences.h"
#endif

namespace mastertronic {
inline bool identifier(const std::string &key,size_t max_length=32) {
  return !key.empty() && key.size()<=max_length && key.front()>='a' && key.front()<='z' &&
    key.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789")==std::string::npos;
}
inline bool reagent_id(const std::string &key) { return identifier(key,12); }

// One NVS record includes the outstanding withdrawal. Never restore a motor
// command or infer that an interrupted draw used exactly the requested amount.
struct Vial {
  char key[13]{};
  uint16_t ul=0;
};
struct Inventory {
  std::array<Vial,12> vials{};
  unsigned pending=0;  // 1-based vial requiring inspection, 0 when confirmed
  unsigned find(const std::string &key) const {
    for (unsigned i=0;i<vials.size();++i)
      if (!key.empty() && key==vials[i].key) return i+1;
    return 0;
  }
  std::string summary() const {
    std::string out;
    for (unsigned i=0;i<vials.size();++i) {
      if (i) out+=",";
      out+=vials[i].key;
      out+="="+std::to_string(vials[i].ul);
      if (i+1==pending) out+="!";
    }
    return out;
  }
};

class VialStore {
  Inventory data{};
#ifdef ESP_PLATFORM
  esphome::ESPPreferenceObject prefs;
#endif
  bool commit(const Inventory &next) {
#ifdef ESP_PLATFORM
    if (!prefs.save(&next) || !esphome::global_preferences->sync()) return false;
#endif
    data=next;
    return true;
  }
 public:
  void setup() {
#ifdef ESP_PLATFORM
    prefs=esphome::global_preferences->make_preference<Inventory>(0x4d545631u);
    Inventory saved{};
    if (!prefs.load(&saved) || saved.pending>12) return;
    for (unsigned i=0;i<12;++i) {
      const auto &v=saved.vials[i];
      if (v.key[12] || v.ul>20000 || (!v.key[0] && v.ul) ||
          (v.key[0] && (!reagent_id(v.key) || saved.find(v.key)!=i+1))) return;
    }
    data=saved;
#endif
  }
  const Inventory &get() const { return data; }
  bool set(Controller &m,int slot,const std::string &key,float ml) {
    auto reject=[&](const char *why){ m.last_result=why; return false; };
    if (!m.idle() || m.armed || (m.inputs&MT_WET)) return reject("Disable motion before editing vials");
    if (slot<1 || slot>12 || !(ml>=0 && ml<=20) || (key.empty() && ml!=0))
      return reject("Use vial 1-12 and 0-20 mL");
    if (!key.empty() && !reagent_id(key)) return reject("Use a short lowercase reagent ID");
    const unsigned assigned=data.find(key);
    if (assigned && assigned!=unsigned(slot)) return reject("Reagent already assigned to another vial");
    Inventory next=data;
    auto &v=next.vials[slot-1];
    v={};
    std::memcpy(v.key,key.data(),key.size());
    v.ul=uint16_t(ml*1000.f+0.5f);
    if (next.pending==unsigned(slot)) next.pending=0;
    if (!commit(next)) return reject("Could not save vial");
    m.last_result="Vial "+std::to_string(slot)+(key.empty() ? " cleared" : " saved");
    return true;
  }
  bool reserve(unsigned slot,unsigned ul) {
    if (!slot || slot>12 || data.pending || !ul || data.vials[slot-1].ul<ul) return false;
    Inventory next=data;
    next.vials[slot-1].ul-=ul;
    next.pending=slot;
    return commit(next);
  }
  // Only for a refusal in the MOVE reply before the motor started.
  bool release_unstarted(unsigned slot,unsigned ul) {
    if (!slot || slot>12 || data.pending!=slot || !ul || ul>20000u-data.vials[slot-1].ul)
      return false;
    Inventory next=data;
    next.vials[slot-1].ul+=ul;
    next.pending=0;
    return commit(next);
  }
  bool confirm() {
    Inventory next=data;
    next.pending=0;
    return commit(next);
  }
  // Only for the measured return of a confirmed withdrawal, after the
  // mainboard has stopped. A lost acknowledgement cannot create stock.
  bool credit_return(unsigned slot,const std::string &key,unsigned ul) {
    if (!slot || data.pending || data.find(key)!=slot || !ul ||
        ul>20000u-data.vials[slot-1].ul) return false;
    Inventory next=data;
    next.vials[slot-1].ul+=ul;
    return commit(next);
  }
};
inline VialStore vial_store;
}  // namespace mastertronic
