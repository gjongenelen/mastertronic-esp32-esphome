// Included by io.c only. A route owns one axis, including brake intervals.
// An empty stroke at Rinse can also start the two timed waste pumps.
// Physical tray lines. Earlier wire headers named these in reverse.
enum { TRAY_FLAG_PF5=8u, VIAL_MARK_PA4=16u, TRAY_PINS=TRAY_FLAG_PF5|VIAL_MARK_PA4 };
// slot is valid only at rest after the final alignment, never mid-move.
// Cold boot, manual travel and interrupted moves must acquire a new origin.
static struct {
  unsigned slot, contacts;
  int steps;
  uint8_t homing;
} tray;
// Station numbers match X MOVE targets. X home is not a lowering station.
// Keep the interlock through STOP, DISARM and HELLO. A low PB13 sample
// alone cannot release it after a commanded descent.
static struct {
  unsigned station, x_contact;
  uint8_t locked, jogging_up, down, home_edge;
  unsigned depth;
  uint32_t released;
  uint8_t teach, coasting, level;
} needle;
static int lateral(unsigned ch) { return ch==MT_X || ch==MT_TRAY; }
static int raised(unsigned pins) { return !needle.locked && !(pins&MT_Y_SW); }
enum Phase {
  IDLE, X_RELEASE, X_CLEAR, X_PAUSE, X_SEEK, X_ALIGNED, X_COUNT, Y_SEEK, Y_COUNT,
  FIND_FLAG, PASS_FLAG, CLEAR_FLAG, TRAY_PAUSE, LEAVE_INDEX, FIND_INDEX,
  PASS_INDEX, REVERSE_PAUSE, BACK_IN, RETURN_PAUSE, ALIGN_FORWARD,
  TRIM_PAUSE, TRIM, PLUNGER, PLUNGER_STOP, BRAKING
};
static struct {
  enum Phase phase;
  uint32_t since, began, travel, report;
  int offset;
  unsigned axis, target, initial, encoder, remaining, debounce, count;
  int last_adc;
  uint8_t enabled, empty, rising, recipe_cap, recipe, titrate_cap, titrating;
  uint8_t driving, pulse_ms, feedback_gap;
  uint32_t cycle, gap_since;
} route;

// Count stationary samples only after releasing the motor brake.
static int syringe_holding(void) {
  return route.phase==BRAKING && route.axis==MT_SYR;
}
static int syringe_braking(void) {
  return route.phase==PLUNGER_STOP || syringe_holding();
}

// The original firmware keeps per-machine corrections on page 63.
// Never write that page. Unprogrammed words have the stock default of zero.
static int trim[4];
static void (*brake_motor)(unsigned);
void mt_setup_position(const volatile int32_t *words, void (*brake)(unsigned)) {
  tray.slot=0;
  needle.station=needle.locked=needle.jogging_up=needle.down=needle.home_edge=0;
  needle.depth=MT_DEPTH_UNKNOWN;
  needle.teach=needle.coasting=0;
  for (unsigned i=0;i<4;i++) {
    int value=words[i];
    trim[i]=value==-1 ? 0 : value;
  }
  brake_motor=brake;
}
static void phase(enum Phase next,uint32_t now) {
  route.phase=next;
  route.since=now;
  route.debounce=0;
}
static void finish_route(unsigned code) {
  if (route.axis==MT_Y && code==MT_ARRIVED && !route.target) needle.depth=0;
  if (route.axis==MT_Y && code!=MT_ARRIVED && route.phase!=IDLE) needle.depth=MT_DEPTH_UNKNOWN;
  off(route.axis);
  route.phase=IDLE;
  route.report=mt_move_report(route.axis,route.target,code);
}
static void cancel_route(void) {
  if (route.phase!=IDLE) finish_route(MT_CANCELLED);
}
static void brake_axis(void) {
  if (brake_motor) brake_motor(route.axis);
  else hw_off(route.axis);
}
static void hold_at(enum Phase next,uint32_t now) {
  brake_axis();
  phase(next,now);
}
static void turn(enum Phase next,unsigned dir,uint32_t now) {
  route.travel=now;
  route.encoder=hw_encoder(route.axis);
  phase(next,now);
  hw_drive(route.axis,dir,0,0);
}
// PA7 is single-channel. Count the same physical edge in both directions
// (falling on descent, rising on ascent). Only Home establishes the origin.
static void poll_jog_y(uint32_t now) {
  const int driving=route.phase==IDLE && (io.mask&MT_BIT(MT_Y))!=0;
  if (!driving && (!needle.coasting || now-needle.released>=100u)) {
    needle.coasting=0;
    return;
  }
  unsigned level=hw_encoder(MT_Y);
  if (level==needle.level) return;
  needle.level=level;
  if (driving) io.progress=now;
  if (level!=needle.jogging_up || needle.depth==MT_DEPTH_UNKNOWN) return;
  if (!needle.jogging_up) ++needle.depth;
  else needle.depth=needle.depth ? needle.depth-1u : MT_DEPTH_UNKNOWN;
}

// Count falling edges on PA12 (X) or PA7 (Y) in the fast UART loop.
void mt_position_poll(uint32_t now) {
  if (route.phase==IDLE) {
    if (needle.coasting || (io.mask&MT_BIT(MT_Y))) poll_jog_y(now);
    return;
  }
  const int counting=route.phase==X_COUNT || route.phase==Y_COUNT;
  if (!counting && route.phase!=X_RELEASE && route.phase!=X_CLEAR &&
      route.phase!=X_SEEK && route.phase!=Y_SEEK) return;
  unsigned level=hw_encoder(route.axis);
  if (level==route.encoder) return;
  route.encoder=level;
  route.travel=now;
  if (counting && !level) {
    if (route.phase==Y_COUNT) ++needle.depth;
    if (!--route.remaining) hold_at(BRAKING,now);
  }
}
static int seen(unsigned value) {
  if (!value) route.debounce=0;
  else if (++route.debounce>=3) return 1;
  return 0;
}

static unsigned tray_target(void) { return route.target ? route.target : 1u; }
static void tray_arrived(unsigned pins) {
  tray.slot=tray_target();
  tray.contacts=pins&TRAY_PINS;
  finish_route(MT_ARRIVED);
}

// Each direction ends on a different PA4 edge. If the starting position
// is already inside the first half of a pulse, leave it before counting.
static void next_marker(uint32_t now,unsigned pins) {
  const int reverse=tray.steps<0;
  const int high=(pins&VIAL_MARK_PA4)!=0;
  turn(high==reverse ? LEAVE_INDEX : FIND_INDEX,reverse ? 1 : 2,now);
}
static void tray_from(unsigned from,uint32_t now,unsigned pins) {
  tray.homing=0;
  tray.steps=(int)tray_target()-(int)from;
  if (tray.steps>6) tray.steps-=12;
  if (tray.steps< -6) tray.steps+=12;
  if (tray.steps) {
    tray.slot=0;
    next_marker(now,pins);
  } else tray_arrived(pins);
}
static void align_tray(uint32_t now) {
  hold_at(route.offset ? TRIM_PAUSE : BRAKING,now);
}

// Position moves only. Never reverse the motor to chase a crossing.
// 225 native ADC counts are about 0.05 mL on the reference rig.
enum { PLUNGER_WINDOW_MS=20, PLUNGER_TOLERANCE=15,
       PLUNGER_STALL_MS=500, PLUNGER_GAP_MS=500 };

// Keep the MOVE and its direction through an ADC dropout. The motor is
// braked while the five-sample filter refills. Keep reporting MOVING so
// the host cannot advance to the next step or send a second withdrawal.
static int plunger_feedback(uint32_t now) {
  if (pos.value<MT_ADC_LOW || pos.value>MT_ADC_HIGH) {
    if (!route.feedback_gap) {
      route.feedback_gap=1;
      route.gap_since=now;
      if (route.phase==PLUNGER) {
        brake_axis();
        route.driving=0;
      }
    }
    if (route.feedback_gap==1 && route.phase!=BRAKING &&
        now-(route.phase==PLUNGER_STOP ? route.since : route.gap_since)>=120u) {
      hw_off(MT_SYR);
      route.feedback_gap=2;
      if (route.phase==PLUNGER_STOP) phase(BRAKING,now);
    }
    // Allow five fresh conversions after up to 500 ms of missing samples.
    const unsigned filter_ms=ADC_WINDOW*(syringe_braking() ? ADC_SETTLE_MS : ADC_DRIVE_MS);
    if (now-route.gap_since>=PLUNGER_GAP_MS+filter_ms)
      finish_route(MT_ADC_INVALID);
    return 0;
  }
  if (route.feedback_gap) {
    route.feedback_gap=0;
    if (route.phase==PLUNGER) {
      // Only discount motor-off time. Preserve the previous progress and
      // check the measured distance before driving again.
      route.travel+=now-route.gap_since;
      route.cycle=now-PLUNGER_WINDOW_MS;
    } else if (route.phase==BRAKING) {
      route.since=now;
    }
  }
  return 1;
}

static int chamber_dispense(void) {
  return !route.rising && needle.down && needle.station==3;
}

static unsigned plunger_pulse(int distance,unsigned since_progress) {
  // Keep driving between windows for relative doses, even on a short
  // restart. tick_plunger still brakes at the original absolute target.
  if (route.empty || route.titrating || distance>225) return PLUNGER_WINDOW_MS;
  // Absolute partial dispenses retain their slower approach.
  if (chamber_dispense()) return 15;
  unsigned width=distance>112 ? 15 : distance>55 ? 11 : distance>22 ? 8 : 5;
  // Give a loaded plunger enough torque to start even for a short move.
  if (width<12 && since_progress>=120) width=12;
  else if (width<9 && since_progress>=80) width=9;
  return width;
}
static void tick_plunger(uint32_t now) {
  const int sign=route.rising ? 1 : -1;
  const int distance=sign*((int)route.target-pos.value);
  // Allow for filter delay and coast after a continuous dose. On a
  // very short retry, wait for progress before braking inside this band.
  const int brake_at=route.empty ? 0 : (chamber_dispense() ? 4 : 2);
  if (distance<=brake_at || (route.titrating && distance<=9 && pos.value<route.last_adc)) {
    hold_at(PLUNGER_STOP,now);
    return;
  }
  // Keep the furthest filtered position, including slow seal take-up.
  // Repeated oscillation over the same readings cannot renew the timer.
  if (sign*((int)pos.value-route.last_adc)>0) {
    route.last_adc=pos.value;
    route.travel=now;
  }
  const uint32_t stalled=now-route.travel;
  if (stalled>=PLUNGER_STALL_MS) return finish_route(MT_NO_TRAVEL);
  if (now-route.cycle>=PLUNGER_WINDOW_MS) {
    route.cycle=now;
    route.pulse_ms=plunger_pulse(distance,stalled);
  }
  const int drive=now-route.cycle<route.pulse_ms;
  if (drive==route.driving) return;
  route.driving=drive;
  if (drive) hw_drive(MT_SYR,route.rising ? 2 : 1,0,0);
  else brake_axis();
}

static void lower_needle(unsigned pins,uint32_t now,unsigned depth) {
  if (!raised(pins)) return finish_route(MT_RAISE_Y);
  if (!needle.station || needle.x_contact!=(pins&MT_X_SW))
    return finish_route(MT_SELECT_STATION);
  if (needle.station==1 && (!tray.slot || tray.contacts!=(pins&TRAY_PINS)))
    return finish_route(MT_SELECT_VIAL);
  if (!depth && (trim[2]<-300 || trim[2]>300)) return finish_route(MT_BAD_CALIBRATION);
  // FW01.04.14: YMOT=2 -> -1650, YMOT=3 -> -730, then add
  // the signed Y correction before taking the magnitude (0x425C).
  route.remaining=depth ? depth : (unsigned)((needle.station==3 ? 730 : 1650)-trim[2]);
  needle.depth=0;
  needle.home_edge=0;
  needle.locked=1;
  turn(Y_COUNT,1,now);
}

static unsigned begin_route(const MtFrame *q,uint32_t now) {
  unsigned ch=q->channel, t=q->a, pins=hw_inputs();
  const int titrating=route.titrate_cap && q->b==MT_TITRATE_COOKIE;
  const int push=q->b==MT_RECIPE_PUSH || titrating;
  const int recipe=ch==MT_SYR && route.recipe_cap && (q->b==MT_RECIPE_COOKIE || push);
  if (!route.enabled || !io.armed || io.fault || (pins&MT_WET)) return MT_REJECT;
  if (io.mask || io.settling) return MT_BUSY;
  if (q->d || q->e) {
    if (!needle.teach || !q->d) return MT_RANGE;
    if (ch==MT_SYR && q->c==1) {
      // B empties Rinse. C is optional and must stay off mid-test.
      if (q->d>MT_MAX_MS || q->e>MT_MAX_MS) return MT_RANGE;
      if (needle.station!=2 || !needle.down || !(pins&MT_Y_SW) ||
          needle.x_contact!=(pins&MT_X_SW)) return MT_REJECT;
    } else if (ch!=MT_Y || t!=1 || q->d>=MT_DEPTH_UNKNOWN || !q->e || q->e!=needle.station)
      return MT_RANGE;
  }
  if (titrating && (q->c || needle.station!=3)) return MT_REJECT;
  if (recipe && (!needle.down || !(pins&MT_Y_SW) || !needle.station ||
      needle.x_contact!=(pins&MT_X_SW) || (q->c && !push) ||
      (needle.station==1 && (!tray.slot || tray.contacts!=(pins&TRAY_PINS) || (push && !q->c)))))
    return MT_REJECT;
  if (ch<MT_X || ch>MT_SYR || (!recipe && q->b!=MT_MOVE_COOKIE) ||
      q->c>(unsigned)(ch==MT_SYR) || (ch==MT_X && t>3) || (ch==MT_Y && t>1) ||
      (ch==MT_TRAY && t>12) || (ch==MT_SYR && (t<MT_ADC_LOW || t>MT_ADC_HIGH)))
    return MT_RANGE;
  const int repeated=ch==MT_SYR && q->c==route.empty &&
                     route.report==mt_move_report(ch,t,MT_ARRIVED);
  route.axis=ch; route.target=t; route.initial=pins; route.recipe=recipe;
  route.titrating=titrating;
  route.began=now; route.count=0; route.empty=q->c;
  route.feedback_gap=0;
  route.report=mt_move_report(ch,t,MT_MOVING);
  if (lateral(ch) && !raised(pins)) {
    finish_route(MT_RAISE_Y);
    return MT_OK;
  }
  io.mask=MT_BIT(ch);
  if (ch==MT_SYR) {
    // Recipe moves use the fresh five-sample median. A ripple larger than
    // 15 counts over 200 ms does not invalidate a filtered position.
    if (pos.value<MT_ADC_LOW || pos.value>MT_ADC_HIGH || (!recipe && !pos.stable)) {
      finish_route(MT_ADC_INVALID);
      return MT_OK;
    }
    int diff=(int)t-pos.value;
    // A repeat of a settled push can be just past the target. Use the same
    // band for its direction check and completion, without reversing.
    const int band=repeated ? PLUNGER_TOLERANCE : 5;
    if (recipe && !route.empty && (push ? diff>band : diff<=0)) {
      finish_route(MT_ADC_INVALID);
      return MT_OK;
    }
    if (diff>=-band && (route.empty || diff<=band)) { finish_route(MT_ARRIVED); return MT_OK; }
    route.rising=diff>0;
    route.last_adc=pos.value;
    route.cycle=now;
    route.pulse_ms=plunger_pulse(diff>0 ? diff : -diff,0);
    route.driving=1;
    reset_stability();
    turn(PLUNGER,route.rising ? 2 : 1,now);
  } else if (ch==MT_Y) {
    needle.coasting=0;
    if (t) lower_needle(pins,now,q->d);
    else if (!(pins&MT_Y_SW)) {
      // STOP can interrupt the 400 ms hold after reaching the upper edge.
      // A new Home request can verify that edge again with the motor off.
      if (needle.locked && needle.home_edge) phase(BRAKING,now);
      else finish_route(needle.locked ? MT_NO_EDGE : MT_ARRIVED);
    } else {
      needle.down=0;
      needle.depth=MT_DEPTH_UNKNOWN;
      needle.locked=1;
      turn(Y_SEEK,2,now);
    }
  } else if (ch==MT_X) {
    if (t && (trim[0]<-300 || trim[0]>300 || trim[1]<-300 || trim[1]>300)) {
      finish_route(MT_BAD_CALIBRATION);
      return MT_OK;
    }
    needle.station=0;
    route.offset=t==1 ? 1400+trim[0] : t==2 ? 5+trim[1] : t==3 ? trim[1]-700 : 0;
    if (pins&MT_X_SW) turn(X_SEEK,1,now);
    else turn(X_RELEASE,2,now);
  } else {
    if (trim[3]<-400 || trim[3]>400) { finish_route(MT_BAD_CALIBRATION); return MT_OK; }
    route.offset=trim[3];
    if (tray.slot && tray.contacts==(pins&TRAY_PINS)) tray_from(tray.slot,now,pins);
    else {
      tray.slot=0;
      tray.steps=0;
      tray.homing=1;
      // PF5 is the once-per-revolution flag. PA4 marks individual vials.
      turn((pins&TRAY_FLAG_PF5) ? FIND_FLAG : PASS_FLAG,2,now);
      route.encoder=pins&VIAL_MARK_PA4;
    }
  }
  return MT_OK;
}

static void tick_route(uint32_t now,unsigned pins) {
  unsigned ms=now-route.since, elapsed=now-route.began;
  unsigned own=route.axis==MT_X ? MT_X_SW : route.axis==MT_Y ? MT_Y_SW :
               route.axis==MT_TRAY ? TRAY_PINS : 0;
  if (lateral(route.axis) && !raised(pins)) return finish_route(MT_RAISE_Y);
  if ((pins^route.initial)&MT_CONTACTS&~own) return finish_route(MT_UNEXPECTED_CONTACT);
  if (elapsed>=(route.axis==MT_TRAY ? 60000u : 15000u)) {
    // A dropout just before the deadline still parks this recipe stroke.
    // Do not extend the drive or report a completed dose.
    if (route.recipe && (route.feedback_gap || pos.value<MT_ADC_LOW || pos.value>MT_ADC_HIGH))
      return finish_route(MT_ADC_INVALID);
    return finish_route(MT_TIME_LIMIT);
  }
  if (route.axis==MT_SYR && !plunger_feedback(now)) return;
  mt_position_poll(now);
  if (route.since==now) return;
  if ((route.phase==X_RELEASE || route.phase==X_CLEAR || route.phase==X_SEEK ||
       route.phase==X_COUNT || route.phase==Y_SEEK || route.phase==Y_COUNT) && now-route.travel>=100u)
    return finish_route(MT_NO_TRAVEL);
  switch (route.phase) {
    case X_RELEASE:
      if (seen(pins&MT_X_SW)) phase(X_CLEAR,now);
      break;
    case X_CLEAR:
      if (ms>=400) hold_at(X_PAUSE,now);
      break;
    case X_PAUSE:
      if (ms>=400) turn(X_SEEK,1,now);
      break;
    case X_SEEK:
      if (!(pins&MT_X_SW)) hold_at(X_ALIGNED,now);
      break;
    case X_ALIGNED:
      if (ms<400) break;
      if (pins&MT_X_SW) return finish_route(MT_NO_EDGE);
      if (!route.offset) return finish_route(MT_ARRIVED);
      route.remaining=route.offset>0 ? route.offset : -route.offset;
      turn(X_COUNT,route.offset>0 ? 1 : 2,now);
      break;
    case Y_SEEK:
      if (!(pins&MT_Y_SW)) {
        needle.home_edge=1;
        hold_at(BRAKING,now);
      }
      break;
    case FIND_FLAG:
    case PASS_FLAG:
      // Either level of PF5 may last longer than one vial. Require ongoing
      // travel on PA4 and bound the whole search to one turn plus margin.
      if (route.encoder!=(pins&VIAL_MARK_PA4) && now-route.travel>=10u) {
        route.encoder=pins&VIAL_MARK_PA4;
        route.travel=now;
        if (route.encoder && ++route.count>13) return finish_route(MT_NO_EDGE);
      }
      if (elapsed>=30000u || now-route.travel>=4000u) return finish_route(MT_NO_EDGE);
      if (route.phase==FIND_FLAG) {
        if (seen(!(pins&TRAY_FLAG_PF5))) phase(PASS_FLAG,now);
      } else if (seen(pins&TRAY_FLAG_PF5)) phase(CLEAR_FLAG,now);
      break;
    case CLEAR_FLAG:
      if (ms>=40) hold_at(TRAY_PAUSE,now);
      break;
    case TRAY_PAUSE:
      if (ms>=400) next_marker(now,pins);
      break;
    case LEAVE_INDEX:
    case FIND_INDEX:
    case PASS_INDEX: {
      if (ms>=4000) return finish_route(MT_NO_EDGE);
      // Positive motion counts low then high, negative counts high then low.
      const int expect_high=route.phase==FIND_INDEX ? tray.steps<0 : tray.steps>=0;
      if (!seen(((pins&VIAL_MARK_PA4)!=0)==expect_high)) break;
      if (route.phase==LEAVE_INDEX) phase(FIND_INDEX,now);
      else if (route.phase==FIND_INDEX) phase(PASS_INDEX,now);
      else if (tray.homing) align_tray(now);
      else if (tray.steps<0) hold_at(++tray.steps ? TRAY_PAUSE : REVERSE_PAUSE,now);
      else if (--tray.steps) hold_at(TRAY_PAUSE,now);
      else align_tray(now);
      break;
    }
    // Stock reverse positioning (FW01.04.14, 0x3FD8): finish on the same
    // forward edge as a positive move before applying the page 63 trim.
    case REVERSE_PAUSE:
      if (ms>=400) turn(BACK_IN,1,now);
      break;
    case BACK_IN:
      if (ms>=300) hold_at(RETURN_PAUSE,now);
      break;
    case RETURN_PAUSE:
      if (ms>=400) turn(ALIGN_FORWARD,2,now);
      break;
    case ALIGN_FORWARD:
      if (ms>=4000) return finish_route(MT_NO_EDGE);
      if (seen(pins&VIAL_MARK_PA4)) align_tray(now);
      break;
    case TRIM_PAUSE:
      if (ms>=800) turn(TRIM,route.offset>0 ? 1 : 2,now);
      break;
    case TRIM:
      if (ms>=(unsigned)(route.offset>0 ? route.offset : -route.offset)) hold_at(BRAKING,now);
      break;
    case PLUNGER:
      tick_plunger(now);
      break;
    case PLUNGER_STOP:
      if (ms>=120) {
        hw_off(MT_SYR);
        phase(BRAKING,now);
      }
      break;
    case BRAKING:
      if (ms<(route.axis==MT_SYR ? 280u : 400u)) break;
      if (route.axis==MT_TRAY) {
        // Home finishes at vial 1. Apply its trim before counting onward.
        if (tray.homing) tray_from(1,now,pins);
        else tray_arrived(pins);
        break;
      }
      if (route.axis==MT_X) {
        needle.station=route.target;
        needle.x_contact=pins&MT_X_SW;
      }
      if (route.axis==MT_Y) {
        if (route.target ? !(pins&MT_Y_SW) : ((pins&MT_Y_SW) || !needle.home_edge))
          return finish_route(MT_NO_EDGE);
        needle.down=needle.locked=route.target;
      }
      if (route.axis==MT_SYR) {
        int delta=(int)pos.value-(int)route.target;
        if (!route.recipe && !pos.stable && ms<800) break;
        if ((!route.recipe && !pos.stable) || delta>PLUNGER_TOLERANCE || (!route.empty && delta< -PLUNGER_TOLERANCE))
          return finish_route(MT_OUTSIDE_TARGET);
      }
      finish_route(MT_ARRIVED);
      break;
    default: break;
  }
}
