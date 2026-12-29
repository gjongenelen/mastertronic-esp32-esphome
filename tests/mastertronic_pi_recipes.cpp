// Run from the repository root. Fake UART, clock and physical inputs only.
// Uses the same command framing, controller and asynchronous runner as ESPHome.
#include "../esphome/mastertronic_pi_recipe.h"
#include <algorithm>
#include <cassert>
#include <deque>
#include <fstream>
#include <iterator>
#include <iostream>

using namespace mastertronic;
using namespace mastertronic::recipe;

std::string read_file(const char *file) {
  std::ifstream input(file);
  assert(input);
  return {std::istreambuf_iterator<char>(input),{}};
}
std::string script(const std::string &id="salifert-kh") {
  auto text=read_file(("recipes/"+id+".mt").c_str());
  for (const std::string name:{"common","assay"}) {
    const auto directive="include "+name;
    const auto at=text.find(directive);
    if (at==std::string::npos) continue;
    auto lib=read_file(("recipes/"+name+".mt").c_str());
    lib.erase(lib.find_last_not_of(" \t\r\n")+1);
    text.replace(at,directive.size(),lib);
  }
  return text;
}

struct Lab {
  Settings cfg{{100,3700,800},{1617,1548,900},{8800,1050,1050,1050},2000,{1250,350,750,450}};
  Controller m;
  VialStore stock;
  Runner job;
  uint32_t now=0,active=0,until[MT_COUNT]{},last=0,pulses=0,station=0,adc=100,vial=0,reads=0;
  bool armed=false,down=false,fail_cleanup=false,wrong_sensor=false;
  bool stirring=false,refuse_arm=false;
  std::vector<unsigned> stirred;
  unsigned failed_move=0,failure_code=MT_NO_TRAVEL,starts=0;
  unsigned empty_stop=0,empty_started=0,empty_count=0,rebound=0;
  unsigned vial_delay=0,unstable_until=0,refuse_draws=0,draw_requests=0;
  unsigned drop_station=0,drop_count=0,dropped=0,restore_adc=0,restore_after=0,after_draws=0;
  unsigned original_target=0,drop_reading=65535,drop_code=MT_ADC_INVALID,drop_started=0;
  bool no_return=false,refuse_resume=false;
  int target_offset=0;
  std::vector<std::pair<unsigned,unsigned>> moves;
  unsigned crossing=26,blank=2500,dyed=1000,draws=0,tank=0,ro=0;
  unsigned sample_pulses=0,blank_pulses=0,chamber_drain_ms=0;
  unsigned drains=0,drain_start=0,drain_end=0;
  bool combined=true,refuse_empty=false,rinse_cap=true,filtered=false;
  bool titrate_cap=false;
  unsigned titrations=0;
  bool interrupt_return=false;
  unsigned refuse_bath=0,rinse_refusals=0;
  unsigned reversed=0,end_reverse=0,rinse_drives=0,rinse_fallback=0,drained=0,returned=0,returned_adc=0;
  unsigned io_fail=0,zero_read=0,recovered_read=0,return_requests=0;
  std::vector<std::pair<unsigned,unsigned>> exposures;
  std::vector<unsigned> optical,light_times,chamber_targets;
  std::vector<std::pair<unsigned,unsigned>> withdrawals,mixer;
  unsigned shallow_vial=0,short_moves=0;
  void check_return(unsigned end_adc) const {
    assert(returned==11 && return_requests==1);
    auto ul=[&](unsigned pos){return unsigned(1000*syringe_ml(cfg.refs,pos)+0.5f);};
    assert(ul(returned_adc)>ul(end_adc));
    assert(stock.get().vials[10].ul==2400+std::min(540u,ul(returned_adc)-ul(end_adc)));
  }
  std::vector<unsigned> baths;
  unsigned rinse_drain_ms=0;
  std::vector<std::pair<size_t,unsigned>> bath_starts;
  void check_rinses(size_t pairs) const {
    assert(bath_starts.size()==2*pairs);
    for (size_t i=0;i<bath_starts.size();i+=2) {
      const auto [first,before]=bath_starts[i];
      const auto [second,after]=bath_starts[i+1];
      // Only a draw and an empty stroke between fills, no Y or X travel.
      assert(first && second==first+2 && moves[first-1].first==MT_Y && moves[first-1].second==1);
      assert(moves[first].first==MT_SYR && moves[first+1].first==MT_SYR);
      assert(moves.at(second+2).first==MT_Y && !moves[second+2].second);
      // Only the bath drain uses standalone B. The empty stroke has its own B command.
      assert(after-before==unsigned(cfg.rates[MT_B]*5+.5f)*2);
    }
  }
  std::deque<uint8_t> in;
  int available() { return in.size(); }
  bool read_array(uint8_t *p,size_t n) {
    while (n--) { *p++=in.front(); in.pop_front(); } return true;
  }
  void drain(unsigned b,unsigned c) {
    assert((moves.empty() || (down && station==2)) && !drains && !starts && !tank && !ro && !draws);
    assert(b==unsigned(cfg.rates[MT_B]*10+.5f) && c==unsigned(cfg.rates[MT_C]*10+.5f));
    ++drains;
    drain_start=now;
    drain_end=now+std::max(b,c);
    until[MT_B]=now+b; until[MT_C]=now+c;
    active=MT_DRAIN_MASK;
  }
  void write_array(const uint8_t *p,size_t n) {
    assert(n==36);
    MtRx rx{};
    for (unsigned i=0;i<n;++i) assert(mt_byte(&rx,p[i])==(i==35));
    const auto &q=rx.value;
    if (armed) assert(now-last<800);
    last=now;
    for (unsigned i=0;i<MT_COUNT;++i) if (now>=until[i]) active&=~MT_BIT(i);
    MtFrame r{};
    r.op=q.op|128; r.channel=q.channel; r.session=q.session; r.seq=q.seq; r.e=now;
    switch (q.op) {
      case MT_HELLO: r.d=MT_SIGNATURE; break;
      case MT_ARM:
        if (refuse_arm) r.result=1;
        else armed=true;
        break;
      case MT_KILL: case MT_DISARM: armed=false; active=0; break;
      case MT_STATUS:
        if (drop_started && now-drop_started<600) {
          r.d=mt_move_report(MT_SYR,moves.back().second,MT_MOVING);
          break;
        }
        if (active==MT_BIT(MT_SYR) && !empty_started && station==drop_station) {
          drop_started=0;
          active=0;
          ++dropped;
          adc=drop_reading;
          // Five more missed UART polls on the previous STM32 firmware,
          // then allow its filter to report a stable measurement.
          unstable_until=now+710;
          if (!no_return) restore_after=now+500;
          if (refuse_resume) refuse_draws=1;
          r.d=mt_move_report(MT_SYR,moves.back().second,drop_code);
        } else if (restore_after && now>=restore_after) {
          adc=restore_adc;
          restore_after=0;
        }
        if (empty_started) {
          const auto elapsed=now-empty_started;
          if (elapsed>=500) adc=empty_stop;
          if (rebound && elapsed>=1000 && elapsed<1300) adc=rebound;
          r.d=mt_move_report(MT_SYR,cfg.refs[ZERO_ADC],elapsed<1100 ? MT_MOVING : MT_NO_TRAVEL);
          if (elapsed>=1300) empty_started=0;
        }
        break;
      case MT_MOVE:
        assert(armed && !active);
        // A new route replaces the last motion report, even during rebound.
        if (empty_started) { adc=empty_stop; empty_started=0; }
        moves.emplace_back(q.channel,q.a);
        if (q.channel==MT_SYR) {
          assert(q.c==unsigned(q.a==cfg.refs[ZERO_ADC]));
          if (filtered) {
            if (q.b==MT_TITRATE_COOKIE) {
              assert(titrate_cap && down && station==3 && !q.c && !q.d && !q.e && q.a<adc);
              ++titrations;
            } else assert(q.b==(q.c || q.a<adc ? MT_RECIPE_PUSH : MT_RECIPE_COOKIE));
            if (q.d && !q.e && rinse_refusals && baths.size()==refuse_bath) {
              --rinse_refusals;
              r.d=mt_move_report(q.channel,q.a,MT_ADC_INVALID);
              break;
            }
          } else assert(q.b==MT_MOVE_COOKIE);
          if (q.d || q.e) {
            assert(combined && q.c && station==2 && down);
            if (q.e) {
              assert(moves.size()==4);
              drain(q.d,q.e);
            } else {
              assert(rinse_cap && q.d==unsigned(cfg.rates[MT_B]*10+.5f));
              ++rinse_drives;
              active=MT_BIT(MT_B);
              until[MT_B]=now+q.d;
            }
            const bool refused_rinse=!q.e && rinse_refusals && baths.size()==refuse_bath;
            if ((refuse_empty && q.e) || refused_rinse) {
              if (refused_rinse) --rinse_refusals;
              unstable_until=now+500;
              r.d=mt_move_report(q.channel,q.a,MT_ADC_INVALID);
              break;
            }
          }
        }
        if (moves.size()==failed_move) {
          r.d=mt_move_report(q.channel,q.a,failure_code);
          break;
        }
        if (q.channel==MT_X) { assert(!down); station=q.a; }
        if (q.channel==MT_Y) {
          if (q.a) {
            const bool reduced=station==1 && shallow_vial && vial==shallow_vial;
            if (reduced) ++short_moves;
            assert(station && q.d==cfg.depths[station-1]-(reduced ? 100 : 0) && q.e==station);
          }
          down=q.a;
          if (station==1 && down && vial==4) unstable_until=now+vial_delay;
        }
        if (q.channel==MT_TRAY) { assert(!down && q.a); vial=q.a; }
        if (q.channel==MT_SYR) {
          assert(down);
          if (station==1 && q.c) {
            assert(!stock.get().pending && !q.d && !q.e && !returned);
            ++return_requests;
            if (interrupt_return && return_requests==1) {
              active=MT_BIT(MT_SYR);
              drop_started=now;
              drop_station=1;
              until[MT_SYR]=now+1000;
              restore_adc=adc/2;
              r.d=mt_move_report(MT_SYR,q.a,MT_MOVING);
              break;
            }
            if (!valid_adc(adc) || (!filtered && now<unstable_until)) {
              r.d=mt_move_report(MT_SYR,q.a,MT_ADC_INVALID);
              break;
            }
            returned=vial;
            returned_adc=adc;
          }
          if (q.c && empty_stop) {
            ++empty_count;
            empty_started=now;
            until[MT_SYR]=now+1100;
            active|=MT_BIT(MT_SYR);
            r.d=mt_move_report(MT_SYR,q.a,MT_MOVING);
            break;
          }
          if (station==1 && !q.c) {
            assert(vial==stock.get().pending);
            if (optical.empty()) assert(vial==stock.get().find(q.a>3000 ? "kh_reagent" : "kh_ind"));
            withdrawals.emplace_back(vial,q.a);
            ++draw_requests;
            if (refuse_draws) {
              --refuse_draws;
              unstable_until=now+350;
            }
            if (now<unstable_until) {
              r.d=mt_move_report(MT_SYR,q.a,MT_ADC_INVALID);
              break;
            }
          }
          if (drop_station==station && draws>=after_draws && dropped<drop_count && !q.c && (station!=3 || reads>=3)) {
            if (!original_target) original_target=q.a;
            assert(original_target==q.a);
            if (!restore_adc) restore_adc=(adc+q.a)/2;
            active=MT_BIT(MT_SYR);
            drop_started=now;
            until[MT_SYR]=now+1000;
            r.d=mt_move_report(MT_SYR,q.a,MT_MOVING);
            break;
          }
          if (station==1 && !q.c) ++draws;
          if (station==3) chamber_targets.push_back(q.a);
          adc=q.c ? q.a : unsigned(int(q.a)+target_offset);
        }
        r.d=mt_move_report(q.channel,q.a,(fail_cleanup && reads>=crossing+3) ? MT_NO_EDGE : MT_ARRIVED);
        break;
      case MT_PUMPS:
        assert(armed && !active && !stirring);
        if (q.channel==0x33) {
          assert(tank==1 && ro==1 && !reversed && !q.e && !q.c && !q.d);
          assert(q.a==((cfg.hz<<16)|cfg.times[0]) && q.b==cfg.times[2]);
          ++reversed;
          until[MT_STEP]=now+cfg.times[0]; until[MT_A]=now+cfg.times[2];
          end_reverse=std::max(until[MT_STEP],until[MT_A]);
        } else if (q.channel==MT_BIT(MT_B)) {
          assert(!q.a && !q.b && !q.d && !q.e && down && station==2);
          ++rinse_fallback;
          until[MT_B]=now+q.c;
        } else if (q.channel==MT_DRAIN_MASK) {
          assert(!q.a && !q.b && !q.e);
          if (!tank) drain(q.c,q.d);
          else {
            assert(!drained && q.c==unsigned(cfg.rates[MT_B]*20+.5f) &&
                   q.d==unsigned(cfg.rates[MT_C]*26+.5f));
            ++drained;
            until[MT_B]=now+q.c; until[MT_C]=now+q.d;
          }
        } else if (q.channel==9) {
          assert(drains==1 && now>=drain_end && !tank && !ro && !starts && !draws);
          assert(job.status.find("Priming tank + C")!=std::string::npos);
          assert(q.a==((cfg.hz<<16)|cfg.times[0]) && !q.b && !q.c && !q.e);
          assert(q.d==cfg.times[0]+cfg.times[1]);
          until[MT_STEP]=now+cfg.times[0]; until[MT_C]=now+q.d; tank++;
        } else {
          assert(tank==1 && now>=until[MT_C] && !ro && !starts && !draws);
          assert(job.status.find("Priming RO + B")!=std::string::npos);
          assert(!q.a && !q.d && !q.e);
          assert(q.channel==6 && q.b==cfg.times[2] && q.c==cfg.times[2]+cfg.times[3]);
          until[MT_A]=now+q.b; until[MT_B]=now+q.c; ro++;
        }
        active=q.channel&MT_PUMP_MASK;
        break;
      case MT_START:
        assert(armed && !active && q.channel<=MT_LED);
        if (stirring) {
          assert(!down && station==1 && vial && q.channel==MT_MIX && q.a==20000 && q.b==20);
          stirred.push_back(vial);
        } else assert(tank==1 && ro==1 && now>=until[MT_B] && now>=until[MT_C] && !reversed);
        ++starts;
        if (q.channel==MT_MIX) mixer.emplace_back(q.b,q.a);
        if (q.channel==MT_LED) exposures.emplace_back(q.b,q.a);
        if (q.channel==MT_B) rinse_drain_ms+=q.a;
        if (q.channel==MT_A) {
          baths.push_back(q.a);
          if (station==2 && down) bath_starts.emplace_back(moves.size(),rinse_drain_ms);
        }
        if (q.channel==MT_C) chamber_drain_ms+=q.a;
        active=MT_BIT(q.channel); until[q.channel]=now+q.a;
        if (q.channel==MT_STEP) {
          assert(q.b==1 && q.c>0);
          pulses=q.c;
          sample_pulses+=pulses;
        }
        break;
      case MT_LIGHT_READ:
        assert(active==MT_BIT(MT_LED));
        if (!reads) blank_pulses=sample_pulses;
        assert(q.a==MT_LIGHT_DIAG_COOKIE);
        r.d=(wrong_sensor && reads ? 0x39340000 : 0x29500000) |
             (!optical.empty() ? optical.at(reads) :
              reads==0 ? blank : reads==1 ? dyed : reads>=crossing+2 ? 2000 : 1100);
        light_times.push_back(now);
        ++reads;
        if (reads==io_fail) r.result=MT_IO_ERR;
        if (reads==zero_read) r.d&=0xffff0000u;
        break;
      case MT_STOP:
        assert(q.channel==MT_LED);
        active=0;
        break;
      default: assert(q.op==MT_LINE);
    }
    r.a=active|(armed ? MT_ARMED : 0);
    if (q.op==MT_LIGHT_READ && reads==recovered_read) r.a|=MT_LIGHT_DEFAULTS<<MT_LIGHT_DIAG_SHIFT;
    if (q.op==MT_LIGHT_READ && reads==zero_read) r.a|=MT_LIGHT_DISABLED<<MT_LIGHT_DIAG_SHIFT;
    r.b=MT_SYR_FEEDBACK|MT_JOG_CAP|MT_ADC_STABLE|MT_DOWN_CAP|MT_DEPTH_CAP|(station<<MT_STATION_SHIFT)|
       (vial ? MT_INDEXED : 0)|(down ? MT_DOWN_REACHED|MT_Y_LOCK|MT_Y_SW : 0)|(adc<<16);
    if (filtered || empty_started || now<unstable_until || !valid_adc(adc)) r.b&=~MT_ADC_STABLE;
    if (combined && q.op==MT_HELLO) r.b|=MT_DRAIN_CAP;
    r.c=q.op==MT_HELLO ? (rinse_cap && combined && q.e==MT_RINSE_COOKIE ?
                                (filtered && (q.b&MT_RECIPE_REQUEST) ? MT_RECIPE_COOKIE : MT_RINSE_COOKIE) : MT_MOVE_COOKIE) : pulses;
    if (q.op==MT_HELLO && r.c==MT_RECIPE_COOKIE && titrate_cap && (q.b&MT_TITRATE_REQUEST))
      r.c=MT_TITRATE_COOKIE;
    mt_pack(&r);
    const auto bytes=reinterpret_cast<uint8_t*>(&r);
    in.insert(in.end(),bytes,bytes+n);
  }
  void tick() { now+=5; m.poll(this,now); job.poll(m,stock,now); }
  void settle() { for(unsigned i=0;i<30;i++) tick(); }
  explicit Lab(bool overlap=true,bool rinse=true,bool recipe=false,bool titrate=false)
      :combined(overlap),rinse_cap(rinse),filtered(recipe),titrate_cap(titrate) {
    m.connect(123); settle(); assert(m.idle());
  }
  void prepare(unsigned indicator=4,unsigned titrant=11) {
    assert(stock.set(m,indicator,"kh_ind",2));
    assert(stock.set(m,titrant,"kh_reagent",4));
    m.arm(); settle(); assert(m.armed);
  }
  bool start(const std::string &text,bool verified=true) {
    return job.request(m,stock,"run",text,verified,cfg,now);
  }
  void finish() {
    while (job.running && now<4200000) tick();
    settle();
    std::cout<<job.status<<" at "<<now<<" ms\n";
    assert(!job.running && !m.armed && !m.recipe_busy && !active);
    if (reversed && job.status.find("Inspect")==std::string::npos) assert(now>=end_reverse);
  }
};

static void scheduled_tasks() {
  Lab l;
  l.stirring=true;
  l.down=true;
  l.station=3;  // A test usually leaves the stirrer at Chamber.
  l.vial=5;
  l.settle();
  assert(l.stock.set(l.m,3,"mg_rs_a",12.5f));
  const auto saved=l.stock.get().summary();
  assert(l.job.measurements.save(Parameter::Mg,1218.88f));
  assert(l.job.stir(l.m,l.now));
  assert(!l.m.armed && l.m.recipe_busy);
  assert(!l.job.stir(l.m,l.now) && !l.m.drive(MT_A,1,100));
  l.finish();
  assert(l.job.status=="Stirring complete - 12 vials");
  assert(l.moves.size()==15 && l.moves[0].first==MT_Y && !l.moves[0].second);
  assert(l.moves[1].first==MT_X && l.moves[1].second==1);
  assert(l.stirred.size()==12 && l.starts==12 && l.now>=240000 && l.now<250000);
  for (unsigned i=0;i<12;i++) {
    assert(l.stirred[i]==i+1 && l.moves[i+2].first==MT_TRAY && l.moves[i+2].second==i+1);
  }
  assert(l.vial==1 && l.station==1 && !l.down && !l.draws && !l.reads && !l.reversed);
  assert(l.stock.get().summary()==saved && l.job.measurements.values[unsigned(Parameter::Mg)]==1218.88f);

  // Reuse the same controller for a scheduled test. No manual ARM or stale
  // maintenance steps, and the complete fluid cycle must run exactly once.
  l.stirring=false;
  l.moves.clear(); l.starts=0;
  assert(!l.job.schedule_test(l.m,l.stock,script(),l.cfg,l.now));
  l.settle();
  assert(!l.m.armed && !l.drains);
  assert(l.stock.set(l.m,4,"kh_ind",2) && l.stock.set(l.m,11,"kh_reagent",4));
  assert(l.job.schedule_test(l.m,l.stock,script(),l.cfg,l.now));
  assert(!l.job.stir(l.m,l.now));
  l.finish();
  assert(l.tank==1 && l.ro==1 && l.drains==1 && l.reversed==1 && l.reads==29);
  assert(l.job.status.find("dKH")!=std::string::npos);

  // An indexed tray does not prove that the magnet is still under it.
  Lab lost_x;
  lost_x.stirring=true;
  assert(lost_x.job.stir(lost_x.m,lost_x.now));
  lost_x.settle();
  assert(lost_x.active==MT_BIT(MT_MIX) && lost_x.vial==1);
  lost_x.station=0;
  lost_x.finish();
  assert(lost_x.starts==1 && lost_x.job.status=="Stirring stopped - Position not confirmed");

  for (unsigned reason=0;reason<7;++reason) {
    Lab interrupted;
    interrupted.stirring=true;
    interrupted.refuse_arm=reason==0;
    if (reason==1) interrupted.failed_move=2;
    assert(interrupted.job.stir(interrupted.m,interrupted.now));
    if (reason==2) { interrupted.tick(); interrupted.m.disarm(); }
    if (reason>2) {
      interrupted.settle();
      assert(interrupted.active==MT_BIT(MT_MIX));
      if (reason==3) interrupted.m.disarm();
      if (reason==4) interrupted.m.stop();
      if (reason==5) interrupted.m.wifi_lost();
      if (reason==6) interrupted.m.inputs|=MT_WET;
    }
    interrupted.finish();
    assert(interrupted.job.status.find("Stirring stopped")==0);
    assert(interrupted.starts==(reason>2 ? 1u : 0u));
    assert(!interrupted.drains && !interrupted.tank && !interrupted.ro && !interrupted.reversed);
  }
}

static void supply_cycle() {
  const std::string custom="recipe Uploaded\nbegin\npump sample 1\npump a 1\n";
  const std::string old="recipe Legacy\nbegin\nprime ro\nprime tank\npump sample 1\nprime ro\npump a 1\n";
  for (const auto &source:{custom,old,script()}) {
    Lab l;
    l.cfg.times={58000,2000,20000,5000};
    l.cfg.hz=5000;
    l.cfg.rates={7778,662,1470,1470};
    l.prepare();
    assert(l.job.request(l.m,l.stock,"check",source,false,l.cfg,l.now));
    assert(l.job.status.find("prime tank + RO")!=std::string::npos);
    l.settle();
    assert(!l.active && !l.drains && !l.starts && !l.tank && !l.ro && l.moves.empty());
    assert(l.start(source));
    while (!l.tank && l.now<30000) l.tick();
    assert(l.drains==1 && l.tank==1 && !l.ro && !l.down && l.active==9);
    while (l.now<l.until[MT_STEP]+100) l.tick();
    assert(l.active==MT_BIT(MT_C) && !l.ro && !l.starts);
    while (!l.ro && l.now<91000) l.tick();
    assert(l.ro==1 && l.active==6 && !l.starts);
    while (l.now<l.until[MT_A]+100) l.tick();
    assert(l.active==MT_BIT(MT_B) && !l.starts);
    l.finish();
    assert(l.tank==1 && l.ro==1 && l.reversed==1 && !l.drained);
    if (source==custom || source==old) {
      assert(l.moves.empty() && l.sample_pulses==7778 && l.baths==std::vector<unsigned>{662});
      assert(l.starts==2);
    } else assert(l.reads==29 && l.job.status.find("dKH")!=std::string::npos);
  }
  for (unsigned line:{0u,1u}) {
    Lab bad;
    bad.prepare();
    bad.cfg.times[line*2]=60000;
    bad.cfg.times[line*2+1]=1;
    assert(!bad.job.request(bad.m,bad.stock,"check",custom,false,bad.cfg,bad.now));
    assert(!bad.start(script()));
    bad.settle();
    assert(!bad.drains && !bad.tank && !bad.ro && !bad.active && bad.moves.empty());
    for (unsigned reason=0;reason<3;reason++) {
      Lab l;
      l.prepare(); assert(l.start(custom));
      while (!(line ? l.ro : l.tank) && l.now<20000) l.tick();
      assert(l.active==(line ? 6u : 9u));
      if (!reason) l.m.stop();
      else if (reason==1) l.m.disarm();
      else l.until[line ? MT_B : MT_C]=l.now+50;
      l.finish();
      assert(!l.starts && !l.reversed && l.tank==1 && l.ro==line);
      assert(l.job.status.find("Stopped while priming")==0);
    }
  }
  // A recoverable failure replaces the recipe body but keeps the original
  // supply cycle. A new request on the same runner starts from scratch.
  Lab repeat;
  repeat.prepare();
  repeat.zero_read=1;
  const std::string read="recipe Retry\nbegin\nprime ro\nread blank red 900\n";
  assert(repeat.start(read));
  repeat.finish();
  assert(repeat.job.status.find("Cleanup complete")!=std::string::npos);
  assert(repeat.drains==1 && repeat.tank==1 && repeat.ro==1 && repeat.reversed==1);
  repeat.drains=repeat.tank=repeat.ro=repeat.reversed=repeat.starts=0;
  repeat.moves.clear();
  repeat.cfg.times={900,0,1100,0};
  repeat.m.arm(); repeat.settle();
  assert(repeat.start(custom));
  repeat.finish();
  assert(repeat.drains==1 && repeat.tank==1 && repeat.ro==1 && repeat.reversed==1);
  assert(repeat.job.status=="Uploaded - Complete");
  std::cout<<"Timed supply cycle passed: actual line times, uploads, old directives, drain tails and interrupts\n";
}

static void marine_recipes() {
  struct Case {
    const char *id;
    Parameter parameter;
    // Deliberately nonconsecutive physical vial assignments.
    std::vector<std::string> slots;
    std::vector<unsigned> charges;
    unsigned sample_ul,reference,level,steps,timer,settle;
    float result;
  };
  const Case assays[]={
    {"api-ca",Parameter::Ca,{"ca_api_1","ca_api_2"},{460,620,520},4800,2000,440,20,0,0,402.4f},
    {"red-sea-mg",Parameter::Mg,{"mg_rs_a","mg_rs_b","mg_rs_c"},{520,500,510,510,600},
      3800,2000,600,30,0,0,1300.f},
    {"red-sea-po4",Parameter::PO4,{"po4_rs_a","po4_rs_b"},{350,120},10800,4000,3200,0,885000,28000,.053f},
    {"api-no3-marine",Parameter::NO3,{"no3_api_1","no3_api_2"},{460,460},4800,4000,1000,0,270000,35000,10.97f}
  };
  const unsigned pos[]={9,3,7};
  for (const auto &a:assays) {
    const bool nitrate=a.parameter==Parameter::NO3;
    const auto src=script(a.id);
    auto prepare=[&](Lab &l){
      Plan p;
      assert(Compiler(p,l.cfg).parse(src) && p.parameter==a.parameter && p.slots==a.slots);
      assert(!l.job.request(l.m,l.stock,"check",src,false,l.cfg,l.now));
      for (size_t i=0;i<a.slots.size();i++) {
        unsigned total=0;
        for (size_t k=i;k<a.charges.size();k++)
          if (k==i || i+1==a.slots.size()) total+=a.charges[k];
        assert(p.required[i]==total);
        assert(l.stock.set(l.m,pos[i],a.slots[i],20));
      }
      if (nitrate) {
        l.shallow_vial=pos[1];
        auto bad=l.cfg;
        bad.depths[0]=100;
        assert(!l.job.request(l.m,l.stock,"check",src,false,bad,l.now));
      }
      assert(l.job.request(l.m,l.stock,"check",src,false,l.cfg,l.now));
      assert(!l.starts && !l.draws && l.moves.empty() && !l.job.running);
      l.job.measurements.values.fill(7.f);
      l.optical={a.reference,a.level};
      if (a.steps) {
        // Equality continues. The last count is the first below target.
        l.optical.resize(a.steps+1,a.level);
        l.optical.push_back(a.level-1);
      }
      l.m.arm(); l.settle();
    };
    Lab l(true,true,true,true);
    prepare(l);
    assert(l.start(src));
    unsigned timer_start=0;
    while (l.job.running && l.now<2700000) {
      l.tick();
      if (l.job.status.find("Start timer")!=std::string::npos) timer_start=l.now;
    }
    l.finish();
    assert(l.titrations==a.steps);
    assert(l.job.status.find("Stopped")==std::string::npos && !l.down && !l.stock.get().pending);
    assert(l.drains==1 && l.tank==1 && l.ro==1 && l.reversed==1);
    l.check_rinses(a.slots.size()+1);
    assert(l.blank_pulses==(22000+a.sample_ul)*8800/1000);
    assert(l.sample_pulses==(55000+a.sample_ul)*8800/1000);
    assert(l.withdrawals.size()==a.charges.size());
    unsigned remaining[]={20000,20000,20000};
    for (size_t i=0;i<a.charges.size();++i) {
      const auto slot=std::min(i,a.slots.size()-1);
      assert(l.withdrawals[i].first==pos[slot]);
      assert(l.withdrawals[i].second==panel::syringe_target(l.cfg.refs,a.charges[i]/1000.f));
      remaining[slot]-=a.charges[i];
    }
    if (a.steps) {
      assert(l.return_requests==1 && l.returned==pos[a.slots.size()-1]);
      remaining[a.slots.size()-1]+=a.charges.back()-a.steps*10;
    } else {
      assert(!l.return_requests && timer_start);
      const auto elapsed=l.light_times.back()-timer_start;
      assert(elapsed>=a.timer+a.settle && elapsed<a.timer+a.settle+1000);
    }
    for (size_t i=0;i<a.slots.size();i++) assert(l.stock.get().vials[pos[i]-1].ul==remaining[i]);
    assert(l.short_moves==unsigned(nitrate) && l.reads==l.optical.size());
    for (auto led:l.exposures) assert(led.first==(nitrate ? 2u : 1u));
    if (nitrate) {
      assert(std::count(l.mixer.begin(),l.mixer.end(),std::make_pair(33u,30000u))==8);
      assert(std::count(l.mixer.begin(),l.mixer.end(),std::make_pair(20u,30000u))==2);
    }
    if (a.parameter==Parameter::Mg) {
      assert(std::count(l.mixer.begin(),l.mixer.end(),std::make_pair(20u,15000u))==5);
      for (unsigned i=0;i<5;i++)
        assert(l.chamber_targets.at(i)==panel::syringe_target(l.cfg.refs,(400-100*i)/1000.f));
    }
    for (unsigned i=0;i<parameter_count;i++)
      assert(l.job.measurements.values[i]==(i==unsigned(a.parameter) ? a.result : 7.f));

    Lab failed(true,true,true);
    prepare(failed);
    failed.zero_read=2;
    assert(failed.start(src));
    failed.finish();
    assert(failed.job.status.find("Zero light reading - Cleanup complete")!=std::string::npos);
    assert(failed.reversed==1 && failed.drained && !failed.stock.get().pending);
    assert(failed.returned==(a.steps ? pos[a.slots.size()-1] : 0));
    assert(failed.job.measurements.values[unsigned(a.parameter)]==7.f);
    if (a.parameter==Parameter::Ca) {
      Lab low;
      prepare(low); low.optical[0]=600;
      assert(low.start(src)); low.finish();
      assert(low.draws==2 && !low.return_requests && low.reads==1 && low.drained && low.reversed);
      assert(low.job.status.find("Reference below measuring range")!=std::string::npos);
    }
    if (nitrate) {
      // Interrupt an uploaded variant while the second charge is still in
      // the syringe. The simulator verifies both shortened vial visits.
      auto extra=src;
      extra.insert(extra.find("y down\nsyringe 0\ncall stir_30"),"read early green 1000\n");
      Lab interrupted(true,true,true);
      prepare(interrupted);
      interrupted.zero_read=2;
      assert(interrupted.start(extra)); interrupted.finish();
      assert(interrupted.returned==pos[1] && interrupted.short_moves==2 && interrupted.reversed);
    }
    if (!a.steps) {
      Lab clear;
      prepare(clear); clear.optical[1]=a.reference;
      assert(clear.start(src)); clear.finish();
      assert(clear.job.measurements.values[unsigned(a.parameter)]==0);
      Lab high;
      prepare(high); high.optical[1]=1;
      assert(high.start(src)); high.finish();
      assert(high.job.status.find("Result outside range - Cleanup complete")!=std::string::npos);
      assert(high.job.measurements.values[unsigned(a.parameter)]==7.f && high.reversed);
    }
  }
}

int main() {
  scheduled_tasks();
  supply_cycle();
  marine_recipes();
  auto kh=script();
  Lab a;
  Plan p;
  if (!Compiler(p,a.cfg).parse(kh)) { std::cerr<<p.error<<"\n"; return 1; }
  const auto draw=std::find_if(p.code.begin(),p.code.end(),[](const Step &s) {
    return s.op==Op::Syringe && s.a;
  });
  assert(draw!=p.code.end() && draw->a==800 && draw->c==2 && !draw->b);
  const auto rinse_line=std::to_string(draw->line);
  const unsigned empty_commands=std::count_if(p.code.begin(),p.code.end(),[](const Step &s) {
    return (s.op==Op::Syringe && !s.a) || s.op==Op::Return;
  });
  assert(empty_commands==10);
  assert(p.parameter==Parameter::KH);
  assert(std::count_if(p.code.begin(),p.code.end(),[](const Step &s) {
    return s.op==Op::Return;
  })==1);
  {
    Plan legacy;
    assert(Compiler(legacy,a.cfg).parse("recipe Legacy\nbegin\nread blank red 1000\n"
                                      "result dKH blank 2500 1 7 0 15"));
    assert(legacy.parameter==Parameter::KH);
    Measurements history;
    for (auto v:history.values) assert(std::isnan(v));
    const char *names[]={"kh dKH","ca mg/L","mg mg/L","no3 mg/L","po4 mg/L"};
    const float results[]={6.83f,420.f,1350.f,0.f,0.043f};
    for (unsigned i=0;i<parameter_count;i++) {
      Lab l;
      l.job.measurements=history;
      const auto source=std::string("recipe Values\nbegin\nread blank red 1000\nresult ")+
          names[i]+" blank 2500 1 "+std::to_string(results[i])+" 0 2000\n";
      l.prepare();
      assert(l.job.request(l.m,l.stock,"check",source,false,l.cfg,l.now));
      assert(std::isnan(l.job.measurements.values[i]));
      assert(l.start(source));
      while (l.job.running && !l.reversed && l.now<60000) l.tick();
      assert(l.reversed && std::isnan(l.job.measurements.values[i]));
      l.finish();
      history=l.job.measurements;
      for (unsigned j=0;j<parameter_count;j++)
        assert(j<=i ? history.values[j]==results[j] : std::isnan(history.values[j]));
    }
    for (bool interrupt:{false,true}) {
      Lab l;
      l.job.measurements=history;
      l.prepare();
      if (!interrupt) l.dyed=l.blank;
      assert(l.start(kh));
      if (interrupt) {
        while (l.job.running && !l.returned && l.now<1800000) l.tick();
        assert(l.returned==11);
        l.m.stop();
      }
      l.finish();
      assert(l.job.measurements.values==history.values);
    }
    std::cout<<"KH, Ca, Mg, NO3 and PO4 passed: distinct results, zero vs unknown, check, recovery and stop\n";
  }
  const auto line_for=[&](const std::string &instruction) {
    auto offset=kh.find(instruction);
    assert(offset!=std::string::npos);
    return std::to_string(1+std::count(kh.begin(),kh.begin()+offset,'\n'));
  };
  const auto vial_line=line_for("syringe $amount");
  const auto dispense_line=line_for("dispense 0.010");
  assert(p.startup_steps()==5 && p.pumps);
  assert(p.required[0]==220 && p.required[1]==1600);
  assert(!p.bind(a.stock.get()).empty());
  assert(!a.stock.set(a.m,0,"bad",1) && !a.stock.set(a.m,13,"bad",1));
  assert(!a.stock.set(a.m,4,"bad!",1) && !a.stock.set(a.m,6,"test",20.1));
  assert(a.stock.set(a.m,4,"kh_ind",2));
  assert(!a.stock.set(a.m,3,"kh_ind",3));
  assert(a.stock.set(a.m,11,"kh_reagent",1.599f));
  assert(p.bind(a.stock.get())=="Not enough kh_reagent");
  assert(a.stock.set(a.m,11,"kh_reagent",1.600f));
  assert(p.bind(a.stock.get()).empty());
  for (auto bad:{"x chamber","wait 0","pump sample -1","prime invalid","y down",
                 "await","timer 50","timer 50\ntimer 100\nawait","timer 1800001\nawait",
                 "y home\nx chamber\ny down shorter 100\ny home",
                 "fraction goal missing 0.1","read a red 1000\nfraction a a 0.3",
                 "read a red 1000\nfraction goal a 1","require_above missing 1",
                 "read a red 1000\nread b green 1000\nresult ca mg/L absorbance a b 0 1 0 5",
                 "read a red 1000\nread b red 1000\nresult po4 mg/L absorbance a b 0 0 0 5",
                 "read a red 1000\nresult po4 mg/L absorbance a a 0 1 0 5",
                 "y home\nx chamber\ny down\nsyringe 0 drain\ny home",
                 "y home\nx rinse\ny down\nsyringe 0.1 drain\ny home",
                 "return","drain","return_remaining","return_remaining kh_ind",
                 "read a red 1000\nresult ca dKH a 1 1 1 0 2",
                 "read a red 1000\nresult bad mg/L a 1 1 1 0 2",
                 "call nope","read v red 10","dispense 1","result dKH unknown 1 1 0 0 5",
                 "y home\nx vial\ny down","wait 100\nend","read v red 900\nuntil v above v 2\nend"}) {
    assert(!Compiler(p,a.cfg).parse(std::string("recipe Bad\nbegin\n")+bad));
  }
  assert(!Compiler(p,a.cfg).parse("recipe Cycle\nblock recursive\ncall recursive\nend\nbegin\ncall recursive"));
  // Every rinse, including recovery, uses the same two baths. Inspect
  // both the expanded order and the actual commands on the simulated bus.
  {
    Plan rinse;
    const auto common=read_file("recipes/common.mt");
    assert(Compiler(rinse,a.cfg).parse("recipe Test\n"+common+"\nbegin\ny home\nx rinse\ncall rinse_needle"));
    size_t i=2;
    const auto pump=[&](unsigned channel,unsigned amount) {
      unsigned ul=0;
      while (i<rinse.code.size() && rinse.code[i].op==Op::Pump) {
        const auto &s=rinse.code[i++];
        assert(s.a==channel && s.b==1);
        ul+=s.c;
      }
      assert(ul==amount);
    };
    pump(MT_B,10000);
    assert(rinse.code.at(i).op==Op::Y && rinse.code[i++].a==1);
    for (unsigned round=0;round<2;++round) {
      pump(MT_A,7000);
      assert(rinse.code.at(i).op==Op::Syringe && rinse.code[i++].a==800);
      assert(rinse.code.at(i).op==Op::Wait && rinse.code[i++].a==5000);
      pump(MT_B,10000);
      assert(rinse.code.at(i++).with_waste());
    }
    assert(rinse.code.at(i).op==Op::Y && !rinse.code[i++].a);
    assert(i==rinse.code.size());
    assert(Compiler(rinse,a.cfg).parse("recipe Single\n"+common+"\nbegin\ny home\nx rinse\ncall rinse_stroke 1 0.400"));
    assert(!Compiler(rinse,a.cfg).parse("recipe Bad\n"+common+"\nbegin\ny home\nx rinse\ncall rinse_bath 1 0.400"));
    for (bool paired:{false,true}) {
      Lab l(true,paired);
      l.prepare();
      assert(l.start("recipe Wash\n"+common+"\nbegin\ny home\nx rinse\ncall rinse_needle"));
      l.finish();
      assert(l.baths==std::vector<unsigned>(2,7350) && l.tank==1 && !l.chamber_drain_ms && !l.drained);
      l.check_rinses(1);
      assert(l.rinse_drives==(paired ? 2u : 0u) && l.rinse_fallback==(paired ? 0u : 2u));
      assert(l.reversed==1 && !l.down && l.adc==100);
    }
  }
  auto wrong=kh;
  wrong.replace(wrong.find("require rinse home"),18,"require chamber down");
  assert(!Compiler(p,a.cfg).parse(wrong));
  assert(a.job.request(a.m,a.stock,"check",kh,false,a.cfg,a.now));
  assert(!a.armed && !a.job.running && !a.tank && !a.draws);
  assert(!a.start(kh));
  // Reproduce a restart with Y down and no station, and the reported 146 ADC
  // reading with a saved zero of 95. No manual homing or emptying is required.
  for (unsigned initial:{95u,146u,184u,3710u}) {
    Lab l;
    l.cfg.refs={95,3710,790};
    l.cfg.depths={1617,1628,900};
    l.down=initial!=146;
    l.adc=initial;
    l.prepare();
    assert(l.m.adc==initial && !l.m.station_id());
    assert(l.job.request(l.m,l.stock,"check",kh,false,l.cfg,l.now));
    l.settle();
    assert(!l.job.running && l.moves.empty() && !l.starts && !l.tank && !l.ro && !l.drains);
    assert(l.start(kh));
    while (l.job.running && l.moves.size()<6 && l.now<20000) l.tick();
    const decltype(l.moves) expected={{MT_Y,0},{MT_X,2},{MT_Y,1},{MT_SYR,95},{MT_Y,0},{MT_X,3}};
    assert(l.moves==expected && !l.down && l.adc==95);
    assert(l.drains==1 && l.now>=l.drain_end);
    assert(!l.draws && !l.stock.get().pending && !l.starts && l.tank==1 && l.ro==1);
    l.m.disarm(); l.finish();
  }
  // The actual pump rates differ. B and C share one start and the next
  // step must wait for the slower channel, whichever one that is.
  const std::string startup="recipe Startup\nbegin\ny home\nx rinse\ny down\nsyringe 0\ny home\n";
  for (bool overlap:{false,true}) for (bool slower_b:{false,true}) {
    Lab l(overlap);
    l.cfg.rates={7700,668,953,935};
    if (!slower_b) std::swap(l.cfg.rates[MT_B],l.cfg.rates[MT_C]);
    l.prepare();
    assert(!l.start(startup,false) && !l.drains && l.moves.empty());
    assert(l.start(startup));
    while (l.job.running && !l.drains && l.now<2000) l.tick();
    assert(l.drains==1 && l.active==MT_DRAIN_MASK && l.moves.size()==(overlap ? 4 : 3));
    while (l.now-l.drain_start<9400) l.tick();
    assert(l.active==MT_BIT(slower_b ? MT_B : MT_C) && l.down && !l.starts);
    l.finish();
    assert(l.drains==1 && l.now>=l.drain_end && l.drain_end-l.drain_start==9530);
    assert(l.job.status=="Startup - Complete" && !l.down && !l.starts && l.ro==1 && l.tank==1);
    assert(l.m.calibration_run()=="No completed single run");
  }
  {
    Lab l;
    l.refuse_empty=true;
    l.prepare(); assert(l.start(startup)); l.finish();
    assert(l.moves.size()==6 && l.moves[3]==l.moves[4] && l.drains==1);
    assert(!l.down && l.job.status=="Startup - Complete");
  }
  for (unsigned ch:{MT_B,MT_C}) {
    Lab l;
    l.prepare(); assert(l.start(kh));
    while (l.job.running && !l.drains && l.now<2000) l.tick();
    assert(l.drains==1);
    l.until[ch]=l.now+50;
    l.finish();
    assert(l.job.status.find("Stopped")==0 && !l.starts && !l.ro && !l.tank && !l.draws);
  }
  for (unsigned ch:{MT_B,MT_C}) {
    Lab l;
    l.cfg.rates[ch]=0;
    l.prepare();
    assert(!l.start(startup) && !l.drains && l.moves.empty());
  }
  for (bool stop:{false,true}) {
    Lab l;
    l.prepare(); assert(l.start(kh));
    while (l.job.running && !l.drains && l.now<2000) l.tick();
    assert(l.drains && l.active==MT_DRAIN_MASK);
    if (stop) l.m.stop();
    else l.m.disarm();
    l.finish();
    assert(l.job.status.find("Stopped")==0 && !l.starts && !l.ro && !l.tank && !l.draws);
  }
  for (unsigned failed:{1u,2u,3u,5u}) {
    Lab l;
    l.adc=1461; l.down=true; l.failed_move=failed;
    l.prepare();
    assert(l.start(kh)); l.finish();
    assert(l.moves.size()==failed && l.job.status.find("No travel")!=std::string::npos);
    assert(!l.starts && !l.tank && !l.ro && !l.draws && !l.stock.get().pending);
    assert(l.stock.get().vials[3].ul==2000 && l.stock.get().vials[10].ul==4000);
  }
  for (unsigned code:{MT_CANCELLED,MT_UNEXPECTED_CONTACT}) {
    Lab l;
    l.adc=146; l.failed_move=4; l.failure_code=code;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.moves.size()==4 && l.job.status.find(move_result(code))!=std::string::npos);
    assert(!l.tank && !l.ro && !l.draws && !l.starts);
  }
  // Interrupt the first 0.800 mL draw before the blank reading.
  // A short stop after 600 ms at 395 should finish the original target.
  // A completely motionless rinse or a crossed target must not be replayed.
  for (unsigned code:{MT_NO_TRAVEL,MT_OUTSIDE_TARGET,MT_ADC_INVALID,MT_TIME_LIMIT}) {
    for (unsigned rest:{95u,395u,3756u,3920u}) {
      Lab l;
      l.cfg.refs={95,3710,790};
      l.cfg.depths={1617,1628,900};
      l.drop_station=2; l.drop_count=1; l.drop_code=code;
      l.restore_adc=l.drop_reading=rest;
      l.prepare(); assert(l.start(kh)); l.finish();
      assert(l.job.status.find("Salifert KH - 8.0")==0 && l.dropped==1);
      assert(!l.down && l.tank==1 && l.ro==1 && l.draws==3 && !l.stock.get().pending);
      auto first=std::find(l.moves.begin(),l.moves.end(),std::make_pair(unsigned(MT_SYR),3756u));
      assert(first!=l.moves.end() && first+1!=l.moves.end());
      const bool resumed=rest==395 ? code!=MT_TIME_LIMIT : rest==95 && code==MT_ADC_INVALID;
      assert((first[1]==*first)==resumed);
      const bool warning=l.job.status.find("Rinse unverified at line "+rinse_line)!=std::string::npos;
      assert(warning==(!resumed && (code==MT_TIME_LIMIT || rest!=3756)));
    }
  }
  std::cout<<"KH first rinse passed: short rinse, no travel, dropout, coasting, overshoot, timeout\n";
  // Repeat the full script with a physical end stop above the calibrated
  // zero, including subsequent reagent draws, rinses and the final cleanup.
  for (unsigned rest:{146u,184u,187u,240u}) {
    Lab l;
    l.cfg.refs={95,3710,790};
    l.adc=rest==240 ? 1461 : 146; l.empty_stop=rest; l.down=true;
    l.rebound=239;
    l.prepare();
    assert(l.start(kh)); l.finish();
    assert(l.job.status.find("Salifert KH - 8.0")==0 && l.draws==3);
    assert(l.empty_count==empty_commands && !l.down && l.m.adc==rest && l.cfg.refs[ZERO_ADC]==95);
    assert(l.stock.get().vials[3].ul==1780); l.check_return(rest);
  }
  // During the last bath before titration the STM32 may accept B but
  // refuse the plunger before it starts. B runs for 9530 ms. The needle
  // must still be at Rinse when the *same* empty stroke is retried.
  {
    Lab l;
    l.cfg.rates={7700,668,953,935};
    l.refuse_bath=4; l.rinse_refusals=1;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(!l.rinse_refusals && l.rinse_drives==7 && l.baths.size()==6);
    const auto empty=l.bath_starts.at(3).first+1;
    assert(l.moves.at(empty)==std::make_pair(unsigned(MT_SYR),unsigned(l.cfg.refs[ZERO_ADC])));
    assert(l.moves.at(empty+1)==l.moves.at(empty) && l.moves.at(empty+2).first==MT_Y);
    assert(l.draw_requests==3 && l.draws==3 && l.stock.get().vials[10].ul==2940);
    assert(l.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 11");
  }
  // With the new board B only runs on accepted strokes. Never require
  // MT_ADC_STABLE, even during the first charge and the final vial return.
  for (bool titrate:{false,true}) for (bool partial_return:{false,true}) {
    Lab l(true,true,true,titrate);
    assert(l.m.supports_recipe_strokes());
    l.refuse_bath=4; l.rinse_refusals=8;
    l.interrupt_return=partial_return;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.titrations==(titrate ? l.crossing : 0));
    assert(!l.rinse_refusals && l.rinse_drives==6 && l.baths.size()==6);
    assert(l.return_requests==(partial_return ? 2u : 1u));
    assert(l.draws==3 && !l.stock.get().pending && l.reads==29);
    assert(l.stock.get().vials[3].ul==1780 && l.stock.get().vials[10].ul==2940);
    assert(l.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 11");
  }
  // Legacy pump-only replies: wait through all refusals. Disarm cancels.
  for (bool cancel:{false,true}) {
    Lab l;
    l.refuse_bath=1; l.rinse_refusals=6;
    l.prepare();
    assert(l.start("recipe Wash\nbegin\ny home\nx rinse\ny down\npump a 7\nsyringe 0 drain\ny home\n"));
    while (l.job.running && !l.rinse_drives && l.now<30000) l.tick();
    assert(l.rinse_drives==1 && l.active==MT_BIT(MT_B) && l.down);
    if (cancel) l.m.disarm();
    l.finish();
    assert(l.rinse_drives==(cancel ? 1u : 7u) && l.baths.size()==1 && l.tank==1 && !l.chamber_drain_ms && !l.drained);
    assert(!l.draws && l.down==cancel);
    if (cancel) assert(l.job.status.find("Interrupted")!=std::string::npos);
    else assert(l.job.status=="Wash - Complete");
  }
  // The syringe can still be settling when Y finishes lowering at a vial.
  // The ADC can also lose stability between the last STATUS and MOVE.
  for (unsigned refusals:{0u,1u,2u}) {
    Lab l;
    l.cfg.refs={95,3710,790};
    l.empty_stop=198; l.rebound=239; l.vial_delay=650; l.refuse_draws=refusals;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.job.status.find("Salifert KH - ")==0 && l.draws==3);
    assert(l.draw_requests==3+refusals && l.empty_count==empty_commands);
    assert(!l.stock.get().pending && l.stock.get().vials[3].ul==1780);
    l.check_return(198);
  }
  // A pause after MOVING must keep one reservation and must
  // resume to the same absolute target after sensor recovery.
  for (unsigned station:{1u,2u,3u}) for (unsigned code:{MT_ADC_INVALID,MT_NO_TRAVEL}) {
    Lab l;
    l.cfg.refs={95,3710,790};
    l.empty_stop=198; l.rebound=239;
    l.drop_station=station; l.drop_code=code; l.drop_count=code==MT_NO_TRAVEL ? 1 : 2;
    l.refuse_resume=station==1;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.job.status.find("Salifert KH - 8.0")==0 && l.dropped==l.drop_count);
    assert(l.draws==3 && !l.down && l.reads==29 && l.empty_count==empty_commands);
    assert(!l.stock.get().pending && l.stock.get().vials[3].ul==1780); l.check_return(198);
    assert(std::count(l.moves.begin(),l.moves.end(),std::make_pair(unsigned(MT_SYR),l.original_target))>=int(l.drop_count+1));
  }
  // Feedback can already be in range by the next UART status, or rail
  // briefly during travel. Nothing should run twice if it coasted to goal.
  for (unsigned sample:{0u,4095u,65535u,1090u}) {
    Lab l;
    l.cfg.refs={95,3710,790};
    l.drop_station=1; l.drop_count=1; l.drop_reading=sample;
    l.restore_adc=1102; // 95 + round(0.220 * 3615 / 0.790)
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.original_target==1102 && l.draw_requests==3 && !l.stock.get().pending);
    assert(l.stock.get().vials[3].ul==1780 && l.job.status.find("Salifert KH - 8.0")==0);
  }
  for (unsigned failure=0;failure<6;++failure) {
    Lab l;
    l.drop_station=1; l.drop_count=failure==4 ? 4 : 1;
    if (failure==0) l.no_return=true;
    if (failure==1) l.restore_adc=2100;  // never reverse into a vial
    l.prepare(); assert(l.start(kh));
    while (l.job.running && !l.m.syringe_paused() && l.now<500000) l.tick();
    assert(l.job.running && l.m.syringe_paused() && !l.active && l.stock.get().pending==4);
    if (failure==0) {
      const auto until=l.now+12000;
      while (l.now<until) l.tick();
      assert(l.job.running && !l.active && l.down && l.vial==4 && l.draw_requests==1);
      assert(l.stock.get().pending==4 && l.stock.get().vials[3].ul==1780);
      l.adc=l.restore_adc;
    }
    if (failure==2) l.m.stop();
    if (failure==3) l.vial=0;
    if (failure==5) l.m.disarm();
    l.finish();
    assert(l.stock.get().vials[3].ul==1780);
    if (failure==2 || failure==3 || failure==5) {
      assert(l.draw_requests==1 && l.job.status.find("Stopped at line "+vial_line)==0 && l.stock.get().pending==4);
    } else {
      assert(!l.down && !l.stock.get().pending && l.reads==29 && l.until[MT_C]);
      assert(l.draw_requests==l.drop_count+(failure==1 ? 2u : 3u) && l.stock.get().vials[10].ul==2940);
      assert(l.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 11"+
             (failure==1 ? " - Dose unverified at line "+vial_line : ""));
    }
  }
  for (bool refused:{false,true}) {
    Lab l;
    if (refused) l.refuse_draws=5;
    else l.vial_delay=10000;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 11");
    assert(l.draws==3 && !l.down && l.reads==29 && l.stock.get().vials[10].ul==2940);
    assert(l.draw_requests==(refused ? 8u : 3u));
    assert(!l.stock.get().pending && l.stock.get().vials[3].ul==1780);
  }
  std::cout<<"Syringe feedback recovery passed: absolute endpoints, single debit, stop, timeout and station loss\n";
  // Exercise both edges of the mainboard's arrival tolerance throughout
  // the draws and titration, including a rebound on every empty stroke.
  for (int offset:{-15,15}) {
    Lab l;
    l.cfg.refs={95,3710,790};
    l.cfg.depths={1617,1628,900};
    l.adc=146; l.empty_stop=146; l.rebound=239; l.down=true;
    l.target_offset=offset;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.job.status.find("Salifert KH - ")==0 && l.job.status.find(" dKH")!=std::string::npos);
    assert(l.empty_count==empty_commands && l.draws==3 && l.reads==29);
    assert(!l.down && !l.stock.get().pending);
  }
  {
    Lab l;
    l.adc=2400; l.failed_move=4;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.moves[4]==std::make_pair(unsigned(MT_Y),0u));
    assert(l.job.status.find("Salifert KH - 8.0")==0);
  }
  {
    Lab l;
    l.adc=146; l.empty_stop=2400;
    l.prepare(); assert(l.start(kh));
    while (l.job.running && !(l.down && l.station==1 && l.vial==4) && l.now<500000) l.tick();
    for (unsigned i=0;i<2000;++i) l.tick();
    assert(l.down && l.station==1 && l.vial==4 && !l.active && !l.draw_requests);
    assert(!l.stock.get().pending && l.stock.get().vials[3].ul==2000);
    l.adc=l.empty_stop=100;
    l.finish();
    assert(l.draws==3 && l.reads==29 && l.job.status.find("8.01 dKH")!=std::string::npos);
  }
  for (unsigned bad:{0u,4095u,65535u}) {
    Lab l(true,true,true);
    l.adc=bad; l.prepare();
    assert(l.job.request(l.m,l.stock,"check",kh,false,l.cfg,l.now) && l.moves.empty());
    assert(l.start(kh));
    while (l.now<2800000) l.tick();
    assert(l.job.running && l.job.status.find("Waiting for syringe position")!=std::string::npos);
    assert(!l.active && l.station==2 && l.down && !l.draws && !l.drains && !l.starts);
    for (auto move:l.moves) assert(move.first!=MT_SYR);
    l.adc=100;
    l.finish();
    assert(l.draws==3 && !l.down && l.reads==29 && l.drains==1);
    assert(l.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 11");
  }
  // Interrupt either 0.800 mL titrant draw. Both charges are still
  // requested exactly once. Use the measured remainder at the crossing.
  for (unsigned charge:{1u,2u}) {
    Lab l;
    l.drop_station=1; l.drop_count=1; l.after_draws=charge;
    l.drop_code=MT_TIME_LIMIT; l.restore_adc=l.drop_reading=3295;  // 0.710 mL
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(!l.down && l.reads==29 && l.draw_requests==3 && l.dropped==1);
    assert(!l.stock.get().pending && l.stock.get().vials[3].ul==1780 && l.returned==11);
    assert(l.stock.get().vials[10].ul==(charge==1 ? 2940u : 2850u));
    assert(l.job.status==(charge==1 ? "Salifert KH - 8.01 dKH - Returned 540 uL to vial 11 - Dose unverified at line "+vial_line :
                                      "Salifert KH - 8.70 dKH - Returned 450 uL to vial 11 - Dose unverified at line "+vial_line));
  }
  // A feedback gap parks the increment before its optical read. A
  // physical stop without progress still ends that particular move.
  for (unsigned code:{MT_NO_TRAVEL,MT_OUTSIDE_TARGET,MT_ADC_INVALID,MT_TIME_LIMIT}) {
    Lab l;
    l.drop_station=3; l.drop_count=1; l.drop_code=code; l.restore_adc=3700;
    l.no_return=code==MT_ADC_INVALID;
    l.prepare(); assert(l.start(kh));
    if (l.no_return) {
      while (!l.dropped && l.now<900000) l.tick();
      const auto target=l.original_target, reads=l.reads;
      for (unsigned i=0;i<4000;++i) l.tick();
      assert(!l.active && l.down && l.station==3 && l.reads==reads);
      l.adc=target+25;
    }
    l.finish();
    assert(l.dropped==1 && l.draws==3 && !l.down && !l.stock.get().pending);
    assert(l.reads==29 && l.until[MT_C]>l.restore_after && l.return_requests);
    assert(l.stock.get().vials[10].ul==(l.no_return ? 2940u : 2950u));
    assert((l.job.status.find("Dose unverified at line "+dispense_line)==std::string::npos)==l.no_return);
    assert(l.job.status.find(l.no_return ? "8.01 dKH" : "7.93 dKH")!=std::string::npos);
    assert(std::count(l.moves.begin(),l.moves.end(),std::make_pair(unsigned(MT_SYR),l.original_target))==
           2);
  }
  // Wait briefly for a final reading, then label the last accepted target
  // as an estimate. A recovered reading takes precedence over that target.
  for (bool recover:{false,true}) {
    Lab l;
    l.prepare();
    assert(l.start("recipe Reading\nbegin\ny home\nx rinse\ny down\nsyringe 0.500\n"
                   "wait 500\nresult mL remaining 0.8 1 0 0 1\ny home\n"));
    while (l.job.running && l.job.status.find(" Wait")==std::string::npos && l.now<20000) l.tick();
    assert(l.down && l.adc==2350);
    l.restore_adc=2305; l.adc=65535;
    if (recover) l.restore_after=l.now+1200;
    l.finish();
    assert(!l.down && l.job.status==(recover ? "Reading - 0.31 mL" : "Reading - 0.30 mL - Estimated from target"));
  }
  {
    Lab l;
    l.prepare();
    assert(l.start("recipe Range\nbegin\ny home\nx rinse\ny down\nsyringe 0.500\n"
                   "result mL remaining 0.8 1 0 0 0.2\ny home\n"));
    l.finish();
    assert(!l.down && l.job.status=="Range - 0.30 mL - Outside range");
  }
  // A warning cannot stand in for the required optical crossing.
  for (bool contrast:{false,true}) {
    Lab l;
    l.drop_station=1; l.drop_count=1; l.drop_code=MT_TIME_LIMIT;
    if (contrast) l.crossing=80;
    else l.dyed=l.blank;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.dropped==1 && l.job.status.find("dKH")==std::string::npos);
    assert(l.job.status.find(contrast ? "Endpoint not reached" : "No indicator contrast")!=std::string::npos);
  }
  a.prepare();
  assert(!a.start(kh,false));
  a.cfg.times[2]=0;
  assert(!a.start(kh) && a.job.status.find("Set RO prime times")==0);
  a.cfg.times[2]=750;
  a.cfg.times[0]=0;
  assert(!a.start("recipe Tank\nbegin\nprime tank\n") && a.job.status=="Set tank prime times");
  // Both lines must be configured, regardless of recipe contents.
  assert(!a.start(kh) && a.job.status.find("Set tank prime times")==0);
  a.cfg.times[0]=1250;
  a.cfg.depths[1]=0;
  assert(!a.start(kh) && a.job.status.find("Teach Y down at Rinse")==0);
  a.cfg.depths[1]=1548;
  a.adc=2400;
  a.settle();
  assert(a.m.adc==2400);
  assert(a.start(kh));
  assert(!a.start(kh));
  assert(!a.stock.set(a.m,4,"kh_ind",20) && !a.m.drive(MT_A,1,1000));
  a.finish();
  assert(a.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 11");
  a.check_return(100);
  assert(a.job.measurements.values[unsigned(Parameter::KH)]==8.01f);
  {
    Lab l;
    l.prepare(1,2);
    assert(l.start(kh));
    // Return the titrant and finish both needle baths before draining Chamber.
    while (l.job.running && l.reads<l.crossing+3 && l.now<1800000) l.tick();
    assert(l.station==3 && l.down && l.baths.size()==4);
    const unsigned prior_drain=l.chamber_drain_ms;
    while (l.job.running && !l.returned && l.now<1800000) l.tick();
    assert(l.returned==2 && l.station==1 && l.down && l.baths.size()==4);
    assert(l.return_requests==1 && l.returned_adc==2530);
    while (l.job.running && l.chamber_drain_ms==prior_drain && l.now<1800000) l.tick();
    assert(l.station==3 && !l.down && l.rinse_drives==6 && l.baths.size()==6);
    assert(l.sample_pulses==l.blank_pulses);
    while (l.job.running && l.sample_pulses==l.blank_pulses && l.now<1800000) l.tick();
    assert(l.chamber_drain_ms-prior_drain==14*l.cfg.rates[MT_C]);
    // Reverse the supply hoses only after all three chamber washes.
    while (l.job.running && !l.reversed && l.now<1800000) l.tick();
    assert(l.reversed==1 && l.active==(MT_BIT(MT_STEP)|MT_BIT(MT_A)));
    assert(l.sample_pulses-l.blank_pulses==3*11*l.cfg.rates[MT_STEP]);
    assert(l.chamber_drain_ms-prior_drain==(14+3*26)*l.cfg.rates[MT_C]);
    l.finish();
    assert(l.baths.size()==6 && l.rinse_drives==6 && l.reversed==1);
    assert(l.stock.get().vials[0].ul==1780 && l.stock.get().vials[1].ul==2940);
    assert(l.job.status=="Salifert KH - 8.01 dKH - Returned 540 uL to vial 2");
  }
  assert(a.drains==1 && a.draws==3 && a.tank==1 && a.ro==1 && a.reads==29);
  // Count actual UART pulses, including split doses, up to blank and cleanup.
  assert(a.blank_pulses==29800*8800/1000 && a.sample_pulses==62800*8800/1000);
  {
    Lab l;
    l.prepare(); assert(l.start("recipe Tank\nbegin\nprime tank\n")); l.finish();
    assert(l.tank==1 && l.ro==1 && l.reversed==1 && l.job.status=="Tank - Complete");
  }
  {
    Lab l;
    l.cfg.rates={7700,668,953,935};
    l.cfg.hz=8000;
    l.cfg.times={10000,5000,10000,5000};
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.tank==1 && l.ro==1 && l.drains==1 && l.reads==29);
    assert(l.reversed==1 && l.rinse_drives==6 && l.baths==std::vector<unsigned>(6,4676));
    l.check_rinses(3); // before the blank, between reagents and at the end
    assert(l.blank_pulses==29800*7700/1000 && l.sample_pulses==62800*7700/1000);
    std::cout<<"KH water budget passed: 29.8 mL through blank, 62.8 mL in doses plus one timed prime per supply\n";
  }
  assert(!a.down && a.adc==100 && !a.stock.get().pending);
  assert(a.stock.get().vials[3].ul==1780 && a.stock.get().vials[10].ul==2940);
  assert(a.m.calibration_run()=="No completed single run");
  // The board returns a single final reading even if the sensor restarted.
  for (unsigned n:{1u,3u,4u,29u}) {
    Lab l;
    l.recovered_read=n;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.reads==a.reads && l.moves==a.moves && l.starts==a.starts);
    assert(l.exposures==a.exposures && l.sample_pulses==a.sample_pulses);
    assert(l.m.optics.recovery=="Red LED recovered (power-on defaults)");
    assert(panel::optical_info(l.m.optics,{}).find("Last retry: Red LED recovered")!=std::string::npos);
    assert(l.stock.get().vials[3].ul==1780 && l.stock.get().vials[10].ul==2940);
    assert(l.job.status==a.job.status && l.job.measurements.values[unsigned(Parameter::KH)]==8.01f);
  }
  {
    Lab l;
    l.zero_read=1;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.reads==1 && l.exposures.size()==1 && !l.draws && l.drained && l.reversed);
    assert(l.job.status.find("Zero light reading - Cleanup complete")!=std::string::npos);
    assert(l.m.optics.recovery=="Red LED still zero (sensor disabled)");
  }
  // A long gap during cleanup does not consume its ten-minute budget.
  // Return the same titrant once and finish the baths after recovery.
  {
    Lab l(true,true,true);
    l.interrupt_return=true;
    l.io_fail=4;
    l.no_return=true;
    l.prepare(); assert(l.start(kh));
    while (l.job.running && !l.dropped && l.now<1500000) l.tick();
    assert(l.dropped && l.vial==11 && l.down);
    const auto parked=l.moves.size();
    for (unsigned i=0;i<130000;++i) l.tick();
    assert(l.job.running && !l.active && l.moves.size()==parked && !l.returned);
    l.adc=l.restore_adc;
    l.finish();
    assert(l.job.status.find("Cleanup complete")!=std::string::npos);
    assert(l.returned==11 && l.return_requests==2 && !l.down && l.reversed==1);
  }
  Lab b;
  b.prepare(); assert(b.start(kh));
  while (b.job.running && !b.stock.get().pending) b.tick();
  b.m.disarm(); b.finish();
  assert(b.stock.get().pending==4 && b.stock.get().vials[3].ul==1780);
  assert(!b.job.request(b.m,b.stock,"check",kh,false,b.cfg,b.now));
  assert(b.stock.set(b.m,4,"kh_ind",1.95f) && !b.stock.get().pending);
  for(unsigned test=0;test<6;++test) {
    Lab l;
    if (test==0) l.crossing=0;
    if (test==1) l.crossing=80;
    if (test==2) l.blank=65535;
    if (test==3) l.dyed=0;
    if (test==4) l.wrong_sensor=true;
    if (test==5) l.fail_cleanup=true;
    l.prepare(); assert(l.start(kh)); l.finish();
    if (test==2) assert(l.reads==1);
    if (test==3) assert(l.reads==2);
    if (test==4) assert(l.reads==2);
    assert(l.job.status.find("Stopped")==0 && l.job.status.find("dKH")==std::string::npos);
    if (test<5) {
      assert(l.reversed==1 && l.drained==1 && !l.down && l.ro==1 && l.tank==1);
      assert(l.returned==(test<2 ? 11u : 0u));
      assert(l.stock.get().vials[10].ul==(test==0 ? 3200u : test==1 ? 2410u : 4000u));
      assert(l.job.status.find("Cleanup complete")!=std::string::npos);
    }
  }
  // Fail after 10 incremental doses. The second fill has 700 uL left.
  for (bool io_error:{false,true}) {
    Lab l;
    l.cfg.times={10000,5000,10000,5000};
    if (io_error) l.io_fail=13; else l.zero_read=13;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(l.reads==13 && l.drained==1 && l.reversed==1 && !l.down && l.ro==1 && l.tank==1);
    assert(l.job.status.find(io_error ? "Invalid light reading" : "Zero light reading")!=std::string::npos);
    assert(std::isnan(l.job.measurements.values[unsigned(Parameter::KH)]));
    l.check_rinses(3); // the third rinse is part of recovery
    assert(l.returned==11 && l.returned_adc==3250 && l.draws==3);
    assert(l.stock.get().vials[3].ul==1780 && l.stock.get().vials[10].ul==3100);
    assert(!l.stock.get().pending && l.baths==std::vector<unsigned>(6,7350));
    assert(l.job.status.find("Returned 700 uL to vial 11")!=std::string::npos);
  }
  // A draw warning does not change the source of a partial dispense.
  for (bool failed_draw:{false,true}) {
    Lab l;
    l.zero_read=1;
    if (failed_draw) { l.drop_station=1; l.drop_count=1; l.drop_code=MT_TIME_LIMIT; }
    l.prepare();
    assert(l.start("recipe Partial\nslot kh_reagent\nbegin\ny home\ntray kh_reagent\n"
                   "x vial\ny down\nsyringe 0.800\ny home\nx chamber\ny down\n"
                   "syringe 0.300\nread level red 1000\ny home\n"));
    l.finish();
    assert(l.returned==11);
    assert(l.stock.get().vials[10].ul==3500u);
    assert(l.drained==1 && l.reversed==1 && l.ro==1 && l.tank==1 && !l.down);
    assert(l.baths==std::vector<unsigned>(2,7350));
  }
  {
    Lab l;
    l.dyed=l.blank;
    l.prepare(); assert(l.start(kh)); l.finish();
    assert(!l.returned && l.drained==1 && l.reversed==1 && l.ro==1 && l.tank==1);
    assert(l.baths==std::vector<unsigned>(4,7350) && l.rinse_drives==5);
    l.check_rinses(2);
    assert(l.job.status.find("No indicator contrast - Cleanup complete")!=std::string::npos);
  }
  for (unsigned stop=0;stop<3;++stop) {
    Lab l;
    l.io_fail=5;
    l.prepare(); assert(l.start(kh));
    while (l.job.running && !l.drained && l.now<1500000) l.tick();
    assert(l.drained==1 && l.active==MT_DRAIN_MASK);
    if (stop==0) l.m.disarm();
    if (stop==1) l.m.stop();
    if (stop==2) l.m.wifi_lost();
    l.finish();
    assert(!l.reversed && l.drained==1 && l.baths.size()==4);
    assert(l.job.status.find("Cleanup stopped")!=std::string::npos);
  }
  Lab c;
  c.recovered_read=1;
  c.prepare();
  assert(c.start("recipe Alternate\nbegin\nread a green 900\nresult units a 3000 2 0 0 5000\nwait 10\n"));
  c.finish();
  assert(c.exposures.size()==1 && c.m.optics.recovery=="Green LED recovered (power-on defaults)");
  assert(c.job.status=="Alternate - 1000.00 units");
  assert(c.tank==1 && c.ro==1 && c.reversed==1);
  c.tank=c.ro=c.reversed=c.drains=c.starts=0;
  c.m.arm(); c.settle();
  assert(c.start("recipe Cancel\nbegin\nwait 500\nprime ro\n"));
  c.settle(); c.m.stop(); c.finish();
  assert(c.drains==1 && !c.tank && !c.ro && c.m.stopped());
  std::cout<<"Recipe and vial simulations passed\n";
}
