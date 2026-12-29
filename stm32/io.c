#include "io.h"

// Only the timer ISR generates step edges. The dispatcher and 1 ms checks
// run in the main loop, including while bytes are being sent to the ESP.
static struct {
  uint32_t session, seq, last, mask, fault;
  uint32_t end[MT_COUNT], guard, initial;
  uint32_t begin, progress, report;
  uint16_t adc_ref, target, low, high, report_ms;
  uint8_t armed, encoder, extended, position_cap, rising, reached, forward, reverse;
  uint8_t jog_cap, settling;
  uint16_t stationary;
  uint32_t stopped, stationary_since;
} io;

// Keep motor timing independent of the ADC. A UART request can call
// mt_tick again in the same millisecond.
enum { ADC_WINDOW=5, ADC_DRIVE_MS=2, ADC_SETTLE_MS=10, ADC_IDLE_MS=50 };
static struct {
  uint32_t last, since, tick, released;
  uint16_t samples[ADC_WINDOW], value, low, high;
  uint8_t initialized, count, index, tracking, stable, refilling, burst, coast;
} pos={.value=0xffff, .burst=ADC_WINDOW};
static MtFrame preflight;

static void reset_stability(void) {
  pos.tracking=pos.stable=0;
}

static int syringe_holding(void);
static int syringe_braking(void);

static void fresh_window(uint32_t now) {
  pos.index=pos.count=0;
  pos.burst=ADC_WINDOW;
  pos.last=now;
}

static int lost_position(uint16_t value) {
  pos.count=pos.index=0;
  pos.refilling=1;
  pos.value=value;
  reset_stability();
  return 1;
}

// Sort a copy: the ring must retain acquisition order for the next update.
static uint16_t median5(void) {
  uint16_t sorted[ADC_WINDOW];
  for (unsigned i=0;i<ADC_WINDOW;++i) {
    unsigned j=i;
    const uint16_t x=pos.samples[i];
    while (j && sorted[j-1]>x) {
      sorted[j]=sorted[j-1];
      --j;
    }
    sorted[j]=x;
  }
  return sorted[ADC_WINDOW/2];
}

static int sample_position(uint32_t now) {
  const int syringe=(io.mask&MT_BIT(MT_SYR))!=0;
  // Rinse can run B or B+C with the syringe. Feedback takes precedence
  // until the syringe itself has completed its stroke and settled.
  if (!syringe && (io.mask & (MT_PUMP_MASK|MT_BIT(MT_MIX)|MT_AXES))) {
    fresh_window(now); // Hold the last published value throughout the pause.
    return 0;
  }
  if (pos.coast && now-pos.released>=300u) pos.coast=0;
  unsigned interval=ADC_IDLE_MS;
  if (pos.burst || (syringe && !syringe_braking())) interval=ADC_DRIVE_MS;
  else if (syringe || io.settling || pos.coast) interval=ADC_SETTLE_MS;
  if (now-pos.last<interval) return 0;
  pos.last=now;
  if (pos.burst) --pos.burst;
  const uint16_t raw=hw_adc();
  // No conversion is not an ADC value. After a confirmed gap we still
  // require five fresh in-range samples before resuming the same stroke.
  if (raw>4095 || (pos.refilling && (raw<MT_ADC_LOW || raw>MT_ADC_HIGH)))
    return lost_position(raw);
  pos.samples[pos.index]=raw;
  if (++pos.index==ADC_WINDOW) pos.index=0;
  if (pos.count<ADC_WINDOW && ++pos.count<ADC_WINDOW) {
    if (pos.refilling) pos.value=0xffff;
    return 0;
  }
  const uint16_t median=median5();
  if (median<MT_ADC_LOW || median>MT_ADC_HIGH) return lost_position(median);
  pos.value=median;
  pos.refilling=0;
  if ((io.mask&MT_BIT(MT_SYR)) && !syringe_holding()) { reset_stability(); return 1; }
  if (pos.value<pos.low) pos.low=pos.value;
  if (pos.value>pos.high) pos.high=pos.value;
  if (!pos.tracking || pos.high-pos.low>(int)MT_ADC_MARGIN) {
    pos.tracking=1;
    pos.low=pos.high=pos.value;
    pos.since=now;
  }
  pos.stable=now-pos.since>=200u;
  return 1;
}

static void off(unsigned ch) {
  // A normal position move has already settled during the brake hold.
  if (ch==MT_SYR && (io.mask&MT_BIT(ch)) && !syringe_holding()) {
    pos.released=pos.tick;
    pos.coast=1;
  }
  hw_off(ch);
  io.mask &= ~MT_BIT(ch);
}

#include "position.h"

static void halt(unsigned reason) {
  cancel_route();
  if (io.mask&MT_BIT(MT_Y)) needle.depth=MT_DEPTH_UNKNOWN;
  for (unsigned ch=0; ch<MT_COUNT; ++ch)
    if (io.mask & MT_BIT(ch)) off(ch);
  io.armed=0;
  io.settling=0;
  io.fault |= reason;
}

void mt_corrupt(void) {
  if (io.armed || io.mask) halt(MT_CORRUPT);
}

// Preserve the sample which actually stopped a jog. The next ESP poll can
// arrive long after a short input transition has disappeared.
static void record_axis(unsigned ch, unsigned reason, uint32_t now,
                        unsigned changed, uint16_t adc) {
  const uint32_t elapsed=now-io.begin;
  io.report_ms=(uint16_t)(elapsed>65535u ? 65535u : elapsed);
  io.report=(reason<<28)|((ch-MT_X)<<26)|((changed&MT_CONTACTS)<<12)|(adc&8191u);
}

static void track_travel(uint32_t now, uint16_t adc, int distance) {
  if (distance>=6) {
    if (++io.forward>=3) {
      io.adc_ref=adc;
      io.progress=now;
      io.forward=0;
    }
  } else io.forward=0;
}

static unsigned check_position(uint32_t now, uint16_t adc) {
  // Timed PI jogs have no target or expected ADC direction. A change
  // either way counts as travel, including a rebound at the seal.
  if (io.jog_cap && !io.target) {
    const int diff=(int)adc-io.adc_ref;
    track_travel(now,adc,diff<0 ? -diff : diff);
    return MT_AXIS_NONE;
  }
  const int delta=io.rising ? (int)adc-io.adc_ref : (int)io.adc_ref-adc;
  if (delta < -30) {
    if (++io.reverse>=3) return MT_AXIS_ADC_DELTA;
  } else io.reverse=0;
  track_travel(now,adc,delta);
  if (io.target && (io.rising ? adc>=io.target : adc<=io.target)) {
    if (++io.reached>=3) return MT_AXIS_TARGET;
  } else io.reached=0;
  return MT_AXIS_NONE;
}

// Only an out-of-range ADC sample starts this check. Never resume the
// stopped drive. Keep the original stop sample in the axis report.
static void settle_syringe(uint32_t now, unsigned inputs) {
  const unsigned changed=(inputs^io.initial)&MT_CONTACTS;
  if (changed) {
    record_axis(MT_SYR,MT_AXIS_OTHER,io.stopped,changed,pos.value);
    halt(MT_LIMIT);
    return;
  }
  if (pos.stable) {
    int drift=(int)pos.value-io.stationary;
    if (!io.stationary || drift>5 || drift< -5) {
      io.stationary=pos.value;
      io.stationary_since=now;
    } else if (now-io.stationary_since>=100u) {
      io.settling=0;
      return;
    }
  } else io.stationary=0;
  if (now-io.stopped>=600u) halt(MT_LIMIT);
}

static void begin_settling(uint32_t now) {
  io.stopped=now;
  io.settling=1;
  io.stationary=0;
  reset_stability();
}

static void check_axis(unsigned ch, uint32_t now, uint32_t inputs, int fresh) {
  if (ch==MT_Y) poll_jog_y(now);
  const unsigned changed=(inputs^io.initial)&MT_CONTACTS;
  const unsigned own=ch==MT_X ? MT_X_SW : ch==MT_Y ? MT_Y_SW :
                     ch==MT_TRAY ? MT_INDEX|MT_HOME : 0;
  const uint16_t adc=pos.value;
  unsigned why=MT_AXIS_NONE;
  int reached=0;
  if (changed & ~own) why=MT_AXIS_OTHER;
  else if (ch==MT_SYR && (adc<io.low || adc>io.high)) why=MT_AXIS_ADC_RANGE;
  else if (changed) why=MT_AXIS_EDGE;
  else if (ch==MT_SYR && io.position_cap && io.target && fresh &&
           (int32_t)(now-io.end[ch])<=0 &&
           (io.rising ? adc>=io.target : adc<=io.target)) {
    // Power off at the first filtered crossing, including at the deadline.
    reached=1;
    why=MT_AXIS_TARGET;
  }
  else if ((int32_t)(now-io.end[ch])>=0) why=MT_AXIS_TIME;
  else {
    // Long jogs require continuing feedback. Never extend the command deadline.
    if (ch==MT_X) {
      uint32_t level=hw_encoder(ch);
      if (level!=io.encoder) { io.encoder=level; io.progress=now; }
    } else if (ch==MT_SYR && fresh) {
      why=check_position(now,adc);
      reached=why==MT_AXIS_TARGET && io.reached>=3;
    }
    if (!why && ch!=MT_TRAY && now-io.progress>=100u) why=MT_AXIS_STALL;
  }
  if (!why) return;
  record_axis(ch,why,now,changed,adc);
  if (ch==MT_Y) {
    if (needle.jogging_up && why==MT_AXIS_EDGE && !(inputs&MT_Y_SW)) {
      needle.locked=0;
      needle.depth=0;
    } else if (needle.teach && (why==MT_AXIS_TIME || why==MT_AXIS_EDGE)) {
      needle.released=now;
      needle.coasting=1;
    }
  }
  if (io.jog_cap && why==MT_AXIS_EDGE) off(ch);
  else if (io.jog_cap && ch==MT_SYR && !io.target && why==MT_AXIS_STALL) {
    // At rest with a valid ADC, end this tap and report the stop to the
    // operator. No automatic retry and no latched fault on a timed jog.
    off(ch);
  } else if (io.jog_cap && ch==MT_SYR && !io.target && adc<=4095 && why==MT_AXIS_ADC_RANGE) {
    off(ch);
    begin_settling(now);
  } else if (reached || (why==MT_AXIS_TIME && !(ch==MT_SYR && io.target))) off(ch);
  else halt(MT_LIMIT);
}

void mt_tick(uint32_t now) {
  const uint32_t inputs=hw_inputs();
  if (needle.coasting) poll_jog_y(now);
  if (!(inputs&MT_Y_SW)) needle.down=0;
  else needle.home_edge=0;
  if (tray.slot && (inputs&TRAY_PINS)!=tray.contacts) tray.slot=0;
  if (needle.station && (inputs&MT_X_SW)!=needle.x_contact) needle.station=0;
  const int tick=!pos.initialized || pos.tick!=now;
  pos.initialized=1;
  pos.tick=now;
  const int fresh=tick && sample_position(now);
  if (inputs & MT_WET) { halt(MT_LEAK); return; }
  if ((io.armed || io.mask) && now-io.last>=800u) { halt(MT_LOST); return; }
  if (route.phase!=IDLE) {
    // Drain deadlines remain independent of syringe braking and ADC gaps.
    for (unsigned ch=MT_B;ch<=MT_C;ch++)
      if ((io.mask&MT_BIT(ch)) && (int32_t)(now-io.end[ch])>=0) off(ch);
    if (tick) tick_route(now,inputs);
    return;
  }
  if (io.settling) { settle_syringe(now,inputs); return; }
  if ((io.mask & MT_BIT(MT_STEP)) && io.guard && hw_emitted()==io.guard)
    off(MT_STEP);
  for (unsigned i=0; i<MT_COUNT; ++i) {
    if (!(io.mask & MT_BIT(i))) continue;
    if (i>=MT_X) { check_axis(i,now,inputs,fresh); return; } // axes run exclusively
    if ((int32_t)(now-io.end[i])<0) continue;
    if (i==MT_STEP && io.guard) { halt(MT_TIMEOUT); return; }
    off(i);
  }
}

static void activate(unsigned ch, MtDrive v, uint32_t now) {
  if (ch==MT_TRAY) tray.slot=0;
  if (ch==MT_X) needle.station=0;
  if (ch==MT_Y) {
    needle.coasting=0;
    needle.level=io.encoder;
    if (raised(io.initial)) needle.depth=0;
    else if (!needle.locked) needle.depth=MT_DEPTH_UNKNOWN;
    needle.down=needle.home_edge=0;
    needle.jogging_up=v.value==2;
    if (!needle.jogging_up) needle.locked=1;
  }
  if (ch==MT_STEP) io.guard=v.pulses;
  io.end[ch]=now+v.duration_ms;
  io.mask|=MT_BIT(ch);
  hw_drive(ch,v.value,v.pulses,v.hz);
}

// A measured endpoint can jitter by the same amount as a stable signal.
// Only readings get this tolerance. The requested target stays inside the
// measured interval and every accepted move heads toward that target.
static unsigned position_low(unsigned low) {
  return low>MT_ADC_LOW+MT_ADC_MARGIN ? low-MT_ADC_MARGIN : MT_ADC_LOW;
}
static unsigned position_high(unsigned high) {
  return high<MT_ADC_HIGH-MT_ADC_MARGIN ? high+MT_ADC_MARGIN : MT_ADC_HIGH;
}
static unsigned position_error(const MtFrame *q) {
  if (!q->a || q->a>MT_MAX_MS) return MT_POS_DURATION;
  if (q->d<MT_ADC_LOW || q->e>MT_ADC_HIGH || q->d>=q->e) return MT_POS_BOUNDS;
  if (q->c<q->d || q->c>q->e) return MT_POS_TARGET;
  if (pos.value<position_low(q->d) || pos.value>position_high(q->e)) return MT_POS_ADC;
  if (!pos.stable) return MT_POS_UNSTABLE;
  if (pos.value==q->c) return MT_POS_ALREADY_THERE;
  if (q->b!=(pos.value>q->c ? 1u : 2u)) return MT_POS_DIRECTION;
  return MT_POS_OK;
}

static int start(const MtFrame *q, uint32_t now, uint32_t *detail) {
  if (!io.armed || io.fault) return MT_REJECT;
  if (io.settling) return MT_BUSY;
  if (route.phase!=IDLE) return MT_BUSY;
  route.report=0;
  if (q->op==MT_PUMPS) {
    MtDrive v[4];
    unsigned selected=q->channel & MT_PUMP_MASK;
    if (!mt_unpack_pumps(q,v)) return MT_RANGE;
    if (io.mask & (selected | ~MT_PUMP_MASK)) return MT_BUSY;
    // Validate the entire frame before touching a pin. All deadlines use one tick.
    for (unsigned i=0;i<4;i++)
      if (selected & MT_BIT(i)) activate(i,v[i],now);
    return MT_OK;
  }
  unsigned ch=q->channel;
  MtDrive v={q->a,q->b,q->c,q->d};
  const int position=ch==MT_SYR && (q->c || q->d || q->e);
  if (position) {
    if (io.position_cap) {
      *detail=position_error(q);
      if (*detail) return *detail>=MT_POS_UNSTABLE ? MT_REJECT : MT_RANGE;
    } else {
      if (!io.extended || !mt_valid_setpoint(q,pos.value)) return MT_RANGE;
      if (!pos.stable) return MT_REJECT;
    }
    v.pulses=v.hz=0;
  } else if (q->e || !mt_valid_drive(ch,v)) return MT_RANGE;
  if (io.mask & MT_BIT(ch)) return MT_BUSY;
  if (io.mask && (ch>MT_C || (io.mask & ~MT_PUMP_MASK))) return MT_BUSY;
  // Four valid conversions after a rail are still a partial filter.
  // Refuse the tap without driving or mistaking that for a failed ADC.
  if (io.jog_cap && ch==MT_SYR && !position && pos.count && pos.count<ADC_WINDOW) return MT_BUSY;
  if (ch>=MT_X) {
    io.initial=hw_inputs();
    if (io.initial&MT_WET) { halt(MT_LEAK); return MT_REJECT; }
    if (lateral(ch) && !raised(io.initial)) return MT_REJECT;
    io.begin=io.progress=now;
    io.adc_ref=pos.value;
    io.encoder=hw_encoder(ch);
    record_axis(ch,MT_AXIS_NONE,now,0,pos.value);
    if (ch==MT_SYR) {
      io.target=position ? q->c : 0;
      io.low=position ? q->d : MT_ADC_LOW;
      io.high=position ? q->e : MT_ADC_HIGH;
      if (position && io.position_cap) {
        io.low=position_low(q->d);
        io.high=position_high(q->e);
      }
      io.rising=q->b==2;
      io.reached=io.forward=io.reverse=0;
      reset_stability();
      if (pos.value<io.low || pos.value>io.high) {
        record_axis(ch,MT_AXIS_ADC_RANGE,now,0,pos.value);
        if (io.jog_cap && !position && pos.value<=4095)
          begin_settling(now);
        else halt(MT_LIMIT);
        return MT_REJECT;
      }
    }
  }
  activate(ch,v,now);
  return MT_OK;
}

static void move(const MtFrame *q,MtFrame *r,uint32_t now) {
  r->result=begin_route(q,now);
  // Rinse drains start with an accepted stroke, including already empty.
  if (r->result==MT_OK && q->channel==MT_SYR && q->d &&
      route.report!=mt_move_report(MT_SYR,q->a,MT_ADC_INVALID)) {
    activate(MT_B,(MtDrive){q->d,1,0,0},now);
    if (q->e) activate(MT_C,(MtDrive){q->e,1,0,0},now);
  }
}

static void finish_reply(const MtFrame *q,MtFrame *r,uint32_t now,uint32_t detail);

int mt_request(const MtFrame *q, MtFrame *r, uint32_t now) {
  // A preempting command owns the reply and cancels any unstarted stroke.
  preflight.op=0;
  mt_tick(now);
  uint32_t detail=0;
  r->op=q->op|0x80u;
  r->channel=q->channel;
  r->session=q->session;
  r->seq=q->seq;
  r->result=MT_OK;
  r->d=0;
  if (q->op==MT_KILL) {
    halt(0);
    io.session=0;
  } else if (q->op==MT_HELLO && q->session && q->seq==1 && q->a==MT_SIGNATURE) {
    halt(0);
    tray.slot=0;
    needle.station=needle.down=0;
    io.session=q->session;
    io.extended=(q->b&MT_SYR_CAP)!=0;
    io.position_cap=io.extended && (q->b&MT_POSITION_CAP);
    io.jog_cap=io.extended && (q->b&MT_JOG_CAP);
    route.enabled=io.jog_cap && q->c==MT_MOVE_COOKIE;
    needle.teach=route.enabled && !io.position_cap && q->d==MT_DEPTH_COOKIE;
    route.recipe_cap=needle.teach && q->e==MT_RINSE_COOKIE && (q->b&MT_RECIPE_REQUEST);
    route.titrate_cap=route.recipe_cap && (q->b&MT_TITRATE_REQUEST);
    needle.depth=MT_DEPTH_UNKNOWN;
    needle.coasting=0;
    route.report=0;
    io.seq=1;
    io.last=now;
    r->d=MT_SIGNATURE;
  } else if (!io.session || q->session!=io.session || q->seq!=io.seq+1u || !q->seq || q->result) {
    r->result=MT_SESSION;
  } else {
    io.seq=q->seq;
    io.last=now;
    switch (q->op) {
      case MT_STATUS: break;
      case MT_DISARM:
        if (io.jog_cap) {
          for (unsigned ch=MT_X;ch<MT_COUNT;ch++)
            if (io.mask&MT_BIT(ch)) record_axis(ch,MT_AXIS_CANCEL,now,0,pos.value);
        }
        halt(0);
        break;
      case MT_ARM:
        if (io.fault || io.mask || (hw_inputs()&MT_WET)) r->result=MT_REJECT;
        else io.armed=1;
        break;
      case MT_CLEAR:
        if (io.mask || io.armed || (hw_inputs()&MT_WET)) r->result=MT_REJECT;
        else { io.fault=0; io.report=0; io.report_ms=0; }
        break;
      case MT_START: case MT_PUMPS: case MT_MOVE:
        if (q->op!=MT_PUMPS && q->channel==MT_SYR && io.armed &&
            !io.mask && !io.fault && !io.settling && route.phase==IDLE) {
          preflight=*q;
          fresh_window(now);
          return 0;
        }
        if (q->op==MT_MOVE) move(q,r,now);
        else r->result=start(q,now,&detail);
        break;
      case MT_STOP:
        if (q->channel>=MT_COUNT) r->result=MT_RANGE;
        else {
          if (q->channel==MT_Y && (io.mask&MT_BIT(MT_Y))) needle.depth=MT_DEPTH_UNKNOWN;
          if (route.phase!=IDLE && q->channel==route.axis) cancel_route();
          else if (q->channel>=MT_X && (io.mask&MT_BIT(q->channel)))
            record_axis(q->channel,MT_AXIS_CANCEL,now,0,pos.value);
          off(q->channel);
        }
        break;
      case MT_LIGHT_READ:
        if (io.mask & ~MT_BIT(MT_LED)) r->result=MT_BUSY;
        else if (!hw_light(&r->d)) r->result=MT_IO_ERR;
        break;
      case MT_LINE:
        if (io.mask) r->result=MT_BUSY;
        else if (q->channel>1 || !hw_line(q->channel,(const uint8_t*)q+offsetof(MtFrame,a))) r->result=MT_IO_ERR;
        break;
      default: r->result=MT_REJECT;
    }
  }
  finish_reply(q,r,now,detail);
  return 1;
}

// The original sequence was consumed at reception. No actuator, including
// a drain, starts before the fifth sample. Recheck all start conditions.
int mt_finish_syringe(MtFrame *r,uint32_t now) {
  if (!preflight.op || pos.burst) return 0;
  uint32_t detail=0;
  if (preflight.op==MT_MOVE) move(&preflight,r,now);
  else r->result=start(&preflight,now,&detail);
  finish_reply(&preflight,r,now,detail);
  preflight.op=0;
  return 1;
}

static void finish_reply(const MtFrame *q,MtFrame *r,uint32_t now,uint32_t detail) {
  mt_reply_status(r,now);
  if (detail) r->d=detail;
  else if (q->op==MT_STATUS || q->op==MT_ARM || q->op==MT_STOP ||
           (q->op==MT_DISARM && io.jog_cap) ||
           (q->op==MT_START && q->channel>=MT_X)) {
    unsigned ms=io.report_ms;
    if (io.position_cap) r->b|=(ms>>4)&MT_POSITION_MS_HI;
    else if (ms>511u) ms=511u;
    r->d=MT_AXIS_CAP|io.report|((ms&511u)<<17);
  }
  if (route.report && (q->op==MT_STATUS || q->op==MT_MOVE || q->op==MT_STOP))
    r->d=route.report;
  if (q->op==MT_HELLO && route.enabled) {
    r->c=MT_MOVE_COOKIE;
    if (needle.teach) {
      r->b|=MT_DRAIN_CAP;
      if (q->e==MT_RINSE_COOKIE) r->c=MT_RINSE_COOKIE;
      if (route.recipe_cap) r->c=route.titrate_cap ? MT_TITRATE_COOKIE : MT_RECIPE_COOKIE;
    }
  }
  mt_pack(r);
}

// Refresh a deferred optical reply without executing its request again.
void mt_reply_status(MtFrame *r, uint32_t now) {
  r->a=io.mask|(io.armed ? MT_ARMED : 0)|(io.fault<<16);
  if (io.settling) r->a|=MT_SETTLING;
  r->b=hw_inputs()|((uint32_t)pos.value<<16);
  if (io.extended) r->b|=MT_SYR_CAP|(pos.stable ? MT_ADC_STABLE : 0);
  if (io.position_cap) r->b|=MT_POSITION_CAP;
  if (io.jog_cap) r->b|=MT_JOG_CAP;
  if (route.enabled && !io.position_cap) {
    r->b|=MT_DOWN_CAP|(needle.station<<MT_STATION_SHIFT);
    if (needle.locked) r->b|=MT_Y_LOCK;
    if (tray.slot) r->b|=MT_INDEXED;
    if (needle.down) r->b|=MT_DOWN_REACHED;
  }
  r->c=hw_emitted();
  if (needle.teach) {
    r->b|=MT_DEPTH_CAP;
    unsigned depth=needle.depth;
    if (needle.coasting || !(r->b&MT_Y_SW) || !needle.locked)
      depth=raised(r->b) && !(io.mask&MT_BIT(MT_Y)) ? 0u : MT_DEPTH_UNKNOWN;
    r->c=(r->c&MT_STEP_MASK)|(depth<<MT_STEP_BITS);
  }
  r->e=now;
}
