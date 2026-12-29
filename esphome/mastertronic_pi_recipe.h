#pragma once
#include "mastertronic_pi_script.h"
#include "mastertronic_pi_builtin.h"
#include <algorithm>

namespace mastertronic::recipe {

// Keep the last completed measurement for each parameter separate from
// transient recipe progress, checks, and subsequent unsuccessful tests.
struct Measurements {
  std::array<float,parameter_count> values;
  Measurements() { values.fill(NAN); }
#ifdef ESP_PLATFORM
  esphome::ESPPreferenceObject prefs;
  void setup(float previous_kh) {
    prefs=esphome::global_preferences->make_preference<decltype(values)>(0x4d545231u);
    if (!prefs.load(&values)) {
      values.fill(NAN);
      if (std::isfinite(previous_kh)) save(Parameter::KH,previous_kh);
    }
  }
#endif
  bool save(Parameter parameter,float value) {
    const unsigned i=unsigned(parameter);
    if (i>=values.size() || !std::isfinite(value) || values[i]==value) return true;
    values[i]=value;
#ifdef ESP_PLATFORM
    return prefs.save(&values) && esphome::global_preferences->sync();
#else
    return true;
#endif
  }
};

// Cooperative execution. Only poll() can queue the next step. The UART
// controller keeps servicing heartbeat, emergency stop and loss of Wi-Fi.
class Runner {
  Plan plan;
  Settings cfg{};
  std::array<float,17> values{};
  uint32_t started=0,issued=0,previous_poll=0,timer_start=0;
  unsigned pc=0,cycles=0,sensor=0,countdown=0;
  bool pending=false,waiting_feedback=false;
  using StrokeMode=Controller::StrokeMode;
  // Keep the original absolute target, including for relative titration
  // doses. A pause is part of the same stroke and the same vial debit.
  struct Stroke {
    float goal=0;
    uint32_t since=0;
    unsigned short_stops=0,contacts=0,last_adc=0;
    bool planned=false,interrupted=false;
    bool short_stop=false,waiting=false,draw=false,drain_sent=false;
  } stroke;
  std::string staged;
  float staged_value=NAN;
  unsigned rinse_warning=0,dose_warning=0;
  // Reporting only. Never use an estimated volume to drive the syringe.
  float accepted_target=NAN;
  // The slot and the maximum amount still attributable to its last draw.
  struct Contents {
    unsigned slot=0,limit_ul=0;
  } contents;
  std::vector<Step> wash,wash_with_discard;
  // Only the runner can advance the supply cycle. Recovery replaces the
  // script, but stays inside the same cycle and never primes a second time.
  enum class Stage { Prepare, Draining, PrimingTank, PrimingRO, Running, Reversing, Stirring };
  Stage stage=Stage::Prepare;
  bool awaiting_arm=false;
  unsigned startup_steps=0;
  Phase startup_drain{},tank{},ro{},hoses{},waste{},rinse_waste{};
  std::string failure,return_note;
  bool returning=false;
  unsigned before_return=0,vial_reduction=0;

  std::string prepare_supplies() {
    if (!priming::phase(tank,cfg.times,0,cfg.hz)) return "Set tank prime times";
    if (!priming::phase(ro,cfg.times,1,cfg.hz)) return "Set RO prime times";
    if (!priming::empty_lines(hoses,cfg.times,cfg.hz))
      return "Check hose reversal settings";
    for (unsigned ch:{MT_B,MT_C})
      if (!Controller::timed_volume(startup_drain.pump[ch],ch,1,10.f,cfg.rates[ch]))
        return "Check B and C drain rates";
    return "";
  }
  std::string prepare_cleanup(const Controller &m) {
    if (!Controller::timed_volume(rinse_waste.pump[MT_B],MT_B,1,10,cfg.rates[MT_B]) ||
        !Controller::timed_volume(waste.pump[MT_B],MT_B,1,20,cfg.rates[MT_B]) ||
        !Controller::timed_volume(waste.pump[MT_C],MT_C,1,26,cfg.rates[MT_C]))
      return "Check drain calibration";
    wash.clear();
    wash_with_discard.clear();
    // A pure wait has no measurement or liquid to recover.
    if (!plan.plunger && !plan.pumps && std::none_of(plan.code.begin(),plan.code.end(),
        [](const Step &s){ return s.op==Op::Read; })) return "";
    if (!m.supports_targets() || !m.depth_supported() || !cfg.depths[1] || cfg.depths[1]>=MT_DEPTH_UNKNOWN)
      return "Teach Y down at Rinse";
    // Use the firmware's shared blocks, independent of any declarations in
    // an uploaded script. Compile before starting the first movement.
    Plan rinse;
    for (auto &file:builtin_files) if (std::string(file.id)=="common") {
      std::string source="recipe Recovery\n";
      source+=file.source;
      source+="\nbegin\n";
      if (!Compiler(rinse,cfg).parse(source+"call discard_at_rinse\ncall rinse_needle\n")) return rinse.error;
      wash_with_discard=std::move(rinse.code);
      if (!Compiler(rinse,cfg).parse(source+"y home\nx rinse\ncall rinse_needle\n")) return rinse.error;
      for (const auto &s:rinse.code)
        if (s.op==Op::Syringe && !panel::syringe_target(cfg.refs,s.a/1000.f))
          return "Check rinse syringe calibration";
      wash=std::move(rinse.code);
      return "";
    }
    return "Missing common rinse blocks";
  }

  std::string preflight(const Controller &m,const Inventory &stock) {
    auto issue=plan.bind(stock);
    if (!issue.empty()) return issue;
    if (!m.online || m.fault || (m.inputs&MT_WET)) return "Check mainboard";
    issue=prepare_supplies();
    if (!issue.empty()) return issue;
    for (unsigned i=0;i<3;i++) if (plan.axes&MT_BIT(i+1)) {
      if (!m.depth_supported() || !cfg.depths[i] || cfg.depths[i]>=MT_DEPTH_UNKNOWN)
        return std::string("Teach Y down at ")+station_name(i+1);
    }
    for (const auto &s:plan.code) {
      if (s.op==Op::Y && s.c && s.c>=cfg.depths[0]) return "Vial depth too shallow for reduction";
      if (s.op==Op::X || s.op==Op::Y || s.op==Op::Tray || s.op==Op::Syringe) {
        if (!m.supports_targets()) return "Positioning unavailable";
      }
      // Validate the stored conversion, independent of any live sample.
      if (s.op==Op::Syringe) {
        const auto target=panel::syringe_target(cfg.refs,s.a/1000.f);
        if (!target || (s.a && target==cfg.refs[ZERO_ADC])) return "Check syringe calibration and travel";
      }
    }
    return prepare_cleanup(m);
  }
  void abort(Controller &m,const VialStore &stock,const std::string &why) {
    status=failure.empty() ? "Stopped" : failure+" - Cleanup stopped";
    if (stage==Stage::Stirring) status="Stirring stopped";
    if (stage==Stage::Reversing) status+=" while emptying hoses";
    else if (stage==Stage::PrimingTank) status+=" while priming tank";
    else if (stage==Stage::PrimingRO) status+=" while priming RO";
    else if (stage==Stage::Draining) status+=" while draining B+C";
    else if (pc<plan.code.size() && plan.code[pc].line)
      status+=" at line "+std::to_string(plan.code[pc].line);
    status+=" - "+why;
    if (stage!=Stage::Stirring && !awaiting_arm) {
      if (stock.get().pending) status+=". Check vial "+std::to_string(stock.get().pending);
      status+=". Inspect and rinse manually";
    }
    running=false;
    staged.clear();
    if (m.online && (m.armed || awaiting_arm)) m.disarm();
    awaiting_arm=false;
  }
  void wait_position() {
    waiting_feedback=true;
    status+=" - Waiting for syringe position";
  }
  unsigned measured_ul(const Controller &m) const {
    if (!m.recipe_position_available()) return 0;
    const float ml=syringe_ml(cfg.refs,m.adc);
    return std::isfinite(ml) && ml>0 ? unsigned(ml*1000.f+.5f) : 0;
  }
  // Only for a failed measurement with the command engine still idle and
  // armed. Never re-arm, retry a failed recovery, or resume a stopped run.
  void recover(Controller &m,const VialStore &stock,const std::string &why,uint32_t now) {
    if (!failure.empty() || stage!=Stage::Running || !m.idle() || !m.armed || stock.get().pending)
      return abort(m,stock,why);
    failure="Stopped at line "+std::to_string(plan.code[pc].line)+" - "+why;
    staged.clear();
    pending=false;
    stroke={};
    started=now;
    pc=cycles=0;
    plan.code.clear();
    if (!wash.empty()) {
      if (contents.slot) plan.append_return(0);
      else plan.code.push_back({Op::Y,0,0});
      plan.code.push_back({Op::Drain});
      const auto &cleanup=contents.slot ? wash : wash_with_discard;
      plan.code.insert(plan.code.end(),cleanup.begin(),cleanup.end());
    }
    status=failure+" - Cleaning up";
  }
  void advance() {
    pending=false;
    stroke={};
    ++pc;
  }
  void return_reagent(Controller &m,VialStore &stock) {
    const auto index=contents.slot-1;
    if (index>=plan.slots.size() || !m.y_down() || m.station_id()!=1 || !m.vial_indexed() ||
        stock.get().pending || stock.get().find(plan.slots[index])!=plan.mapped[index])
      return abort(m,stock,"Return position not confirmed");
    const unsigned vial=plan.mapped[index];
    status=(failure.empty() ? plan.name : failure)+" - Returning reagent to vial "+std::to_string(vial);
    if (!pending) {
      if (!m.recipe_position_available()) return wait_position();
      // Keep the original reading across partial returns. Credit only
      // once, after reaching zero at the same indexed vial.
      if (!stroke.planned) before_return=measured_ul(m);
      stroke.planned=true;
      if (!m.move_to(MT_SYR,cfg.refs[ZERO_ADC],"Return to vial "+std::to_string(vial),
                     true,{},nullptr,StrokeMode::Push))
        return abort(m,stock,m.last_result);
      pending=true;
      return;
    }
    if (m.move_code==MT_ADC_INVALID) {
      pending=false;
      return wait_position();
    }
    if (!m.empty_stroke_done() && m.move_code!=MT_TIME_LIMIT)
      return abort(m,stock,move_result(m.move_code));
    if (!m.recipe_position_available()) return wait_position();
    const unsigned left=measured_ul(m);
    const unsigned credit=m.empty_stroke_done() && left<before_return ?
        std::min(before_return-left,contents.limit_ul) : 0;
    if (credit && stock.credit_return(vial,plan.slots[index],credit))
      return_note="Returned "+std::to_string(credit)+" uL to vial "+std::to_string(vial);
    else return_note="Check return to vial "+std::to_string(vial);
    contents={};
    returning=false;
    advance();
  }
  // The mainboard has already turned the output off. A syringe reading
  // can affect measurement quality, but never cancels a script. Only close
  // the reservation owned by this stroke, retaining the nominal debit.
  void finish_stroke(Controller &m,VialStore &stock,const Step &s,bool verified) {
    const bool reserved=s.b && stock.get().pending;
    if (s.b && stock.get().pending) {
      if (stock.get().pending!=plan.mapped[s.b-1] || !stock.confirm())
        return abort(m,stock,"Vial write failed");
    }
    if (!verified) {
      unsigned &line=s.c==2 ? rinse_warning : dose_warning;
      if (!line) line=s.line;
    }
    if (reserved && stroke.draw)
      contents={s.b,s.a};
    else if (s.op==Op::Dispense) {
      // A missed increment does not change the source of the titrant.
      if (verified) contents.limit_ul-=std::min(s.a,contents.limit_ul);
    } else if (s.op==Op::Syringe && s.c==3 && !stroke.draw && s.a && contents.slot) {
      if (verified) contents.limit_ul=std::min(contents.limit_ul,s.a);
    } else contents={};
    // Older boards cannot overlap B alone. Never substitute B+C while a
    // measurement is still in Chamber.
    if (s.with_waste() && !stroke.drain_sent && !m.group(rinse_waste))
      return abort(m,stock,m.last_result);
    advance();
  }

  void stroke_reply(Controller &m,VialStore &stock,const Step &s) {
    pending=false;
    if (m.syringe_start_refused()) {
      // Only a refusal before the first drive proves nothing was taken.
      if (!stroke.interrupted && s.b && !stock.release_unstarted(plan.mapped[s.b-1],s.a))
        return abort(m,stock,"Could not release vial reservation");
      // A new board starts neither drain on refusal. Legacy B+C may
      // already have completed by the time the runner is idle again.
      if (m.supports_recipe_strokes() && !stroke.interrupted) stroke.drain_sent=false;
      stroke.short_stop=false;  // A refused retry cannot have made progress.
      return wait_position();
    }
    accepted_target=stroke.goal;
    if (m.move_code==MT_ARRIVED || (s.op==Op::Syringe && !s.a && m.empty_stroke_done()))
      return finish_stroke(m,stock,s,true);
    switch (m.move_code) {
      case MT_NO_TRAVEL:
      case MT_OUTSIDE_TARGET:
      case MT_ADC_INVALID:
        stroke.interrupted=true;
        stroke.short_stop=m.move_code!=MT_ADC_INVALID;
        if (!stroke.short_stop) return wait_position();
        ++stroke.short_stops;
        return;
      case MT_TIME_LIMIT:
        // Respect the drive deadline. Do not start another move for it.
        return finish_stroke(m,stock,s,false);
      default:
        return abort(m,stock,move_result(m.move_code));
    }
  }

  void run_stroke(Controller &m,VialStore &stock,const Step &s) {
    const unsigned station=s.op==Op::Syringe ? s.c : 3;
    if (!m.y_down() || station!=m.station_id() || (station==1 && !m.vial_indexed()))
      return abort(m,stock,"Needle position not confirmed");
    if (stroke.interrupted && (m.inputs!=stroke.contacts ||
        (s.b && stock.get().pending!=plan.mapped[s.b-1])))
      return abort(m,stock,"Station changed during stroke");

    if (!m.recipe_position_available()) return wait_position();
    const float actual=syringe_ml(cfg.refs,m.adc);
    if (!std::isfinite(actual)) return wait_position();
    if (!stroke.planned) {
      stroke.contacts=m.inputs;
      // Freeze an absolute endpoint before sending even the first request.
      // Neither a refused start nor a partial dispense can subtract twice.
      stroke.goal=s.a/1000.f;
      if (s.op==Op::Dispense) {
        stroke.goal=std::fmax(0.f,actual-stroke.goal);
        // A transient high sample must not freeze an unreachable endpoint.
        if (!panel::syringe_target(cfg.refs,stroke.goal)) return wait_position();
      } else accepted_target=NAN;
      stroke.draw=station==1 || stroke.goal>actual;
      stroke.planned=true;
    }
    if (stroke.interrupted) {
      if (m.syringe_at_target() || (!stroke.goal && !actual))
        return finish_stroke(m,stock,s,true);
      // Do not reverse past a crossing. Only a physical short stop
      // consumes the progress/retry budget, never a loss of feedback.
      const int progress=(int(m.adc)-int(stroke.last_adc))*(stroke.draw ? 1 : -1);
      const bool crossed=stroke.draw ? actual>=stroke.goal : actual<=stroke.goal;
      if (crossed || (stroke.short_stop && (progress<=int(adc_jitter) || stroke.short_stops>3)))
        return finish_stroke(m,stock,s,false);
      status=plan.name+" - Finishing syringe stroke";
    }
    const unsigned target=panel::syringe_target(cfg.refs,stroke.goal);
    // An impossible direction at a vial cannot be a completed draw.
    if (!target || (station==1 && target<=m.adc)) return wait_position();
    if (target==cfg.refs[ZERO_ADC]) stroke.goal=0;
    stroke.last_adc=m.adc;
    const Phase *drain=nullptr;
    const char *label=nullptr;
    char volume[28];
    if (stage==Stage::Prepare && s.empties_at_rinse() && !stroke.drain_sent) {
      stroke.drain_sent=true;
      if (!m.supports_drain()) {
        if (!m.group(startup_drain)) return abort(m,stock,m.last_result);
        status=plan.name+" - Draining Rinse and Chamber (10 mL each)";
        return;
      }
      drain=&startup_drain;
      label="Empty + B/C";
      status=plan.name+" - Emptying syringe and draining B+C (10 mL each)";
    } else if (s.with_waste() && m.supports_rinse()) {
      drain=&rinse_waste;
      label="Empty + B";
      stroke.drain_sent=true;
    } else if (!stroke.goal) label="Syringe empty";
    else {
      std::snprintf(volume,sizeof(volume),"Syringe %.3f mL",double(stroke.goal));
      label=volume;
    }
    auto mode=stroke.draw ? StrokeMode::Draw : StrokeMode::Push;
    if (s.op==Op::Dispense && stroke.goal>0) mode=StrokeMode::Titrate;
    if (!m.move_to(MT_SYR,target,label,!stroke.goal,{},drain,mode))
      return abort(m,stock,m.last_result);
    // Persist before the next UART poll. A continuation never books twice.
    if (s.b && !stroke.interrupted && !stock.reserve(plan.mapped[s.b-1],s.a))
      return abort(m,stock,"Could not reserve vial");
    pending=true;
  }

  std::string verify(Controller &m,const Step &s) {
    if (s.op==Op::Read) {
      const unsigned id=m.light>>16, count=m.light&65535;
      if (!m.light_valid || !id || (sensor && sensor!=id) || count==65535)
        return "Invalid light reading";
      if (!count) return "Zero light reading";
      sensor=id;
      values[s.a]=float(count);
    } else if (s.op!=Op::Pump && s.op!=Op::Mix && s.op!=Op::Wait) {
      if (m.move_code!=MT_ARRIVED) return move_result(m.move_code);
      if (s.op==Op::Y && (s.a ? !m.y_down() || m.station_id()!=s.b : !m.y_raised()))
        return "Y position not confirmed";
      if (s.op==Op::X && m.station_id()!=s.a) return "X station not confirmed";
      if (s.op==Op::Tray && !m.vial_indexed()) return "Vial not indexed";
    }
    return "";
  }

  void supply(Controller &m,const VialStore &stock,Stage next,const Phase &phase,const char *label) {
    if (!m.group(phase)) return abort(m,stock,m.last_result);
    stage=next;
    status=(failure.empty() ? plan.name : failure)+" - "+label;
  }

  void tick(Controller &m,VialStore &stock,uint32_t now) {
    // idle() includes queued frames, ACKs and all active channels, including
    // the drain tail after each intake has stopped.
    if (!m.idle()) return;
    if (stage==Stage::Prepare) {
      if (!startup_steps)
        return supply(m,stock,Stage::Draining,startup_drain,"Draining B+C (10 mL each)");
      // The initial empty stroke already ran B+C. Wait for Y Home.
      if (pc==startup_steps) stage=Stage::Draining;
    }
    if (stage==Stage::Draining)
      return supply(m,stock,Stage::PrimingTank,tank,"Priming tank + C");
    if (stage==Stage::PrimingTank)
      return supply(m,stock,Stage::PrimingRO,ro,"Priming RO + B");
    if (stage==Stage::PrimingRO) {
      stage=Stage::Running;
      started=now;
    }
    if (pc==plan.code.size()) {
      if (stage==Stage::Stirring) {
        running=false;
        status="Stirring complete - 12 vials";
        m.disarm();
        return;
      }
      if (stage!=Stage::Reversing)
        return supply(m,stock,Stage::Reversing,hoses,"Emptying supply hoses");
      running=false;
      status=failure.empty() ? plan.name+" - "+(staged.empty() ? "Complete" : staged) :
             failure+" - Cleanup complete";
      if (failure.empty() && !measurements.save(plan.parameter,staged_value))
        status+=" - Result storage error";
      if (!return_note.empty()) status+=" - "+return_note;
      if (dose_warning) status+=" - Dose unverified at line "+std::to_string(dose_warning);
      if (rinse_warning) status+=" - Rinse unverified at line "+std::to_string(rinse_warning);
      m.disarm();
      return;
    }
    const auto &s=plan.code[pc];
    const bool syringe=s.op==Op::Syringe || s.op==Op::Dispense;
    if (s.op==Op::ReturnRoute) {
      if (!contents.slot) { pc=s.a; return; }
      if (contents.slot>plan.slots.size() || stock.get().pending)
        return abort(m,stock,"Missing reagent source");
      returning=true;
      return advance();
    }
    if (s.op==Op::Return) return return_reagent(m,stock);
    if (pending) {
      if (s.op==Op::Wait && now-issued<s.a) return;
      if (syringe) return stroke_reply(m,stock,s);
      const auto issue=verify(m,s);
      if (!issue.empty() && s.op==Op::Read) return recover(m,stock,issue,now);
      if (!issue.empty()) return abort(m,stock,issue);
      if (s.op==Op::Y && s.a && s.b!=3) {
        // A new immersion at Rinse or another vial breaks provenance.
        if (!returning) {
          contents={};
          vial_reduction=s.b==1 ? s.c : 0;
        }
      }
      advance();
      return;
    }
    if (s.op==Op::Await) {
      // Include intervening work in the reaction time, even a parked stroke.
      // Unsigned elapsed time handles millis() rolling over.
      const uint32_t elapsed=now-timer_start;
      if (elapsed>=s.a) return advance();
      const unsigned seconds=(s.a-elapsed+999)/1000;
      if (countdown==seconds) return;
      countdown=seconds;
    }
    const char *titles[]={"X station","Y position","Select vial","Syringe","Dispense","Pump",
                          "Mix","Wait","Optical reading","Threshold","Endpoint","Next","Result",
                          "Light fraction","Reference check","Start timer","Reaction time",
                          "Return","Draining B+C"};
    const char *title=s.with_waste() ? "Emptying at Rinse + B" :
                      s.empties_at_rinse() ? "Emptying at Rinse" : titles[unsigned(s.op)];
    status=(failure.empty() ? plan.name : failure+" - Cleanup")+" - "+
           std::to_string(pc+1)+"/"+std::to_string(plan.code.size())+" "+title;
    if (stage==Stage::Stirring) {
      if (s.op==Op::Y) status="Stirring - Raising needle";
      else if (s.op==Op::X) status="Stirring - Moving X to Vial";
      else if (pc+1==plan.code.size()) status="Stirring - Returning to vial 1";
      else {
        const auto vial=plan.mapped[s.op==Op::Tray ? s.a : s.c];
        status=std::string(s.op==Op::Tray ? "Selecting" : "Stirring")+" vial "+
               std::to_string(vial)+"/12";
        if (s.op==Op::Mix && (!m.y_raised() || m.station_id()!=1 || !m.vial_indexed()))
          return abort(m,stock,"Position not confirmed");
      }
    }
    if (cycles) status+=" ("+std::to_string(cycles)+")";
    if (dose_warning) status+=" - Dose unverified at line "+std::to_string(dose_warning);
    else if (rinse_warning) status+=" - Rinse unverified at line "+std::to_string(rinse_warning);
    bool queued=false;
    switch(s.op) {
      case Op::X:
        queued=m.move_to(MT_X,s.a,station_name(s.a));
        break;
      case Op::Y: {
        if (s.a && m.station_id()!=s.b) return abort(m,stock,"Wrong X station");
        auto depths=cfg.depths;
        // A return must respect the same stir bar clearance as the draw.
        if (s.a && s.b==1) depths[0]-=returning ? vial_reduction : s.c;
        queued=m.move_to(MT_Y,s.a,s.a ? "Y down" : "Y home",false,depths);
        break;
      }
      case Op::Tray: {
        const auto vial=plan.mapped[returning ? contents.slot-1 : s.a];
        queued=m.move_to(MT_TRAY,vial,"Vial "+std::to_string(vial));
        break;
      }
      case Op::Syringe:
      case Op::Dispense: return run_stroke(m,stock,s);
      case Op::Drain: queued=m.group(waste); break;
      case Op::ReturnRoute:
      case Op::Return: return abort(m,stock,"Invalid recovery step");
      case Op::Pump:
        queued=m.volume(s.a,s.b,s.c/1000.f,cfg.rates[s.a],cfg.hz);
        break;
      case Op::Mix: queued=m.drive(MT_MIX,s.a,s.b); break;
      case Op::Wait: queued=true; break;
      case Op::Timer:
        timer_start=now; countdown=0;
        return advance();
      case Op::Await:
        status+=" "+std::to_string(countdown)+" s";
        return;
      case Op::Read: queued=m.measure(s.b,s.c+700,s.c); break;
      case Op::RequireAbove:
        if (values[s.a]<=s.b) return recover(m,stock,"Reference below measuring range",now);
        return advance();
      case Op::Fraction:
        values[s.a]=values[s.b]*s.value;
        return advance();
      case Op::Threshold: {
        const float blank=values[s.b],dyed=values[s.c];
        if (!(blank>dyed && dyed>0)) return recover(m,stock,"No indicator contrast",now);
        values[s.a]=blank/std::pow(blank/dyed,s.value);
        ++pc;
        return;
      }
      case Op::Until:
        if ((values[s.a]-values[s.b])*s.value>0) {
          if (!cycles) return recover(m,stock,"Already past endpoint",now);
          while (plan.code[pc].op!=Op::Next) ++pc;
          cycles=0;
        } else if (++cycles>s.c) return recover(m,stock,"Endpoint not reached",now);
        ++pc;
        return;
      case Op::Next: pc=s.a; return;
      case Op::Result: {
        const bool estimate=!s.a && !m.recipe_position_available();
        if (estimate) {
          if (!stroke.waiting) { stroke.waiting=true; stroke.since=now; }
          if (now-stroke.since<5000u) return;
        }
        const float source=s.a ? values[s.a] : estimate ? accepted_target : syringe_ml(cfg.refs,m.adc);
        if (!std::isfinite(source)) {
          staged="No syringe reading or accepted target";
          return advance();
        }
        // Two readings use the calibration A = intercept + slope * concentration.
        // verify() has already rejected zero, saturation and a changed sensor.
        const float result=s.b ?
            std::max(0.f,(std::log10(source/values[s.b])-plan.pivot)/plan.gain) :
            plan.offset+plan.gain*(plan.pivot-source);
        const bool outside=result<plan.low || result>plan.high;
        if (outside && s.a) return recover(m,stock,"Result outside range",now);
        char text[40];
        const bool phosphate=plan.parameter==Parameter::PO4;
        const double scale=phosphate ? 1000.0 : 100.0;
        staged_value=float(std::round(double(result)*scale)/scale);
        std::snprintf(text,sizeof(text),"%.*f %s",phosphate ? 3 : 2,double(staged_value),plan.unit.c_str());
        staged=text;
        if (estimate) staged+=" - Estimated from target";
        if (outside) staged+=" - Outside range";
        advance();
        return;
      }
    }
    if (!queued) return abort(m,stock,m.last_result);
    pending=true;
    issued=now;
  }
  bool begin(Controller &m,Stage first,uint32_t now) {
    values.fill(0);
    started=previous_poll=now;
    waiting_feedback=false;
    rinse_warning=dose_warning=0;
    accepted_target=NAN;
    sensor=pc=cycles=0;
    pending=false;
    stroke={};
    staged.clear();
    staged_value=NAN;
    failure.clear();
    return_note.clear();
    contents={};
    vial_reduction=0;
    stage=first;
    startup_steps=plan.startup_steps();
    returning=false;
    // Reserve all command slots until completion, including the ARM handshake.
    // A stop cancels the reservation. An interrupted task is never re-armed.
    awaiting_arm=!m.armed;
    if (awaiting_arm) m.arm();
    status=plan.name+(awaiting_arm ? " - Enabling motion" : " - Starting");
    m.recipe_busy=running=true;
    return true;
  }
  bool prepare_test(Controller &m,const VialStore &stock,const std::string &script,
                    const Settings &settings) {
    if (!m.idle()) { status="Wait until idle"; return false; }
    cfg=settings;
    if (!Compiler(plan,cfg).parse(script)) { status=plan.error; return false; }
    status=preflight(m,stock.get());
    if (!status.empty()) {
      status+=plan.requirements();
      if (status.size()>250) status=status.substr(0,245)+"...";
      return false;
    }
    return true;
  }
 public:
  Measurements measurements;
  bool running=false;
  std::string status="Not started";
  bool request(Controller &m,const VialStore &stock,const std::string &mode,
               const std::string &script,bool pumps_verified,const Settings &settings,uint32_t now) {
    if (running) { m.last_result="Recipe already running"; return false; }
    if (mode!="check" && mode!="run") { status="Choose check or run"; return false; }
    if (!prepare_test(m,stock,script,settings)) return false;
    if (mode=="check") {
      status="Checked "+plan.name+" - Drain B+C 10 mL each, prime tank + RO, reverse both at end"+plan.requirements();
      if (status.size()>250) status=status.substr(0,245)+"...";
      return true;
    }
    if (!m.armed) { status="Enable motion first"; return false; }
    if (!pumps_verified) { status="Confirm calibrated pumps"; return false; }
    return begin(m,Stage::Prepare,now);
  }

  bool schedule_test(Controller &m,const VialStore &stock,const std::string &script,
                     const Settings &settings,uint32_t now) {
    if (running) return false;
    return prepare_test(m,stock,script,settings) && begin(m,Stage::Prepare,now);
  }

  bool stir(Controller &m,uint32_t now) {
    if (running) return false;
    if (!m.idle() || (m.inputs&MT_WET) || !m.supports_targets()) {
      status="Check mainboard and wait until idle";
      return false;
    }
    // This internal plan cannot be uploaded. It visits physical positions,
    // independent of inventory, and never enters the water-test supply cycle.
    plan={};
    plan.name="Stirring";
    plan.code.push_back({Op::Y,0,0});
    // The magnet travels with X. Indexing the tray alone leaves it at Chamber.
    plan.code.push_back({Op::X,0,1});
    for (unsigned i=0;i<plan.mapped.size();++i) {
      plan.mapped[i]=i+1;
      plan.code.push_back({Op::Tray,0,i});
      plan.code.push_back({Op::Mix,0,20,20000,i});
    }
    plan.code.push_back({Op::Tray,0,0});
    return begin(m,Stage::Stirring,now);
  }
  void poll(Controller &m,VialStore &stock,uint32_t now) {
    if (!running) return;
    if (awaiting_arm) {
      if (!m.recipe_busy || !m.online || m.fault || (m.inputs&MT_WET) || now-started>=1500)
        return abort(m,stock,"Motion enable interrupted");
      if (!m.armed) return;
      awaiting_arm=false;
    }
    if (!m.recipe_busy || !m.online || !m.armed || m.fault || (m.inputs&MT_WET))
      return abort(m,stock,"Interrupted");
    // All API handlers and this loop execute on the ESPHome main thread.
    m.recipe_busy=false;
    // Do not charge a parked stroke against the recipe or cleanup clock.
    // Heartbeats, Stop, disarm, faults and link loss stay live throughout.
    if (waiting_feedback) started+=now-previous_poll;
    previous_poll=now;
    if (m.idle()) waiting_feedback=false;
    if (stage==Stage::Running && !failure.empty() && now-started>=600000u) abort(m,stock,"Cleanup time limit");
    else if (stage==Stage::Running && failure.empty() && !returning && now-started>=2700000u && pc<plan.code.size() &&
             (!pending || plan.code[pc].op==Op::Wait) && m.idle())
      recover(m,stock,"Time limit",now);
    else tick(m,stock,now);
    m.recipe_busy=running;
  }
};
inline Runner runner;
}  // namespace mastertronic::recipe
