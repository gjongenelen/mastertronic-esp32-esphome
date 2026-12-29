#pragma once
#include "mastertronic_pi_wire.h"
#include <cstdio>
#include <string>

namespace mastertronic {
inline const char *output_name(unsigned ch) {
  static const char *names[]={"Sample pump","Pump A","Pump B","Pump C","Mixer","LED",
                              "X","Y","Carousel","Syringe"};
  return ch<MT_COUNT ? names[ch] : "?";
}

inline const char *axis_reason(unsigned reason) {
  static const char *names[]={"running","time limit","own sensor changed",
    "other axis sensor changed","ADC out of range","Unexpected syringe movement",
    "no feedback for 100 ms","stopped"};
  return names[reason&7];
}

// No autonomous next step. A test stores observations until the next test or reboot.
class SelfTest {
 public:
  enum State { idle, ready, requested, moving, inspect, complete, aborted };
  static constexpr unsigned channels[]={MT_STEP,MT_A,MT_B,MT_C,MT_MIX,MT_Y,MT_X,MT_TRAY,MT_SYR};
  static constexpr unsigned count=sizeof(channels)/sizeof(channels[0]);
  State state=idle;
  unsigned index=0, verified=0, skipped=0;
  bool active() const { return state>=ready && state<=inspect; }
  unsigned current() const { return index<count ? channels[index] : MT_COUNT; }
  void start() { index=verified=skipped=0; state=ready; }
  void cancel() { if (active()) state=aborted; }
  void advance(bool seen) {
    if (seen) ++verified;
    else ++skipped;
    state=++index==count ? complete : ready;
  }
  std::string status() const {
    if (state==idle) return "Not started";
    char line[180];
    if (state==complete) {
      std::snprintf(line,sizeof(line),"Done, %u confirmed, %u skipped",verified,skipped);
      return line;
    }
    const char *hint="Run step";
    if (state==aborted) hint="Aborted, inspect last movement";
    else if (state==inspect) hint="Confirm movement or abort";
    else if (state==requested || state==moving) hint="Wait for stop";
    else if (current()>=MT_X) hint="Check clearance, select direction 1 or 2";
    std::snprintf(line,sizeof(line),"%u/%u %s - %s",index+1,count,output_name(current()),hint);
    return line;
  }
};

// Capture actual MCU guard sample where available, separate from slower HA updates.
struct Movement {
  uint32_t version=0, report=0, before=0, after=0, adc0=0, adc1=0, elapsed=0, pulses=0, fault=0;
  unsigned ch=MT_COUNT, value=0, limit=0;
  const char *outcome=nullptr;
  bool busy=false, interrupted=false;
  void begin(const MtFrame &q, const MtFrame &r, unsigned inputs, unsigned adc) {
    outcome=nullptr;
    ch=q.channel; value=q.b; limit=q.a; busy=true; interrupted=false;
    report=0; before=after=inputs; adc0=adc1=adc; elapsed=pulses=fault=0;
    if (ch>=MT_X && (r.d&MT_AXIS_CAP)) adc0=adc1=r.d&8191u;
    ++version;
  }
  void end(uint32_t info, unsigned ms, unsigned pins, unsigned adc, unsigned n, unsigned errors) {
    busy=false; after=pins; adc1=adc; elapsed=ms; pulses=n; fault=errors;
    if (ch>=MT_X && (info&MT_AXIS_CAP) && ((info>>26)&3)==ch-MT_X && ((info>>28)&7)) {
      report=info; elapsed=(info>>17)&511; adc1=info&8191u;
    }
    ++version;
  }
  std::string text() const {
    if (ch==MT_COUNT) return "No movement recorded";
    const unsigned changed=report ? (report>>12)&MT_CONTACTS : (before^after)&MT_CONTACTS;
    char line[210];
    const char *why=interrupted ? "stop unconfirmed" : busy ? "running" : outcome ? outcome : report ? axis_reason(report>>28) :
                    fault ? "fault" : "output off";
    std::snprintf(line,sizeof(line),
      "%s setting %u - %s, max %u ms, %s %u ms, IN %02x->%02x delta=%02x%s, ADC %u->%u, pulses=%u fault=%02x",
      output_name(ch),value,why,limit,report ? "stopped after" : "status after",unsigned(elapsed),
      unsigned(before),unsigned(after),changed,(changed&MT_Y_SW) ? " PB13" : "",
      unsigned(adc0),unsigned(adc1),ch==MT_STEP ? unsigned(pulses) : 0u,unsigned(fault));
    return line;
  }
};
}  // namespace mastertronic
