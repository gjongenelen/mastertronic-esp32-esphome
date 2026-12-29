#pragma once
#include "mastertronic_pi_wire.h"
#include "mastertronic_pi_light.h"
#include "mastertronic_pi_feedback.h"
#include <cstring>
#include <string>

namespace mastertronic {

inline unsigned channel(const std::string &name) {
  const char *names[]={"sample","a","b","c","mixer","led","x","y","tray","syringe"};
  for (unsigned i=0;i<MT_COUNT;i++) if (name==names[i]) return i;
  return MT_COUNT;
}

// A step is one simultaneous set of finite drives, or one local delay.
// Keep the full set of durations until validation, before narrowing on the wire.
struct Phase {
  MtDrive pump[4]{};
  uint32_t wait_ms=0;

  bool encode(MtFrame &q) const {
    q={}; q.op=MT_PUMPS;
    for (unsigned i=0;i<4;i++) {
      const auto &v=pump[i];
      if (!v.duration_ms && !v.value && !v.hz && !v.pulses) continue;
      if (!mt_valid_drive(i,v)) return false;
      q.channel|=MT_BIT(i);
      if (v.value==2) q.channel|=MT_BIT(i+4);
    }
    if (wait_ms) return wait_ms<=MT_MAX_MS && !q.channel;
    q.a=pump[0].duration_ms|(pump[0].hz<<16);
    q.b=pump[1].duration_ms;
    q.c=pump[2].duration_ms;
    q.d=pump[3].duration_ms;
    q.e=pump[0].pulses;
    return q.channel!=0;
  }
};

class Controller {
 public:
  enum class StrokeMode { Manual, Draw, Push, Titrate };
  static constexpr unsigned max_phases=32;
  bool online=false, armed=false, light_valid=false;
  // A recipe owns all command slots, including the gaps between operations.
  bool recipe_busy=false;
  unsigned move_code=MT_CANCELLED;
  uint32_t mask=0,fault=0,inputs=0,adc=0,pulses=0,uptime=0,light=0,result=0;
  const char *message="Waiting for mainboard";
  std::string last_result="No command yet";
  Optics optics;
  Display lcd;
  SelfTest test;
  Movement movement;
  bool long_jog=false;
  unsigned program_step() const { return length ? index+1 : 0; }
  unsigned active_color() const { return online && (mask&MT_BIT(MT_LED)) ? color : 0; }
  bool scanning() const { return scan!=0; }
  bool stopped() const { return emergency; }
  bool finishing_jog() const { return manual.stage!=ManualJog::running; }
  bool native_jogs() const { return online && jog_cap; }
  bool supports_targets() const { return online && move_cap; }
  bool supports_drain() const { return supports_targets() && drain_cap; }
  bool supports_rinse() const { return supports_drain() && rinse_cap; }
  bool supports_recipe_strokes() const { return supports_rinse() && recipe_cap; }
  bool empty_stroke_done() const { return emptied; }
  bool recipe_position_available() const {
    return valid_adc(adc) && (supports_recipe_strokes() || adc_stable);
  }
  bool syringe_start_refused() const { return refused_before_drive; }
  bool syringe_paused() const { return paused_after_drive; }
  bool syringe_at_target() const {
    return move_axis==MT_SYR && recipe_position_available() && near_adc(adc,move_target,15);
  }
  bool y_raised() const { return online && !(inputs&MT_Y_SW) && !(needle&MT_Y_LOCK); }
  bool y_down() const { return online && (inputs&MT_Y_SW) && (needle&MT_DOWN_REACHED); }
  unsigned station_id() const { return (needle>>MT_STATION_SHIFT)&3u; }
  bool depth_supported() const { return online && (needle&MT_DEPTH_CAP); }
  bool vial_indexed() const { return needle&MT_INDEXED; }
  unsigned y_depth() const { return depth_supported() ? depth : MT_DEPTH_UNKNOWN; }
  const char *down_blocker() const {
    if (!(needle&MT_DOWN_CAP)) return "Y down needs mainboard update";
    if (!y_raised()) return move_result(MT_RAISE_Y);
    const unsigned station=station_id();
    if (!station) return move_result(MT_SELECT_STATION);
    if (station==1 && !(needle&MT_INDEXED)) return move_result(MT_SELECT_VIAL);
    return nullptr;
  }
  const char *down_status() const {
    if (y_down()) return "Reached";
    if (const char *why=down_blocker()) return why;
    return station_name(station_id());
  }
  std::string destination() const { return moving ? destination_name : ""; }
  bool idle() const { return free_slot() && !test.active() && !fault; }
  std::string outputs() const {
    if (!online) return "Unknown";
    if (active_color()) return colors[color];
    return output_list(mask);
  }
  std::string progress() const {
    if (!online) return "Offline";
    if (scan) return std::string("RGB ")+std::to_string(scan)+"/4 "+colors[scan-1];
    if (length) return "Pump step "+std::to_string(index+1)+"/"+std::to_string(length);
    if (test.active()) return test.status();
    return outputs();
  }
  std::string calibration_run() const {
    // Keep the existing entity and single-run format for older cards.
    std::string runs;
    for (unsigned ch=MT_STEP;ch<=MT_C;++ch) {
      if (!calibration_units[ch]) continue;
      if (!runs.empty()) runs+=" | ";
      runs+=std::string(output_name(ch))+" "+std::to_string(calibration_units[ch])+
            (ch==MT_STEP ? " pulses" : " ms");
    }
    return runs.empty() ? "No completed single run" : runs;
  }

 private:
  // One UART request at a time. Different pump starts may arrive in the same HA loop.
  MtFrame pending{}, next{}, starts[4]{};
  unsigned queued=0, stops=0;
  MtRx rx{};
  uint32_t sid=0, seq=0, sent=0, last=0;
  uint32_t began[MT_COUNT]{}, duration[MT_COUNT]{}, target=0;
  bool kill=false, emergency=false, measuring=false, automatic_line=false, optical_error=false;
  bool maintenance=false;
  bool led_sample_shown=false;
  uint32_t exposure_ms=700;
  uint32_t reconnect_at=0, scan_since=0;
  unsigned color=0, scan=0;
  // One bit per in-flight manual delivery. A group can finish in any order.
  unsigned calibration_candidates=0;
  std::array<unsigned,4> calibration_units{};
  static constexpr const char *colors[]={"Dark","Red LED","Green LED","Blue LED"};
  Phase phases[max_phases]{};
  unsigned length=0,index=0;
  bool coupled_pumps=false;
  uint32_t wait_since=0;
  bool syringe_feedback=false, adc_stable=false, jog_cap=false;

  bool move_cap=false, drain_cap=false, rinse_cap=false, recipe_cap=false, titrate_cap=false, moving=false;
  unsigned needle=0,depth=MT_DEPTH_UNKNOWN;
  unsigned move_axis=0, move_target=0;
  uint32_t move_start=0;
  std::string destination_name;

  // An empty stroke is a mechanical operation. Keep its completion separate
  // from the measured position and the original MCU result.
  bool emptying=false,emptied=false,refused_before_drive=false,paused_after_drive=false;

  // Only the current manual jog or operator-selected test step can finish
  // at a marker. Never recover a stop left over from an earlier session.
  struct ManualJog {
    enum Stage { running, settling, clearing, restoring } stage=running;
    unsigned axis=MT_COUNT, zero=0, stable_adc=0;
    uint32_t since=0;
    bool stopping_at_zero=false, rejected_start=false;
    const char *note=nullptr;
  } manual;

  static unsigned selected(const MtFrame &q) {
    if (q.op==MT_PUMPS) return q.channel & MT_PUMP_MASK;
    if (q.op==MT_MOVE && q.channel==MT_SYR && q.d)
      return MT_BIT(MT_SYR)|MT_BIT(MT_B)|(q.e ? MT_BIT(MT_C) : 0u);
    return q.op==MT_START || q.op==MT_MOVE ? MT_BIT(q.channel) : 0;
  }
  void begin_deliveries(const MtFrame &q) {
    const unsigned pumps=selected(q)&MT_PUMP_MASK;
    if (!pumps) return;
    // Supersede only transmitted channels. A stop before the ACK can then
    // cancel its own candidate without affecting the rest of the group.
    calibration_candidates&=~pumps;
    for (unsigned ch=MT_STEP;ch<=MT_C;++ch)
      if (pumps&MT_BIT(ch)) calibration_units[ch]=0;
    if (length || recipe_busy || test.active()) return;
    if (q.op==MT_PUMPS) calibration_candidates|=pumps&~(q.channel>>4);
    else if (q.op==MT_START && q.b==1) calibration_candidates|=pumps;
  }
  unsigned occupied() const {
    unsigned bits=mask|selected(pending)|stops;
    for (unsigned i=0;i<queued;i++) bits|=selected(starts[i]);
    return bits;
  }
  bool background() const {
    return !pending.op || pending.op==MT_STATUS || (pending.op==MT_LINE && automatic_line);
  }
  bool free_slot() const {
    return online && !recipe_busy && !kill && !finishing_jog() && !next.op && background() && !occupied() && !length && !scan && !measuring;
  }
  bool reject(const char *msg) { message=msg; last_result=msg; return false; }
  bool submit(const MtFrame &q,bool test_step=false) {
    if (recipe_busy) return reject("Recipe running");
    if (scan || measuring) return reject("Optical measurement in progress");
    if (test.active()!=test_step) return reject("Self-test active");
    if (!online || !armed || fault || kill) return reject("Motion disabled or fault present");
    if (finishing_jog() || length || next.op || (!background() && !selected(pending) &&
        pending.op!=MT_STOP)) return reject("Controller busy");
    const unsigned bits=selected(q), busy=occupied();
    if ((bits&(MT_BIT(MT_X)|MT_BIT(MT_TRAY))) && !y_raised())
      return reject(move_result(MT_RAISE_Y));
    if (!bits || queued>=4 || (busy&bits) || (busy && ((busy|bits)&~MT_PUMP_MASK)))
      return reject("Channel busy");
    starts[queued++]=q;
    message="Start requested";
    return true;
  }
  bool request_drive(unsigned ch,uint32_t value,uint32_t duration_ms,uint32_t hz,
                     uint32_t count,bool test_step) {
    MtDrive v{duration_ms,value,count,hz};
    if (!mt_valid_drive(ch,v)) return reject("Invalid drive parameters");
    if (ch>=MT_X && duration_ms>100 && !long_jog)
      return reject("MCU update required for jogs over 100 ms");
    MtFrame q{};
    q.op=MT_START; q.channel=ch; q.a=duration_ms; q.b=value; q.c=count; q.d=hz;
    return submit(q,test_step);
  }
  void discard() {
    recipe_busy=false;
    moving=false;
    emptying=emptied=refused_before_drive=paused_after_drive=false;
    manual={};
    test.cancel();
    next={}; queued=stops=length=index=0;
    measuring=false; scan=0;
    calibration_candidates=0;
  }
  void fail(const char *msg) {
    message=msg; last_result=msg;
    kill=true;
    pending={}; rx={};
    discard();
    calibration_units.fill(0);
    online=armed=false;
    light_valid=false; optics.clear();
    if (movement.busy) { movement.busy=false; movement.interrupted=true; ++movement.version; }
  }
  void phase_begin(uint32_t now) {
    wait_since=now;
    if (phases[index].wait_ms) {
      message="Waiting";
      lcd.status("Step "+std::to_string(index+1)+"/"+std::to_string(length),
                 "Wait "+std::to_string(phases[index].wait_ms)+" ms");
      return;
    }
    phases[index].encode(starts[0]);
    queued=1;
    message="Starting pump step";
  }
  void record_primed_dose() {
    // Phase zero is simultaneous intake and waste. Only count the following
    // isolated dose once all its pulse targets or time limits were confirmed.
    if (!coupled_pumps || length<2) return;
    const unsigned ch=phases[1].pump[MT_STEP].duration_ms ? MT_STEP : MT_A;
    unsigned units=0;
    for (unsigned i=1;i<length;++i) {
      const auto &drive=phases[i].pump[ch];
      if (drive.value!=1 || !drive.duration_ms || (ch==MT_STEP && !drive.pulses)) return;
      for (unsigned j=0;j<=MT_C;++j)
        if (j!=ch && phases[i].pump[j].duration_ms) return;
      units+=ch==MT_STEP ? drive.pulses : drive.duration_ms;
    }
    calibration_units[ch]=units;
  }
  void phase_advance(uint32_t now) {
    if (++index<length) phase_begin(now);
    else {
      record_primed_dose();
      length=index=0; message="Pump sequence complete";
      lcd.status("Sequence done","Outputs off");
    }
  }
  void next_color() {
    // This transition runs only after a validated dark reading or LED shutoff.
    ++scan;
    measuring=true;
    MtFrame led{};
    led.op=MT_START; led.channel=MT_LED; led.a=1500; led.b=scan-1;
    starts[0]=led; queued=1;
  }
  void show_start(const MtFrame &q) {
    if (q.op==MT_MOVE) { lcd.status("Moving to",destination_name); return; }
    const unsigned bits=selected(q);
    std::string line=q.op==MT_PUMPS ? "Pumps "+hex_byte(bits) :
                     q.channel==MT_LED ? colors[q.b] : output_name(q.channel);
    if (scan) lcd.status("RGB "+std::to_string(scan)+"/4",line);
    else if (length) lcd.status("Step "+std::to_string(index+1)+"/"+std::to_string(length),line);
    else lcd.status(line,q.op==MT_PUMPS ? "Group start" : std::to_string(q.a)+" ms max");
  }
  bool approaching_zero() const {
    return manual.zero && mask==MT_BIT(MT_SYR) && movement.busy && movement.value==1;
  }
  static unsigned axis_contacts(unsigned ch) {
    switch (ch) {
      case MT_X: return MT_X_SW;
      case MT_Y: return MT_Y_SW;
      case MT_TRAY: return MT_INDEX | MT_HOME;
      default: return 0;
    }
  }
  // Only for older boards that require a CLEAR after a stopped jog.
  bool syringe_position_confirmed() const {
    if (!adc_stable || !near_adc(adc,manual.stable_adc)) return false;
    if (((movement.report>>28)&7)==MT_AXIS_ADC_RANGE) return true;
    // A rebound may trip the direction check before the plunger settles.
    // Require net travel in the commanded direction, or a confirmed empty mark.
    if (movement.value==1)
      return near_adc(adc,manual.zero) ||
             (adc>=manual.zero && adc+adc_jitter<movement.adc0);
    return adc>movement.adc0+adc_jitter && adc>=manual.zero;
  }
  void finish_marker() {
    movement.outcome=manual.note;
    ++movement.version;
    last_result=message=manual.note;
    if (test.state==SelfTest::moving)
      test.state=manual.rejected_start ? SelfTest::ready : SelfTest::inspect;
    lcd.status("Mastertronic",message);
    manual={};
  }
  void syringe_note() {
    manual.note="Syringe stopped";
    if (manual.rejected_start) manual.note="Syringe not started";
    else if (((movement.report>>28)&7)==MT_AXIS_ADC_DELTA && manual.zero) {
      if (movement.value==1 && near_adc(adc,manual.zero)) manual.note="Syringe empty";
      else if (movement.value==2 && near_adc(movement.adc0,manual.zero)) manual.note="First draw stopped";
    }
  }
  bool jog_stop(const MtFrame &q,uint32_t now,bool just_stopped,bool settling) {
    const auto &m=movement;
    if (manual.axis!=m.ch || !m.report || mask || (inputs&MT_WET) || next.op ||
        queued || stops || emergency || length || scan) return false;
    if (test.active() && (test.state!=SelfTest::moving || test.current()!=m.ch)) return false;
    const unsigned changed=(m.report>>12)&MT_CONTACTS;
    const unsigned own=axis_contacts(m.ch);
    if (((m.before^inputs)|changed)&MT_CONTACTS&~own) return false;
    if (m.ch==MT_SYR && manual.stage>=ManualJog::clearing && !syringe_position_confirmed()) return false;

    // Older boards require a confirmed CLEAR and ARM. Never replay START.
    if (manual.stage==ManualJog::clearing) {
      if (q.op!=MT_CLEAR || armed || fault) return false;
      manual.stage=ManualJog::restoring;
      next.op=MT_ARM;
      return true;
    }
    if (manual.stage==ManualJog::restoring) {
      if (q.op!=MT_ARM || !armed || fault) return false;
      finish_marker();
      return true;
    }
    if (m.elapsed>m.limit || (jog_cap ? (!armed || fault) : (armed || fault!=MT_LIMIT))) return false;
    const unsigned reason=(m.report>>28)&7;
    if (q.op!=MT_STATUS && !((manual.stopping_at_zero || jog_cap) && q.op==MT_STOP && q.channel==m.ch) &&
        !(manual.rejected_start && q.op==MT_START)) return false;
    if (manual.stage==ManualJog::running) {
      if (!just_stopped) return false;
      if (reason==MT_AXIS_EDGE && (changed&own)) {
        // Either edge ends a manual jog, including during direction setup.
        // The contact alone does not identify a home position or direction.
        if (m.ch==MT_X) manual.note="X sensor changed";
        else if (m.ch==MT_Y) manual.note="Y sensor changed";
        else manual.note=(changed&MT_HOME) ? "Carousel home" : "Carousel index";
        if (jog_cap) {
          if (settling) return false;
          finish_marker();
          return true;
        }
      } else if (jog_cap && m.ch==MT_SYR && reason==MT_AXIS_STALL) {
        if (settling || m.elapsed<100 || !valid_adc(m.adc1)) return false;
        manual.note="Syringe at rest";
        finish_marker();
        return true;
      } else if (m.ch==MT_SYR && syringe_feedback && (valid_adc(m.adc0) || manual.rejected_start)) {
        if (reason==MT_AXIS_ADC_RANGE) {
          // Both ends of the 12-bit range can be transient. A missing
          // conversion or an inconsistent stop report is not a rail sample.
          if (m.adc1>4095 || valid_adc(m.adc1)) return false;
        } else if (reason==MT_AXIS_ADC_DELTA && (jog_cap || manual.zero) && valid_adc(m.adc1)) {
          if (!jog_cap && (!valid_adc(adc) || (m.value==1 && m.adc0<=manual.zero+adc_jitter))) return false;
        } else return false;
        manual.stage=ManualJog::settling;
        manual.since=now;
        message="Checking syringe";
        if (!jog_cap) return true;
      } else return false;
    }
    if (jog_cap) {
      // Only the MCU decides when the drive has settled. A fault on a
      // negotiated board must never go through the legacy CLEAR path.
      if (now-manual.since>800) return false;
      if (settling) return true;
      if (!adc_stable || !valid_adc(adc)) return false;
      syringe_note();
      finish_marker();
      return true;
    }
    if (manual.stage==ManualJog::settling) {
      const uint32_t elapsed=now-manual.since;
      if (!syringe_feedback || elapsed>600 ||
          (!valid_adc(adc) && (reason!=MT_AXIS_ADC_RANGE || adc>4095))) return false;
      if (elapsed<200 || !syringe_position_confirmed()) {
        manual.stable_adc=adc_stable && valid_adc(adc) ? adc : 0;
        return elapsed<600;
      }
      manual.stable_adc=adc;
      syringe_note();
    }
    manual.stage=ManualJog::clearing;
    next.op=MT_CLEAR;
    return true;
  }
  void optical_failure(const char *why) {
    if ((mask&~MT_BIT(MT_LED)) || (mask && !armed)) return fail("Unexpected output");
    const bool disabling=next.op==MT_DISARM;
    // Let the owning recipe handle the failed read after the LED is off.
    const bool notify_recipe=recipe_busy && measuring && !disabling && armed;
    discard();
    recipe_busy=notify_recipe;
    optics.clear(); light_valid=false;
    message=why;
    if (!result) last_result=why;
    lcd.status("Optical error",result ? result_name(result) : "Check sensor");
    optical_error=disabling || mask;
    if (disabling) next.op=MT_DISARM;
    else if (mask) { next.op=MT_STOP; next.channel=MT_LED; }
  }
  void reply(const MtFrame &r,uint32_t now) {
    const auto q=pending;
    if (!q.op || r.seq!=q.seq || r.session!=sid || r.op!=(q.op|128) || r.channel!=q.channel)
      return fail("Unexpected reply");
    pending={};
    last=now;
    const unsigned before=mask, previous_fault=fault;
    const bool previously_armed=armed;
    const unsigned start_inputs=inputs, start_adc=adc;
    const bool background_line=automatic_line && q.op==MT_LINE;
    automatic_line=false;
    if (q.op==MT_HELLO) {
      syringe_feedback=(r.b&MT_SYR_FEEDBACK)!=0;
      jog_cap=syringe_feedback && (r.b&MT_JOG_CAP);
      titrate_cap=(q.b&MT_TITRATE_REQUEST) && r.c==MT_TITRATE_COOKIE;
      recipe_cap=(q.b&MT_RECIPE_REQUEST) && q.e==MT_RINSE_COOKIE && (r.c==MT_RECIPE_COOKIE || titrate_cap);
      rinse_cap=recipe_cap || (q.e==MT_RINSE_COOKIE && r.c==MT_RINSE_COOKIE);
      move_cap=jog_cap && (r.c==MT_MOVE_COOKIE || rinse_cap);
      drain_cap=move_cap && (r.b&MT_DEPTH_CAP) && (r.b&MT_DRAIN_CAP);
    }
    const bool settling=r.a&MT_SETTLING;
    const unsigned diagnosis=(r.a&MT_LIGHT_DIAG_MASK)>>MT_LIGHT_DIAG_SHIFT;
    if ((diagnosis && (q.op!=MT_LIGHT_READ || q.a!=MT_LIGHT_DIAG_COOKIE ||
                       r.result || diagnosis>MT_LIGHT_DEFAULTS)) ||
        r.result>MT_IO_ERR || (jog_cap && !(r.b&MT_JOG_CAP)) ||
        (settling && (!jog_cap || r.a!=(MT_ARMED|MT_SETTLING))))
      return fail("Malformed MCU status");
    mask=r.a&0x3ff; armed=r.a&MT_ARMED; fault=r.a>>16;
    if (armed && !previously_armed && q.op!=MT_ARM) return fail("Unexpected ARM state");
    adc_stable=syringe_feedback && (r.b&MT_SYR_FEEDBACK) && (r.b&MT_ADC_STABLE);
    inputs=r.b&(MT_CONTACTS|MT_WET); adc=r.b>>16; pulses=r.c; uptime=r.e;
    if (q.op==MT_HELLO || (q.op==MT_START && q.channel==MT_SYR)) emptied=false;
    needle=move_cap && (r.b&MT_DOWN_CAP) ? (r.b&MT_NEEDLE_FLAGS) : 0;
    depth=MT_DEPTH_UNKNOWN;
    if (q.op!=MT_HELLO && (needle&MT_DEPTH_CAP)) {
      depth=r.c>>MT_STEP_BITS;
      pulses=r.c&MT_STEP_MASK;
    }
    if (q.op==MT_LINE) lcd.confirm(q,r.result==MT_OK);
    if ((q.op!=MT_STATUS && (!background_line || lcd.manual) &&
         !(optical_error && (q.op==MT_DISARM || q.op==MT_STOP))) || r.result) {
      result=r.result;
      last_result=std::string(command_name(q.op))+" - "+result_name(result);
    }
    if (r.result==MT_SESSION || (q.op==MT_HELLO && (r.result || r.d!=MT_SIGNATURE || armed || mask)))
      return fail("Wrong MCU or session");
    if (q.op==MT_HELLO) {
      online=true; message="Connected"; lcd.status("Mastertronic","Connected");
      if (supports_recipe_strokes()) last_result="HELLO - OK (positioning + drains + rinse + recipe)";
      else if (supports_rinse()) last_result="HELLO - OK (positioning + drains + rinse)";
      else if (drain_cap) last_result="HELLO - OK (positioning + drains)";
      else if (move_cap) last_result="HELLO - OK (positioning)";
      else if (jog_cap) last_result="HELLO - OK (MCU jog stops)";
    }
    if (q.op==MT_ARM || q.op==MT_STATUS) long_jog=(r.d&MT_AXIS_CAP)!=0;
    const bool refused_jog=q.op==MT_START && q.channel==MT_SYR && r.result==MT_REJECT &&
        previously_armed && !previous_fault && !before && !mask && syringe_feedback &&
        (jog_cap ? settling : (!armed && fault==MT_LIMIT)) &&
        (r.d&MT_AXIS_CAP) && ((r.d>>28)&7)==MT_AXIS_ADC_RANGE && ((r.d>>17)&511)==0 &&
        (r.d&8191u)<=4095 && !valid_adc(r.d&8191u);
    if (q.op==MT_START && (!r.result || (fault&MT_LIMIT) || refused_jog)) {
      movement.begin(q,r,jog_cap ? inputs : start_inputs,start_adc);
      if (jog_cap && q.channel>=MT_X) manual.axis=q.channel;
      if (refused_jog) { manual.rejected_start=true; movement.adc0=start_adc; }
      if (test.state==SelfTest::requested) test.state=SelfTest::moving;
    }
    const bool ended=movement.busy && !(mask&MT_BIT(movement.ch));
    if (ended) {
      const auto elapsed=q.op==MT_START ? 0u : r.e-began[movement.ch];
      movement.end(r.d,elapsed,inputs,adc,pulses,fault);
    }
    const bool checking=finishing_jog();
    const bool disabling=next.op==MT_DISARM;
    if (checking && manual.stage==ManualJog::restoring && q.op==MT_ARM && r.result &&
        !mask && !armed && !fault) {
      discard(); message="Motion not enabled"; lcd.status("Disarmed",result_name(result));
      return;
    }
    const unsigned reason=(movement.report>>28)&7;
    const bool native_stop=jog_cap && (reason==MT_AXIS_EDGE || reason==MT_AXIS_ADC_RANGE ||
                                      reason==MT_AXIS_ADC_DELTA ||
                                      (movement.ch==MT_SYR && reason==MT_AXIS_STALL));
    // STATUS may already prove that a requested channel stop is complete.
    if (ended && native_stop && !mask && !r.result && q.op==MT_STATUS)
      stops&=~MT_BIT(movement.ch);
    if (checking || (ended && manual.axis==movement.ch && (fault || native_stop) &&
                     !disabling && q.op!=MT_DISARM && !stops)) {
      const bool fresh=ended && previously_armed && before==MT_BIT(movement.ch);
      if ((!r.result || refused_jog) && (!checking || !jog_cap || r.d==movement.report) &&
          jog_stop(q,now,fresh || refused_jog,settling)) return;
      manual={};
      if (!fault) return fail("Jog stop not confirmed");
      if (checking && jog_cap && (fault&MT_LIMIT))
        movement.end(r.d,movement.elapsed,inputs,adc,pulses,fault);
    }
    if (settling && !disabling && !stops) return fail("Unexpected syringe check");
    const bool stopped_at_zero=ended && manual.stopping_at_zero && q.op==MT_STOP &&
                               !r.result && !fault && adc<=manual.zero+adc_jitter;
    if (ended) manual={};
    if (fault) {
      const bool clearing=next.op==MT_CLEAR && (background_line || q.op==MT_STATUS);
      discard(); light_valid=false; optics.clear();
      if (clearing) next.op=MT_CLEAR;
      if (armed || mask) return fail("Fault with active output");
      if (fault&MT_LEAK) message="Leak detected, inspect before clearing";
      else if (fault&MT_LIMIT) message="Axis stopped, check Last Movement";
      else message="MCU fault, inspect before clearing";
      if (ended || checking || previous_fault!=fault || q.op==MT_HELLO || q.op==MT_CLEAR)
        last_result=(ended || checking) && movement.report && fault==MT_LIMIT ?
            std::string(output_name(movement.ch))+" - "+axis_reason(movement.report>>28) : fault_text(fault);
      lcd.manual=false;
      lcd.status("Fault "+hex_byte(fault),fault_text(fault));
      return;
    }
    if (q.op==MT_LIGHT_READ && r.result) return optical_failure("Optical read failed");
    if (q.op==MT_START && q.channel==MT_LED && r.result && !before && !mask && measuring && recipe_busy)
      return optical_failure("LED start failed");
    if (r.result) {
      if (before || mask || q.op==MT_STOP || q.op==MT_DISARM || q.op==MT_STATUS ||
          (q.op==MT_ARM && armed)) return fail("Command failed");
      if (scan || measuring) { optics.clear(); light_valid=false; }
      discard();
      if (disabling) next.op=MT_DISARM;
      message=result_name(r.result);
      if (q.op!=MT_LINE) lcd.status("Command failed",message);
      return;
    }
    if (q.op==MT_CLEAR) { message="Fault cleared"; lcd.status("Mastertronic",message); }
    if (q.op==MT_ARM) {
      if (!armed) return fail("ARM not confirmed");
      optical_error=false; message="Motion enabled"; lcd.status("Mastertronic",message);
    }
    if (q.op==MT_LINE && (!background_line || lcd.manual)) message="LCD updated";
    if (q.op==MT_DISARM) {
      moving=false;
      if (mask || armed) return fail("Stop not confirmed");
      if (optical_error) { optical_error=false; return; }
      message="Outputs off";
      lcd.status("Mastertronic","Disarmed");
      return;
    }
    if (q.op==MT_MOVE || moving) {
      unsigned drains=before&MT_DRAIN_MASK;
      const unsigned code=(r.d>>16)&15;
      const bool refused=q.op==MT_MOVE && q.channel==MT_SYR && code==MT_ADC_INVALID;
      if (q.op==MT_MOVE) {
        move_axis=q.channel; move_target=q.a; move_start=r.e;
        emptying=q.channel==MT_SYR && q.c==1;
        drains=selected(q)&MT_DRAIN_MASK;
        if (refused && q.b==MT_RECIPE_PUSH) drains=0;
        if (drains) {
          began[MT_B]=began[MT_C]=r.e;
          duration[MT_B]=q.d; duration[MT_C]=q.e;
        }
      }
      // Only a combined MOVE can own these two extra outputs. Check their
      // individual deadlines even while the plunger is still moving.
      for (unsigned ch=MT_B;ch<=MT_C;++ch)
        if ((drains&MT_BIT(ch)) && r.e-began[ch]>=duration[ch]) drains&=~MT_BIT(ch);
      if (!armed || !move_cap || code>MT_SELECT_VIAL ||
          r.d!=mt_move_report(move_axis,move_target,code) ||
          mask!=(drains|(code==MT_MOVING ? MT_BIT(move_axis) : 0u)) ||
          (q.op==MT_STOP && q.channel==move_axis && mask) ||
          r.e-move_start>(move_axis==MT_TRAY ? 61000u : 16000u))
        return fail("Unconfirmed move");
      move_code=code;
      // Only a matching STATUS following MOVING can interrupt a running
      // stroke. The status validation above also proves the output is off.
      paused_after_drive=moving && q.op==MT_STATUS && move_axis==MT_SYR &&
          code==MT_ADC_INVALID && !disabling && !stops;
      moving=code==MT_MOVING;
      // begin_route() rejects an unsettled sensor before energizing the
      // motor. An identical code in a later STATUS can mean partial travel.
      if (q.op==MT_MOVE) {
        refused_before_drive=refused && !disabling && !stops;
        if (q.channel==MT_SYR && !refused_before_drive) emptied=false;
      }
      // The STM32 has already turned off the motor. A closed plunger cannot
      // travel farther and the seal can rebound after crossing zero.
      const bool finished_empty=emptying && !disabling && !stops && q.op!=MT_STOP &&
          (code==MT_ARRIVED || code==MT_NO_TRAVEL || code==MT_OUTSIDE_TARGET);
      if (finished_empty) emptied=true;
      if (!moving) stops&=~MT_BIT(move_axis);
      message=finished_empty && code!=MT_ARRIVED ? "Stroke complete" : move_result(code);
      last_result=std::string(message)+" - "+destination_name;
      if (!moving) {
        const auto version=movement.version+1;
        movement={}; movement.ch=move_axis; movement.elapsed=r.e-move_start;
        movement.outcome=message; movement.adc1=adc;
        movement.version=version;
        lcd.status(message,destination_name);
      }
      return;
    }
    if (q.op==MT_STOP && !mask) {
      if (optical_error && q.channel==MT_LED) { optical_error=false; return; }
      message="Outputs off";
      lcd.status("Mastertronic",message);
    }
    if (q.op==MT_STATUS && approaching_zero() && valid_adc(adc) &&
        adc<=manual.zero+adc_jitter && !next.op && !stops) {
      manual.stopping_at_zero=true;
      next.op=MT_STOP;
      next.channel=MT_SYR;
    }
    const unsigned added=selected(q);
    if ((mask & added)!=added || (mask & ~(before|added)) ||
        (q.op==MT_STOP && (mask&MT_BIT(q.channel)))) return fail("Unexpected output");
    if (!armed && (mask || queued || length || scan)) return fail("Motion permission lost");
    if (disabling) return;
    if (added) {
      if (q.op==MT_PUMPS) {
        MtDrive v[4]{};
        if (!mt_unpack_pumps(&q,v)) return fail("Invalid pump group");
        for (unsigned i=0;i<4;i++) if (added&MT_BIT(i)) {
          began[i]=r.e; duration[i]=v[i].duration_ms;
        }
        if (added&1) target=q.e;
      } else {
        began[q.channel]=r.e; duration[q.channel]=q.a;
        if (q.channel==MT_STEP) target=q.c;
        if (q.channel==MT_LED) { color=q.b; led_sample_shown=false; }
      }
      message="Running";
    }
    if (q.op==MT_LIGHT_READ && next.op!=MT_DISARM && !(stops&MT_BIT(MT_LED))) {
      if (measuring && !(mask&MT_BIT(MT_LED))) return optical_failure("LED stopped early");
      unsigned channel=measuring ? color : 0;
      if (!optics.store(channel,r.d,scanning())) return optical_failure("Invalid or changed optical sensor");
      measuring=false; optical_error=false; light=r.d; light_valid=true; message="Optical reading received";
      last_result=std::string(colors[channel])+" "+std::to_string(light&65535);
      if (diagnosis) {
        static constexpr const char *reasons[]={"","valid zero","sensor disabled","settings changed",
            "no conversion","I2C error","setup failed","read failed","power-on defaults"};
        static_assert(sizeof(reasons)/sizeof(*reasons)==MT_LIGHT_DEFAULTS+1);
        optics.recovery=std::string(colors[channel])+((light&65535) ? " recovered" : " still zero")+
                        " ("+reasons[diagnosis]+")";
        last_result+=" - "+optics.recovery;
      }
      if (scan==1) next_color();
      else if (!scan) {
        led_sample_shown=channel!=0;
        lcd.status(colors[channel],"Count "+std::to_string(light&65535));
      }
    }
    // A channel can finish during the ACK of a different channel.
    for (unsigned i=0;i<MT_COUNT;i++) {
      if (!((before&~mask)&MT_BIT(i)) || (q.op==MT_STOP && q.channel==i)) continue;
      if (i==MT_STEP && target) {
        if (pulses!=target) return fail("Incomplete pulse train");
      } else if (r.e-began[i]<duration[i]) {
        if (i==MT_LED && measuring) return optical_failure("LED stopped early");
        if (!(stops&MT_BIT(i))) return fail("Output stopped early");
      }
      if (calibration_candidates&MT_BIT(i)) {
        calibration_units[i]=i==MT_STEP ? pulses : duration[i];
        calibration_candidates&=~MT_BIT(i);
      }
    }
    if (measuring && (mask&MT_BIT(MT_LED)) && r.e-began[MT_LED]>=exposure_ms && !next.op)
      next.op=MT_LIGHT_READ;
    if (before && !mask) {
      message="Outputs off";
      if (test.state==SelfTest::moving) {
        if (q.op!=MT_STATUS || before!=MT_BIT(test.current()) || !armed)
          return fail("Self-test interrupted");
        test.state=SelfTest::inspect;
        message="Self-test, inspect movement";
      }
      if (scan) {
        if (measuring || !(optics.valid&MT_BIT(scan-1))) return optical_failure("RGB sample missing");
        if (scan<4) next_color();
        else {
          scan=0; message="RGB test complete"; last_result=optics.summary();
          lcd.show_rgb(optics);
        }
      } else if (measuring) return optical_failure("LED stopped before reading");
      else if (stopped_at_zero) {
        movement.outcome=message="Syringe empty";
        last_result=message;
        lcd.status("Mastertronic",message);
      }
      else if (!(before==MT_BIT(MT_LED) && led_sample_shown && q.op!=MT_STOP))
        lcd.status("Mastertronic",message);
      if (length) phase_advance(now);
    }
  }

 public:
  bool can_reset() const {
    // Allow a deliberate recovery reset when there is no application session.
    // A pending ARM or a queued start must never cross the mode transition.
    return !armed && !finishing_jog() && !kill && !mask && !queued && (!next.op || next.op==MT_HELLO) &&
           (background() || pending.op==MT_HELLO) &&
           !stops && !test.active() && !length && !scan && !measuring;
  }
  void suspend() {
    maintenance=true;
    calibration_units.fill(0);
    pending={}; rx={}; discard(); kill=false;
    online=armed=light_valid=false;
    optics.clear(); mask=0; automatic_line=false;
    message="MCU maintenance";
  }
  void resume(uint32_t now) {
    maintenance=false; reconnect_at=now-2000;
    message=emergency ? "Reconnect manually" : "Waiting for mainboard";
    automatic_lcd();
  }
  void connect(uint32_t random) {
    if (maintenance || online || pending.op || next.op || kill) return;
    sid=random ? random : 1; seq=0; rx={}; mask=0; long_jog=false; emergency=false;
    lcd.reset(); lcd.manual=false; optical_error=false;
    next.op=MT_HELLO; next.a=MT_SIGNATURE;
    next.b=MT_SYR_FEEDBACK|MT_JOG_CAP|MT_RECIPE_REQUEST|MT_TITRATE_REQUEST;
    next.c=MT_MOVE_COOKIE;
    next.d=MT_DEPTH_COOKIE; next.e=MT_RINSE_COOKIE;
    message="Connecting";
  }
  template<class Random> void auto_connect(uint32_t now,bool wifi,Random random) {
    if (!wifi || online || emergency || pending.op || next.op || kill || now-reconnect_at<2000) return;
    reconnect_at=now;
    connect(random());
  }
  void stop() { if (!maintenance) { emergency=true; fail("Emergency stop requested, reconnect manually"); } }
  void wifi_lost() {
    if (online || pending.op || next.op) fail("Wi-Fi lost, outputs unconfirmed");
  }
  void arm() {
    if (free_slot() && !armed && !fault && !(inputs&MT_WET)) next.op=MT_ARM;
    else if (!armed) reject("Cannot enable motion while offline, busy or faulted");
  }
  void clear() {
    if (free_slot() && !armed && !(inputs&MT_WET)) next.op=MT_CLEAR;
    else reject("Disarm and check leak input first");
  }
  void disarm() {
    if (!online) return;
    discard(); next.op=MT_DISARM;
  }
  void stop_channel(unsigned ch) {
    if (!online || ch>=MT_COUNT) { reject("Unknown channel or offline"); return; }
    if (test.active() || scan || finishing_jog() || recipe_busy || (length && coupled_pumps)) {
      disarm();
      return;
    }
    if (ch==manual.axis && !jog_cap) manual={};
    if (next.op==MT_DISARM) return;
    calibration_candidates&=~MT_BIT(ch);
    // Remove later steps so a stopped pump cannot start again by surprise.
    const bool running_plan=length!=0;
    length=index=0;
    if (running_plan) queued=0;
    if (ch==MT_LED) { measuring=false; if (next.op==MT_LIGHT_READ) next={}; }
    for (unsigned i=0;i<queued;) {
      if (!(selected(starts[i])&MT_BIT(ch))) { ++i; continue; }
      auto &q=starts[i];
      if (q.op==MT_PUMPS && (selected(q)&~MT_BIT(ch))) {
        q.channel&=~(MT_BIT(ch)|MT_BIT(ch+4));
        if (ch==MT_STEP) q.a=q.e=0;
        if (ch==MT_A) q.b=0;
        if (ch==MT_B) q.c=0;
        if (ch==MT_C) q.d=0;
        ++i;
        continue;
      }
      --queued;
      for (unsigned j=i;j<queued;j++) starts[j]=starts[j+1];
    }
    stops|=MT_BIT(ch);
    message="Channel stop requested";
  }
  bool update_lcd(const std::string &top,const std::string &bottom) {
    if (!idle() || armed) return reject("Disarm before editing LCD");
    if (!Display::valid(top) || !Display::valid(bottom)) return reject("LCD needs 16 ASCII characters per line");
    lcd.enabled=lcd.manual=true; lcd.reset(); lcd.set(top,bottom);
    message="LCD update requested";
    return true;
  }
  void automatic_lcd() {
    lcd.enabled=true; lcd.manual=false; lcd.reset();
    if (fault) lcd.status("Fault "+hex_byte(fault),fault_text(fault));
    else lcd.status("Mastertronic",armed ? "Motion enabled" : "Disarmed");
  }
  void line(unsigned row,const char *s) {
    if (!idle() || armed || row>1 || !Display::valid(s)) { reject("LCD unavailable"); return; }
    next=Display::row(row,s);
  }
  void read_light() {
    if (!idle()) { reject("Wait until idle"); return; }
    optics.invalidate(0); light_valid=false; next.op=MT_LIGHT_READ;
  }
  bool run_rgb(uint32_t now) {
    if (!idle() || !armed) return reject("Enable motion and stop all outputs first");
    exposure_ms=700;
    scan=1; scan_since=now; optics.clear(); light_valid=false;
    message="Reading dark reference"; lcd.status("RGB 1/4","Dark");
    return true;
  }
  bool drive(unsigned ch,uint32_t value,uint32_t duration_ms,uint32_t hz=0,uint32_t count=0) {
    return request_drive(ch,value,duration_ms,hz,count,false);
  }
  bool move_to(unsigned ch,unsigned goal,const std::string &name,bool empty=false,
               const Depths &depths={},const Phase *drain=nullptr,StrokeMode mode=StrokeMode::Manual) {
    if (!supports_targets()) return reject("Positioning needs mainboard update");
    if (!idle() || !armed) return reject("Enable motion and wait for Ready");
    if (ch<MT_X || ch>MT_SYR) return reject("Select an axis");
    MtFrame q{};
    if (drain) {
      MtFrame pumps{};
      if (!supports_drain() || !empty || ch!=MT_SYR || station_id()!=2 || !y_down() ||
          !drain->encode(pumps) || (pumps.channel!=MT_DRAIN_MASK &&
              !(supports_rinse() && pumps.channel==MT_BIT(MT_B))))
        return reject("Invalid drain at Rinse");
      q.d=pumps.c;
      q.e=pumps.d;
    }
    if (ch==MT_Y && goal==1) {
      if (const char *why=down_blocker()) return reject(why);
      q.d=depths[station_id()-1];
      if (q.d) {
        if (!depth_supported()) return reject("Saved Y depth needs mainboard update");
        if (q.d>=MT_DEPTH_UNKNOWN) return reject("Save Y depth again");
        q.e=station_id();
      }
    }
    q.op=MT_MOVE; q.channel=ch; q.a=goal; q.b=MT_MOVE_COOKIE; q.c=empty;
    if (ch==MT_SYR && mode!=StrokeMode::Manual && supports_recipe_strokes()) {
      q.b=mode==StrokeMode::Draw ? MT_RECIPE_COOKIE : MT_RECIPE_PUSH;
      if (mode==StrokeMode::Titrate && !empty && titrate_cap) q.b=MT_TITRATE_COOKIE;
    }
    if (!submit(q)) return false;
    refused_before_drive=paused_after_drive=false;
    move_code=MT_MOVING;
    destination_name=name;
    return true;
  }
  bool manual_jog(unsigned ch,unsigned direction,unsigned ms,const References &ref,unsigned syringe_mapping) {
    if (!idle() || !armed) return reject("Enable motion and wait for Ready");
    // On v2.2 direction 1 decreases ADC. Empty is independent of the scale.
    const unsigned zero=ch==MT_SYR && syringe_feedback && syringe_mapping==2 &&
        valid_adc(ref[ZERO_ADC]) ? ref[ZERO_ADC] : 0;
    if (zero && direction==1 && adc<=zero+adc_jitter) {
      last_result=message="Syringe already empty";
      return true;
    }
    if (zero && direction==1 && !valid_adc(adc))
      return reject("Check syringe zero and ADC");
    if (!drive(ch,direction,ms)) return false;
    manual.axis=ch; manual.zero=zero;
    return true;
  }
  // Physical direction must be observed first. The raw direction buttons
  // and guided self-test remain available for that initial check.
  bool jog(unsigned axis,unsigned mapping,bool opposite,unsigned ms) {
    if (axis<MT_X || axis>=MT_COUNT || (mapping!=1 && mapping!=2))
      return reject("Verify direction 1 before using named jogs");
    return drive(axis,opposite ? 3-mapping : mapping,ms);
  }
  unsigned calibrate_pump(unsigned ch,float collected_ml) {
    if (!idle() || ch>MT_C || !calibration_units[ch] ||
        !(collected_ml>=0.1f && collected_ml<=100)) {
      reject("Select a pump with a completed delivery and enter collected mL");
      return 0;
    }
    const unsigned factor=unsigned(calibration_units[ch]/collected_ml+0.5f);
    if (ch==MT_STEP ? (factor<4400 || factor>13200) : (factor<525 || factor>1575)) {
      reject("Calibration outside limits, verify collection");
      return 0;
    }
    calibration_units[ch]=0;
    message="Pump calibration accepted";
    last_result=std::string(output_name(ch))+" "+std::to_string(factor)+
                (ch==MT_STEP ? " pulses/mL" : " ms/mL");
    return factor;
  }
  bool capture(References &ref,unsigned point,float known_ml=0) {
    if (!idle() || armed) return reject("Disarm and wait for an idle board");
    if (point==OPT_SENSOR) {
      if (!optics.save(ref)) return reject("Need a full clear-water scan above dark and below saturation");
    } else if (point==ZERO_ADC || point==KNOWN_ADC) {
      if (!valid_adc(adc)) return reject("Syringe ADC out of range");
      if (point==ZERO_ADC) {
        emptied=false;
        ref[ZERO_ADC]=adc;
      } else if (!set_syringe_reference(ref,adc,known_ml))
        return reject("Use a known volume at least 20 ADC counts above zero");
    } else if (point>=X_HOME && point<REF_END) {
      if (point==Y_RAISED && !y_raised()) return reject("Move Y home first");
      ref[point]=0x100u|(inputs&MT_CONTACTS);
    } else return reject("Unknown reference");
    message=point==ZERO_ADC ? "Zero saved" : "Reference saved";
    last_result=message;
    if (point==ZERO_ADC || point==KNOWN_ADC) last_result+=" at ADC "+std::to_string(adc);
    return true;
  }
  bool begin_test() {
    if (!free_slot() || test.active() || fault) return reject("Self-test unavailable");
    test.start();
    message="Ready for first self-test step";
    return true;
  }
  bool run_test_step(unsigned direction,unsigned axis_ms) {
    if (test.state!=SelfTest::ready || !free_slot()) return reject("No test step available");
    const unsigned ch=test.current();
    if (ch>=MT_X && direction!=1 && direction!=2) return reject("Select an axis direction");
    if (ch<MT_X && direction) return reject("Use Run Self-Test Step");
    const unsigned value=ch>=MT_X ? direction : ch==MT_MIX ? 10 : 1;
    const unsigned ms=ch>=MT_X ? axis_ms : ch==MT_MIX ? 500 : 250;
    if (!request_drive(ch,value,ms,ch==MT_STEP ? 1000 : 0,ch==MT_STEP ? 100 : 0,true))
      return false;
    if (ch>=MT_X) manual.axis=ch;
    test.state=SelfTest::requested;
    return true;
  }
  bool review_test(bool seen) {
    if (!free_slot() || (test.state!=SelfTest::inspect && (seen || test.state!=SelfTest::ready)))
      return reject("Check self-test step");
    test.advance(seen);
    if (!test.active()) {
      disarm();
      message="Self-test complete";
    } else message="Next step ready";
    return true;
  }
  void abort_test() {
    if (test.active()) disarm();
  }
  bool measure(unsigned color,uint32_t duration_ms,uint32_t delay_ms=700) {
    if (delay_ms>=700 && duration_ms>=delay_ms+300 && drive(MT_LED,color,duration_ms)) {
      exposure_ms=delay_ms;
      optics.invalidate(color);
      measuring=true; light_valid=false;
      return true;
    }
    return false;
  }
  bool group(const Phase &phase) {
    MtFrame q{};
    if (!phase.encode(q) || phase.wait_ms) return reject("Invalid pump group");
    return submit(q);
  }
  bool drive_pumps(int sample_ms,int a_ms,int b_ms,int c_ms,uint32_t hz) {
    Phase phase{};
    int ms[4]={sample_ms,a_ms,b_ms,c_ms};
    for (unsigned i=0;i<4;i++) {
      if (ms[i]<0) return reject("Negative duration");
      if (ms[i]) phase.pump[i]={uint32_t(ms[i]),1,0,i ? 0u : hz};
    }
    return group(phase);
  }
  bool program(const Phase *plan,unsigned n,uint32_t now,bool coupled=false) {
    if (test.active() || !free_slot() || !armed || fault) return reject("Pump sequence not enabled");
    if (!n || n>max_phases) return reject("Invalid sequence length");
    MtFrame check{};
    for (unsigned i=0;i<n;i++)
      if (!plan[i].encode(check)) return reject("Invalid pump step");
    for (unsigned i=0;i<n;i++) phases[i]=plan[i];
    length=n; index=0; coupled_pumps=coupled;
    phase_begin(now);
    return true;
  }
  // Waste runs can exceed the 7 mL dosing limit. Use a single timed drive
  // per channel so the two drains start together and stop independently.
  static bool timed_volume(MtDrive &v,unsigned ch,unsigned dir,float ml,float factor) {
    if (ch<MT_A || ch>MT_C || !(ml>=0.1f && ml<=60 && factor>=525 && factor<=1575)) return false;
    v={uint32_t(ml*factor+.5f),dir,0,0};
    return mt_valid_drive(ch,v);
  }
  static bool volume_drive(MtDrive &v,unsigned ch,unsigned dir,float ml,float factor,uint32_t hz) {
    if (!(ml>=0.1f && ml<=7)) return false;
    if (ch!=MT_STEP) return timed_volume(v,ch,dir,ml,factor);
    if (!(factor>=4400 && factor<=13200) || hz<500 || hz>10000) return false;
    const auto units=uint32_t(ml*factor+.5f);
    v={(units*1000u+hz-1)/hz+300,dir,units,hz};
    return mt_valid_drive(ch,v);
  }
  // Keep the requested microlitres intact across the per-drive volume,
  // pulse and time limits. Both possible chunk sizes must be valid.
  static unsigned volume_parts(unsigned ch,unsigned dir,unsigned ul,float factor,uint32_t hz) {
    if (ul<100 || ul>60000) return 0;
    for (unsigned n=(ul+6999)/7000;n<max_phases && ul/n>=100;++n) {
      MtDrive check{};
      if (volume_drive(check,ch,dir,(ul/n)/1000.f,factor,hz) &&
          volume_drive(check,ch,dir,((ul+n-1)/n)/1000.f,factor,hz)) return n;
    }
    return 0;
  }
  bool volume(unsigned ch,unsigned dir,float ml,float factor,uint32_t hz) {
    MtDrive v{};
    if (!volume_drive(v,ch,dir,ml,factor,hz)) return reject("Invalid volume, calibration or duration");
    return drive(ch,dir,v.duration_ms,v.hz,v.pulses);
  }
  bool volume_group(const std::array<float,4> &ml,const std::array<float,4> &factor,
                    unsigned step_dir,unsigned a_dir,uint32_t hz) {
    Phase phase{};
    for (unsigned i=0;i<4;i++) {
      if (!ml[i]) continue;
      const unsigned dir=i==MT_STEP ? step_dir : i==MT_A ? a_dir : 1;
      if (!volume_drive(phase.pump[i],i,dir,ml[i],factor[i],hz))
        return reject("Check all selected volumes, directions and deadlines");
    }
    return group(phase);
  }
  template<class Bus> void poll(Bus *bus,uint32_t now) {
    if (maintenance) return;
    // At idle a delayed loop can find a complete STATUS already buffered.
    // Allow one drain before the deadline check, never defer an active stop.
    const bool drain=online && pending.op==MT_STATUS && !occupied() && !next.op &&
        !length && !measuring && !scan && !test.active() && !finishing_jog() &&
        now-sent<400 && now-last<500;
    if (!drain && pending.op && now-sent>=300) fail("UART timeout");
    if (!drain && online && now-last>=400) fail("Stale mainboard status");
    for (unsigned i=0;i<128 && bus->available()>0;i++) {
      uint8_t c;
      if (!bus->read_array(&c,1)) { fail("UART read failed"); break; }
      if (!pending.op) continue;
      int done=mt_byte(&rx,c);
      if (done<0) fail("CRC error");
      if (done>0) reply(rx.value,now);
    }
    if (drain && pending.op && (now-sent>=300 || now-last>=400)) fail("UART timeout");
    if (kill) {
      // Abandon the pending request. Never wait for its reply to send KILL.
      MtFrame k{};
      k.op=MT_KILL; k.session=sid; k.seq=++seq; mt_pack(&k);
      bus->write_array(reinterpret_cast<const uint8_t*>(&k),sizeof(k));
      kill=false; reconnect_at=now;
      return;
    }
    if (pending.op) return;
    if (length && phases[index].wait_ms && now-wait_since>=phases[index].wait_ms)
      phase_advance(now);
    if (!next.op && stops) {
      unsigned ch=0;
      while (!(stops&MT_BIT(ch))) ++ch;
      stops&=~MT_BIT(ch); next.op=MT_STOP; next.channel=ch;
    }
    if (!next.op && scan==1 && now-scan_since>=700) next.op=MT_LIGHT_READ;
    // The MCU accepts LINE only with every output off. Show the upcoming
    // operation before starting it. STOP and DISARM always take precedence.
    if (!next.op && online && !mask && !finishing_jog() && lcd.enabled) {
      if (queued) show_start(starts[0]);
      automatic_line=lcd.prepare(next);
    }
    if (!next.op && queued) {
      next=starts[0]; --queued;
      for (unsigned i=0;i<queued;i++) starts[i]=starts[i+1];
    }
    // Measure the interval from transmission, excluding UART round-trip jitter.
    if (!next.op && online && now-sent>=(approaching_zero() ? 10u : 100u)) next.op=MT_STATUS;
    if (!next.op) return;
    pending=next; next={}; sent=now;
    if (pending.op==MT_LIGHT_READ && measuring) pending.a=MT_LIGHT_DIAG_COOKIE;
    begin_deliveries(pending);
    pending.session=sid; pending.seq=++seq; mt_pack(&pending);
    bus->write_array(reinterpret_cast<const uint8_t*>(&pending),sizeof(pending));
  }
};
inline Controller pi;
}  // namespace mastertronic
