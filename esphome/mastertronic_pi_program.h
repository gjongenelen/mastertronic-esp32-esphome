#pragma once
#include "mastertronic_pi.h"
#include <ArduinoJson.h>

namespace mastertronic {
// ArduinoJson stops after the first complete array. Reject any trailing command.
struct ProgramInput {
  const std::string &text;
  size_t pos=0;
  int read() { return pos<text.size() ? static_cast<unsigned char>(text[pos++]) : -1; }
  size_t readBytes(char *dst,size_t n) {
    size_t i=0;
    while (i<n && pos<text.size()) dst[i++]=text[pos++];
    return i;
  }
};

// JSON is confined to the ESP. Decode the entire plan before submitting anything.
inline bool parse_program(const std::string &text, uint32_t default_hz, Phase *steps, unsigned &n) {
  n=0;
  if (text.empty() || text.size()>8192) return false;
  JsonDocument doc;
  ProgramInput input{text};
  if (deserializeJson(doc,input,DeserializationOption::NestingLimit(4)) ||
      text.find_first_not_of(" \t\r\n",input.pos)!=std::string::npos ||
      !doc.is<JsonArrayConst>()) return false;
  for (JsonVariantConst item:doc.as<JsonArrayConst>()) {
    if (!item.is<JsonObjectConst>() || n>=Controller::max_phases) return false;
    Phase &step=steps[n++];
    step={};
    for (auto entry:item.as<JsonObjectConst>()) {
      const std::string name=entry.key().c_str();
      const auto val=entry.value();
      if (name=="wait_ms") {
        if (!val.is<uint32_t>() || !val.as<uint32_t>()) return false;
        step.wait_ms=val.as<uint32_t>();
        continue;
      }
      const unsigned ch=channel(name);
      if (ch>MT_C || !val.is<JsonObjectConst>()) return false;
      auto &d=step.pump[ch];
      d.value=1;
      if (ch==MT_STEP) d.hz=default_hz;
      for (auto field:val.as<JsonObjectConst>()) {
        const std::string key=field.key().c_str();
        auto v=field.value();
        if (key=="reverse" && v.is<bool>()) d.value=v.as<bool>() ? 2 : 1;
        else if (!v.is<uint32_t>()) return false;
        else if (key=="duration_ms") d.duration_ms=v.as<uint32_t>();
        else if (ch==MT_STEP && key=="hz") d.hz=v.as<uint32_t>();
        else if (ch==MT_STEP && key=="pulses" && v.as<uint32_t>()) d.pulses=v.as<uint32_t>();
        else return false;
      }
    }
    MtFrame check{};
    if (!step.encode(check)) return false;
  }
  return n!=0;
}

inline bool run_program(Controller &client,const std::string &text,uint32_t default_hz,uint32_t now) {
  // Avoid a multi-kilobyte array on the ESPHome loop stack.
  static Phase parsed[Controller::max_phases];
  unsigned n;
  if (!parse_program(text,default_hz,parsed,n)) {
    client.message="Invalid pump sequence";
    client.last_result=client.message;
    return false;
  }
  return client.program(parsed,n,now);
}
}  // namespace mastertronic
