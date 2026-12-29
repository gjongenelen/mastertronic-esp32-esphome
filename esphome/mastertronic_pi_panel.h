#pragma once
#include "mastertronic_pi.h"

// The ESP owns validation, calibration and timing. A client submits a
// complete plan in a single action. Editing a form cannot start an output.
namespace mastertronic::panel {
using Values = std::array<float, 4>;

inline std::string direction_labels(const std::array<std::string, 4> &labels) {
  const char *names[] = {"X", "Y", "Tray", "Syringe"};
  std::string out;
  for (unsigned i = 0; i < labels.size(); ++i) {
    if (labels[i].empty() || labels[i] == "Unverified") continue;
    if (!out.empty()) out += ", ";
    out += std::string(names[i]) + " " + labels[i];
  }
  return out.empty() ? "Not set" : out;
}

inline std::string movement(const Movement &move) {
  if (move.ch == MT_COUNT) return "None";
  const std::string name = output_name(move.ch);
  if (move.interrupted) return name + " - stop unconfirmed";
  if (move.busy) return name + " running";
  if (move.outcome) return std::string(move.outcome) + " / " + std::to_string(move.elapsed) + " ms";
  if (move.fault) return name + " - " +
      (move.report ? std::string(axis_reason(move.report >> 28)) : fault_text(move.fault)) +
      (move.ch == MT_SYR ? " / ADC " + std::to_string(move.adc0) + " to " + std::to_string(move.adc1) : "");
  return name + " / " + std::to_string(move.elapsed) + (move.report ? " ms" : " ms to status");
}

inline bool error(Controller &m, const char *why) {
  m.message = why;
  m.last_result = why;
  return false;
}

inline std::string status(const Controller &m) {
  if (m.stopped()) return "Emergency stop - reconnect manually";
  if (!m.online) return m.message;
  if (m.finishing_jog()) return "Checking stop";
  if (m.fault) return fault_text(m.fault);
  if (m.inputs & MT_WET) return "Leak detected";
  if (m.recipe_busy) return "Recipe running";
  if (m.test.active() || m.scanning() || m.program_step()) return m.progress();
  if (!m.destination().empty()) return "Moving to "+m.destination();
  if (m.mask) return "Running - " + m.outputs();
  if (!m.idle()) return "Busy";
  return m.armed ? "Ready" : "Disarmed";
}

inline bool pumps(Controller &m, const std::string &unit, const Values &amounts,
                  const Values &rates, int hz, int pulses, bool reverse_sample, bool reverse_a) {
  if (unit != "ml" && unit != "ms") return error(m, "Choose mL or ms");
  if (pulses < 0 || pulses > 120000 || (pulses && (unit != "ms" || !amounts[0])))
    return error(m, "Pulse target needs a timed sample run");
  if ((reverse_sample && !amounts[0]) || (reverse_a && !amounts[1]))
    return error(m, "Select a pump before reversing it");
  if (!m.idle() || !m.armed) return error(m, "Enable motion and wait for Ready");

  Phase phase{};
  unsigned count = 0, last = 0;
  for (unsigned i = 0; i < 4; ++i) {
    const float amount = amounts[i];
    if (amount == 0) continue;
    const unsigned direction = ((i == MT_STEP && reverse_sample) || (i == MT_A && reverse_a)) ? 2 : 1;
    auto &drive = phase.pump[i];
    if (unit == "ml") {
      if (!Controller::volume_drive(drive, i, direction, amount, rates[i], hz))
        return error(m, "Check volume (0.1 to 7 mL), rate and 60 s deadline");
    } else {
      if (!(amount >= 1 && amount <= MT_MAX_MS) || std::floor(amount) != amount)
        return error(m, "Use whole milliseconds from 1 to 60000");
      drive = {uint32_t(amount), direction, i == MT_STEP ? uint32_t(pulses) : 0u,
               i == MT_STEP ? uint32_t(hz) : 0u};
      if (!mt_valid_drive(i, drive)) return error(m, "Check sample duration, pulses and frequency");
    }
    ++count;
    last = i;
  }
  if (!count) return error(m, "Enter a pump amount first");
  // Preserve the single-channel movement report for individual starts.
  if (count == 1) {
    const auto &v = phase.pump[last];
    return m.drive(last, v.value, v.duration_ms, v.hz, v.pulses);
  }
  return m.group(phase);
}

inline bool quick_pump(Controller &m, unsigned option, float ml, const Values &rates, int hz) {
  if (option < 1 || option > 6) return error(m, "Select a pump first");
  if (!(ml >= 0.1f && ml <= 7)) return error(m, "Enter 0.1 to 7 mL");
  Values amounts{};
  amounts[(option - 1) % 4] = ml;
  return pumps(m, "ml", amounts, rates, hz, 0, option == 5, option == 6);
}

// The recipe runner and the manual control use the same calibration.
inline unsigned syringe_target(const References &ref,float ml) {
  const unsigned zero=ref[ZERO_ADC];
  if (!(ml>=0.f && ml<=.8f) || !valid_adc(zero)) return 0;
  if (!ml) return zero;
  if (!std::isfinite(syringe_ml(ref,zero+1))) return 0;
  const float counts=zero+ml*1000.f*(ref[KNOWN_ADC]-zero)/ref[MICROLITERS];
  return counts>4063.f ? 0u : unsigned(counts+.5f);
}

inline bool move_to(Controller &m,const References &ref,const std::string &axis,
                    const std::string &target,float value,const Depths &depths={}) {
  const unsigned ch=channel(axis);
  if (ch==MT_SYR && target=="volume") {
    if (!(value>=0.f && value<=.8f) || !valid_adc(ref[ZERO_ADC]))
      return error(m,"Check syringe zero and requested volume");
    const auto zero=ref[ZERO_ADC];
    if (!value) return m.move_to(ch,zero,"Syringe empty",true);
    if (!std::isfinite(syringe_ml(ref,zero+1))) return error(m,"Save syringe reference first");
    const auto goal=syringe_target(ref,value);
    if (!goal) return error(m,"Volume exceeds ADC range");
    if (goal<=zero) return error(m,"Volume too small");
    char label[22];
    std::snprintf(label,sizeof(label),"Syringe %.3f mL",double(value));
    return m.move_to(ch,goal,label);
  }
  if (ch==MT_TRAY && target=="vial" && value>=1 && value<=12 && std::floor(value)==value)
    return m.move_to(ch,unsigned(value),"Vial "+std::to_string(unsigned(value)));
  if (value==0 && target=="home" && ch>=MT_X && ch<=MT_TRAY)
    return m.move_to(ch,0,std::string(output_name(ch))+" home");
  if (value==0 && ch==MT_Y && target=="down") return m.move_to(MT_Y,1,"Y down",false,depths);
  if (value==0 && ch==MT_X) {
    if (target=="vial") return m.move_to(ch,1,"X vial");
    if (target=="rinse") return m.move_to(ch,2,"X rinse");
    if (target=="chamber") return m.move_to(ch,3,"X chamber");
  }
  return error(m,"Invalid position");
}

inline bool jog(Controller &m, const std::string &name, int direction, int ms,
                const References &ref = {}, unsigned syringe_mapping = 0) {
  unsigned ch = channel(name);
  if (ch < MT_X || ch >= MT_COUNT || (direction != 1 && direction != 2))
    return error(m, "Choose an axis and direction 1 or 2");
  if (!(ms > 0 && ms <= (m.long_jog ? 500 : 100))) return error(m, "Jog exceeds board limit");
  return m.manual_jog(ch, direction, ms, ref, syringe_mapping);
}

inline void light(Controller &m, const std::string &color, int ms) {
  if (color == "dark" && ms == 0) return m.read_light();
  unsigned led = color == "red" ? 1 : color == "green" ? 2 : color == "blue" ? 3 : 0;
  if (!led || (ms && (ms < 100 || ms > 30000))) {
    error(m, "Choose a color and a valid LED duration");
    return;
  }
  if (ms) m.drive(MT_LED, led, ms);
  else m.measure(led, 1500);
}

inline std::string depth_status(const Controller &m,const Depths &depths) {
  if (!m.depth_supported()) return "";
  const auto station=m.station_id();
  std::string text=" / Y: ";
  text+=station==1 && !m.vial_indexed() ? "Unindexed" : station_name(station);
  text+=" ";
  text+=m.y_depth()==MT_DEPTH_UNKNOWN ? "?" : std::to_string(m.y_depth());
  text+=" / Depths:";
  for (auto value:depths) text+=" "+std::to_string(value);
  return text;
}

inline bool reference(Controller &m, References &ref, Depths &depths, const std::string &name, float ml) {
  constexpr const char *labels[] = {"x_home", "y_raised", "tray_home", "vial", "rinse", "chamber"};
  constexpr const char *points[] = {"y_down_vial","y_down_rinse","y_down_chamber"};
  for (unsigned i=0;i<depths.size();++i) {
    if (name!=points[i]) continue;
    if (!m.idle() || m.armed || (m.inputs&MT_WET)) return error(m,"Disable motion and wait for idle");
    if (!m.depth_supported()) return error(m,"Y depth needs mainboard update");
    if (m.station_id()!=i+1) return error(m,"Select the matching X station first");
    if (i==0 && !m.vial_indexed()) return error(m,"Select carousel vial first");
    if (m.y_depth()==MT_DEPTH_UNKNOWN) return error(m,"Move Y Home, then jog down");
    if (!m.y_depth() || !(m.inputs&MT_Y_SW)) return error(m,"Jog Y down first");
    depths[i]=m.y_depth();
    m.last_result=std::string(station_name(i+1))+" Y depth saved at "+std::to_string(depths[i])+" pulses";
    return true;
  }
  if (name=="y_down") return error(m,"Use the updated card to save Y depth by station");
  if (name == "zero") return m.capture(ref, ZERO_ADC);
  if (name == "syringe") return m.capture(ref, KNOWN_ADC, ml);
  if (name == "optical") return m.capture(ref, OPT_SENSOR);
  for (unsigned i = 0; i < REF_END - X_HOME; ++i)
    if (labels[i] == name) return m.capture(ref, X_HOME + i);
  return error(m, "Unknown reference");
}

// Recover a previously measured mark without moving the plunger. A new
// calibration or a different saved zero always wins over a stale request.
inline bool restore_syringe_reference(Controller &m, References &ref, unsigned expected_zero,
                                      unsigned reference_adc, float ml) {
  if (!m.idle() || m.armed || (m.inputs & MT_WET) || !near_adc(m.adc, expected_zero))
    return error(m, "Disarm and check the empty syringe");
  if (ref[ZERO_ADC] != expected_zero || ref[KNOWN_ADC] || ref[MICROLITERS])
    return error(m, "Calibration changed or reference already present");
  if (!set_syringe_reference(ref, reference_adc, ml))
    return error(m, "Check reference volume and ADC span");
  m.last_result = "Reference restored at ADC " + std::to_string(reference_adc);
  return true;
}

inline void test(Controller &m, const std::string &action, int ms) {
  if (action == "begin") m.begin_test();
  else if (action == "run") m.run_test_step(0, 0);
  else if (action == "dir1" || action == "dir2") m.run_test_step(action == "dir1" ? 1 : 2, ms);
  else if (action == "confirm" || action == "skip") m.review_test(action == "confirm");
  else if (action == "abort") m.abort_test();
  else error(m, "Unknown self-test step");
}

inline std::string optical_info(const Optics &o, const References &ref) {
  if (!o.available) return "No reading";
  std::string info = "ID " + hex_byte(o.sensor) + " at " + hex_byte(o.sensor >> 8);
  if (o.complete && ref[OPT_SENSOR] == o.sensor) {
    for (unsigned i = 1; i < 4; ++i) {
      const auto percent = o.relative(ref, i);
      char part[24];
      std::snprintf(part, sizeof(part), "  %c %.1f%%", " RGB"[i], double(percent));
      info += std::isfinite(percent) ? part : "  --";
    }
  }
  if (!o.recovery.empty()) info+=" / Last retry: "+o.recovery;
  return info;
}
}  // namespace mastertronic::panel
