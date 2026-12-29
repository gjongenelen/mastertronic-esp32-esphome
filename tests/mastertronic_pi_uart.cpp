// Standalone Pi replacement test. Only a C++17 compiler is required.
// Fixed vectors use struct.pack("<4B7IH", ...) and binascii.crc_hqx(data, 0xffff).
#include "../esphome/mastertronic_pi_panel.h"
#include <cassert>
#include <deque>

struct Uart {
  std::deque<uint8_t> in;
  std::string sent;
  MtFrame request{};

  int available() const { return static_cast<int>(in.size()); }
  bool read_array(uint8_t *data, size_t n) {
    if (in.size() < n) return false;
    while (n--) { *data++ = in.front(); in.pop_front(); }
    return true;
  }
  void write_array(const uint8_t *data, size_t n) {
    assert(sent.empty() && n == 36);
    std::memcpy(&request, data, n);
    for (size_t i = 0; i < n; ++i) {
      char pair[3];
      std::snprintf(pair, sizeof(pair), "%02x", unsigned(data[i]));
      sent += pair;
    }
  }
  void expect(const char *hex) {
    assert(sent == hex);
    sent.clear();
  }
  void reply(uint32_t state, uint32_t data = 0, uint32_t feedback = 0, uint16_t result = MT_OK) {
    MtFrame r{};
    r.op = request.op | 0x80;
    r.channel = request.channel;
    r.session = request.session;
    r.seq = request.seq;
    r.a = state;
    r.b = feedback;
    r.d = data;
    r.result = result;
    mt_pack(&r);
    const auto *p = reinterpret_cast<const uint8_t *>(&r);
    in.insert(in.end(), p, p + sizeof(r));
  }
};

// Exercise the controller via complete wire replies, including a contact
// pulse too short for the next STATUS to see it in the digital inputs.
struct JogBench {
  mastertronic::Controller board;
  mastertronic::References ref{108,711,110};
  Uart uart;
  uint32_t now=0;
  unsigned adc, pins=(MT_CONTACTS&~MT_Y_SW)|MT_SYR_FEEDBACK|MT_ADC_STABLE;
  static constexpr unsigned limit=MT_LIMIT<<16;

  void tick(unsigned dt) { now+=dt; board.poll(&uart,now); }
  void ack(unsigned op,unsigned state,unsigned info=0,unsigned result=MT_OK) {
    assert(!uart.sent.empty() && uart.request.op==op);
    uart.sent.clear();
    uart.reply(state,info,(adc<<16)|pins,result);
    tick(5);
  }
  explicit JogBench(unsigned initial=109,bool extended=true) : adc(initial) {
    if (!extended) pins=MT_CONTACTS&~MT_Y_SW;
    board.connect(101);
    tick(0);
    assert(uart.request.b==(MT_SYR_FEEDBACK|MT_JOG_CAP|MT_RECIPE_REQUEST|MT_TITRATE_REQUEST));
    ack(MT_HELLO,0,MT_SIGNATURE);
    assert(board.inputs==(MT_CONTACTS&~MT_Y_SW));
    board.arm(); tick(5);
    ack(MT_ARM,MT_ARMED,MT_AXIS_CAP);
  }
  void start(unsigned ch,unsigned dir,unsigned mapping=2,unsigned ms=500) {
    const char *axes[]={"x","y","tray","syringe"};
    assert(ch>=MT_X && ch<=MT_SYR);
    assert(mastertronic::panel::jog(board,axes[ch-MT_X],dir,ms,ref,mapping));
    tick(5);
    assert(uart.request.channel==ch && uart.request.b==dir && uart.request.a==ms);
    ack(MT_START,MT_ARMED|MT_BIT(ch),MT_AXIS_CAP|((ch-MT_X)<<26)|adc);
  }
  void halt(unsigned reason,unsigned changed=0,unsigned faults=MT_LIMIT) {
    const unsigned info=MT_AXIS_CAP|(reason<<28)|((board.movement.ch-MT_X)<<26)|
        (55u<<17)|(changed<<12)|adc;
    tick(95);
    ack(MT_STATUS,faults<<16,info);
  }
  void settle() {
    assert(board.finishing_jog() && !board.armed && !board.idle() && !board.can_reset());
    assert(mastertronic::panel::status(board)=="Checking stop");
    for (int i=0;i<2;++i) {
      tick(95);
      ack(MT_STATUS,limit);
    }
  }
  void finish() {
    assert(!board.mask && board.finishing_jog());
    ack(MT_CLEAR,0);
    ack(MT_ARM,MT_ARMED,MT_AXIS_CAP);
    assert(board.idle() && board.armed && !board.finishing_jog() && !board.fault);
    tick(95);
    ack(MT_STATUS,MT_ARMED,MT_AXIS_CAP);
    assert(uart.sent.empty() && board.idle());
  }
  void locked() {
    assert(board.fault && !board.armed && !board.mask && !board.finishing_jog());
    assert(!mastertronic::panel::jog(board,"tray",1,500));
    assert(uart.sent.empty());
  }
};

static void recover_scale() {
  using namespace mastertronic;
  using panel::restore_syringe_reference;
  JogBench b(109);
  References ref{110};
  ref[OPT_SENSOR]=123;
  const References original=ref;
  assert(!restore_syringe_reference(b.board,ref,110,711,.11f));
  b.board.disarm(); b.tick(5); b.ack(MT_DISARM,0);
  assert(!restore_syringe_reference(b.board,ref,108,711,.11f));
  assert(!restore_syringe_reference(b.board,ref,110,111,.11f));
  assert(!restore_syringe_reference(b.board,ref,110,711,NAN));
  assert(!restore_syringe_reference(b.board,ref,110,65535,.11f));
  b.adc=215; b.tick(95); b.ack(MT_STATUS,0);
  assert(!restore_syringe_reference(b.board,ref,110,711,.11f));
  b.adc=109; b.tick(95); b.ack(MT_STATUS,0);
  assert(ref==original);
  assert(restore_syringe_reference(b.board,ref,110,711,.11f));
  assert(ref[ZERO_ADC]==110 && ref[KNOWN_ADC]==711 && ref[MICROLITERS]==110 && ref[OPT_SENSOR]==123);
  assert(!restore_syringe_reference(b.board,ref,110,700,.20f));
  assert(syringe_ml(ref,109)==0 && syringe_ml(ref,711)==.11f);
  assert(std::abs(syringe_ml(ref,1109)-.18284526f)<1e-6f);
  // Every 12-bit reading, including empty, both rails, the first step
  // after zero and the counts immediately around the second reference.
  for (int adc=0;adc<=4095;++adc) {
    const double expected=adc>110 ? (adc-110)*.11/601. : 0.;
    assert(std::abs(syringe_ml(ref,adc)-expected)<1e-7);
  }
  b.tick(10);
  assert(b.uart.sent.empty() && !b.board.armed);
}

static void syringe_range_stops() {
  using namespace mastertronic;
  // The range check stops the current jog even when the next STATUS
  // already shows a valid reading. Do not retry the unfinished portion.
  struct Trace { unsigned start, direction, peak, rest; };
  for (auto trace : {Trace{128,1,30,149}, Trace{3538,2,4095,3630}, Trace{3896,2,4070,3993}}) {
    JogBench b(trace.start);
    b.ref={110,711,110};
    b.start(MT_SYR,trace.direction);
    b.adc=trace.peak; b.halt(MT_AXIS_ADC_RANGE);
    assert(!b.board.mask && b.board.movement.adc1==trace.peak);
    b.adc=trace.rest; b.settle(); b.finish();
    assert(b.board.adc==trace.rest && b.board.last_result=="Syringe stopped");
    assert(panel::movement(b.board.movement)=="Syringe stopped / 55 ms");
  }
  for (auto rail : {0u,30u,4070u,4095u}) {
    JogBench stuck(3538); stuck.start(MT_SYR,2);
    stuck.adc=rail; stuck.halt(MT_AXIS_ADC_RANGE);
    for (int i=0;i<6;++i) { stuck.tick(95); stuck.ack(MT_STATUS,JogBench::limit); }
    stuck.locked();
  }
  JogBench unstable(3538); unstable.start(MT_SYR,2);
  unstable.adc=4095; unstable.halt(MT_AXIS_ADC_RANGE);
  for (int i=0;i<6;++i) {
    unstable.adc=i%2 ? 3630 : 3600;
    unstable.tick(95); unstable.ack(MT_STATUS,JogBench::limit);
  }
  unstable.locked();
  JogBench slow(128); slow.start(MT_SYR,1); slow.adc=30; slow.halt(MT_AXIS_ADC_RANGE);
  slow.tick(95); slow.ack(MT_STATUS,JogBench::limit);
  slow.adc=149; slow.pins&=~MT_ADC_STABLE; slow.settle();
  assert(slow.uart.sent.empty());
  slow.pins|=MT_ADC_STABLE; slow.settle(); slow.finish();
  JogBench missing(128); missing.start(MT_SYR,1); missing.adc=8191;
  missing.halt(MT_AXIS_ADC_RANGE); missing.locked();
  JogBench mixed(3538); mixed.start(MT_SYR,2); mixed.adc=4095;
  mixed.halt(MT_AXIS_ADC_RANGE,0,MT_LIMIT|MT_LEAK); mixed.locked();
  JogBench contact(3538); contact.start(MT_SYR,2); contact.adc=4095;
  contact.halt(MT_AXIS_ADC_RANGE,MT_X_SW); contact.locked();
  JogBench drift(3538); drift.start(MT_SYR,2); drift.adc=4095;
  drift.halt(MT_AXIS_ADC_RANGE); drift.adc=3630; drift.settle();
  drift.adc=4095; drift.ack(MT_CLEAR,0);
  assert(!drift.board.armed && drift.uart.request.op==MT_KILL);
  JogBench cancel(3538); cancel.start(MT_SYR,2); cancel.adc=4095;
  cancel.halt(MT_AXIS_ADC_RANGE); cancel.board.stop(); cancel.tick(5);
  assert(cancel.uart.request.op==MT_KILL && cancel.board.stopped());
  std::puts("Syringe range stops passed: both rails, settling, interruption and fault isolation");
}

static void axis_sensor_stops() {
  using namespace mastertronic;
  for (auto ch : {MT_X,MT_Y}) {
    const unsigned own=ch==MT_X ? MT_X_SW : MT_Y_SW;
    const unsigned other=ch==MT_X ? MT_Y_SW : MT_X_SW;
    const std::string note=ch==MT_X ? "X sensor changed" : "Y sensor changed";
    // Both edges and a short pulse, without a saved direction. Each new
    // tap must work on the same connection without a second manual ARM.
    JogBench b(3973);
    for (unsigned dir : {1u,2u,1u}) {
      b.start(ch,dir,0);
      b.pins^=own;
      b.halt(MT_AXIS_EDGE,own);
      b.finish();
      assert(b.board.last_result==note && panel::status(b.board)=="Ready");
      assert(panel::movement(b.board.movement)==note+" / 55 ms");
    }
    JogBench pulse; pulse.start(ch,2);
    pulse.halt(MT_AXIS_EDGE,own); pulse.finish();
    for (unsigned changed : {0u,other,own|other,own|MT_INDEX,own|MT_HOME}) {
      JogBench invalid; invalid.start(ch,1);
      invalid.halt(MT_AXIS_EDGE,changed); invalid.locked();
    }
    JogBench mismatch; mismatch.start(ch,2);
    mismatch.pins^=other;
    mismatch.halt(MT_AXIS_EDGE,own); mismatch.locked();
    JogBench leak; leak.start(ch,1);
    leak.halt(MT_AXIS_EDGE,own,MT_LIMIT|MT_LEAK); leak.locked();
    JogBench stall; stall.start(ch,2);
    stall.halt(MT_AXIS_STALL,own); stall.locked();
    JogBench cancel; cancel.start(ch,1); cancel.halt(MT_AXIS_EDGE,own);
    // CLEAR is on the wire. An emergency stop preempts its reply.
    assert(cancel.uart.request.op==MT_CLEAR);
    cancel.uart.sent.clear();
    cancel.board.stop(); cancel.tick(5);
    assert(cancel.uart.request.op==MT_KILL && cancel.board.stopped());
    JogBench raw; assert(raw.board.drive(ch,1,500)); raw.tick(5);
    raw.ack(MT_START,MT_ARMED|MT_BIT(ch)); raw.halt(MT_AXIS_EDGE,own);
    raw.locked();
  }
  std::puts("Manual X/Y sensor stops passed: both edges, repeated taps, pulses and fault isolation");
}

static void manual_jogs() {
  using namespace mastertronic;
  References ref{108,711,110};
  for (auto v:{105,107,108}) assert(syringe_ml(ref,v)==0.f);
  assert(syringe_ml(ref,109)>0.f && syringe_ml(ref,710)<.11f && syringe_ml(ref,712)>.11f);
  for (auto v:{0,30,31}) assert(syringe_ml(ref,v)==0.f);
  for (auto v:{4096,65535}) assert(std::isnan(syringe_ml(ref,v)));
  assert(std::abs(syringe_ml(ref,309)-.11f/3)<1e-6f);
  assert(syringe_ml(ref,717)>.11f);
  assert(std::abs(syringe_ml(ref,937)-.1512272f)<1e-6f);
  assert(std::abs(syringe_ml(ref,1109)-.18260365f)<1e-6f);
  assert(syringe_ml(ref,1314)==.22f);
  assert(std::isfinite(syringe_ml(ref,4063)));
  References descending{3000,2397,110};
  assert(!set_syringe_reference(descending,2397,.11f));
  assert(syringe_ml(descending,1999)==0.f && std::isnan(syringe_ml(descending,3006)));
  JogBench tray;
  for (auto change:{MT_INDEX,MT_HOME}) {
    tray.start(MT_TRAY,1);
    tray.halt(MT_AXIS_EDGE,change);
    tray.finish();
    assert(tray.board.last_result==(change==MT_HOME ? "Carousel home" : "Carousel index"));
  }
  for (unsigned change:{0u, unsigned(MT_X_SW),unsigned(MT_INDEX|MT_Y_SW)}) {
    JogBench b; b.start(MT_TRAY,1); b.halt(MT_AXIS_EDGE,change); b.locked();
  }
  JogBench leak; leak.start(MT_TRAY,1);
  leak.halt(MT_AXIS_EDGE,MT_INDEX,MT_LEAK|MT_LIMIT); leak.locked();
  JogBench denied; denied.start(MT_TRAY,2); denied.halt(MT_AXIS_EDGE,MT_INDEX);
  denied.ack(MT_CLEAR,JogBench::limit,0,MT_REJECT); denied.locked();
  JogBench disabled; disabled.start(MT_TRAY,1); disabled.halt(MT_AXIS_EDGE,MT_INDEX);
  disabled.board.disarm(); disabled.ack(MT_CLEAR,0); disabled.ack(MT_DISARM,0);
  assert(!disabled.board.armed && disabled.uart.sent.empty());
  JogBench stale; stale.start(MT_TRAY,2); stale.halt(MT_AXIS_EDGE,MT_INDEX); stale.finish();
  stale.tick(95); stale.ack(MT_STATUS,JogBench::limit,stale.board.movement.report);
  stale.locked();
  JogBench draw;
  assert(panel::jog(draw.board,"syringe",1,500,ref,2));
  draw.tick(10);
  assert(draw.uart.sent.empty() && draw.board.last_result=="Syringe already empty");
  draw.start(MT_SYR,2); draw.adc=152; draw.halt(MT_AXIS_ADC_DELTA);
  draw.adc=154; draw.settle(); draw.finish();
  assert(draw.board.last_result=="First draw stopped");
  JogBench empty(288);
  empty.start(MT_SYR,1); empty.adc=117; empty.halt(MT_AXIS_ADC_DELTA);
  empty.adc=107; empty.settle(); empty.finish();
  assert(empty.board.last_result=="Syringe empty");
  // A 300 ms dispense hits the seal. The MCU reports the rebound at 239,
  // then the stationary plunger settles at 109. Never restart the drive.
  JogBench bounce(190);
  bounce.start(MT_SYR,1,2,300); bounce.adc=239; bounce.halt(MT_AXIS_ADC_DELTA);
  assert(bounce.board.movement.adc0==190 && bounce.board.movement.adc1==239);
  bounce.adc=109; bounce.settle(); bounce.finish();
  assert(bounce.board.last_result=="Syringe empty");
  assert(panel::jog(bounce.board,"syringe",1,300,ref,2));
  bounce.tick(5); assert(bounce.uart.sent.empty());
  bounce.start(MT_SYR,2,2,300);
  JogBench late(190);
  late.start(MT_SYR,1,2,300); late.adc=239; late.halt(MT_AXIS_ADC_DELTA);
  late.settle(); assert(late.uart.sent.empty());
  late.pins&=~MT_ADC_STABLE; late.adc=109; late.settle();
  late.pins|=MT_ADC_STABLE; late.settle(); late.finish();
  JogBench stuck(190);
  stuck.start(MT_SYR,1,2,300); stuck.adc=239; stuck.halt(MT_AXIS_ADC_DELTA);
  for (int i=0;i<6;++i) { stuck.tick(95); stuck.ack(MT_STATUS,JogBench::limit); }
  stuck.locked();
  JogBench cancelled(190);
  cancelled.start(MT_SYR,1,2,300); cancelled.adc=239; cancelled.halt(MT_AXIS_ADC_DELTA);
  cancelled.board.disarm(); cancelled.adc=109; cancelled.tick(5);
  cancelled.ack(MT_DISARM,JogBench::limit); cancelled.locked();
  JogBench approaching(150);
  approaching.start(MT_SYR,1); approaching.tick(5); approaching.adc=112;
  approaching.ack(MT_STATUS,MT_ARMED|MT_BIT(MT_SYR),MT_AXIS_CAP);
  assert(approaching.uart.request.channel==MT_SYR);
  approaching.ack(MT_STOP,MT_ARMED,MT_AXIS_CAP);
  assert(approaching.board.idle() && approaching.board.armed);
  assert(approaching.board.last_result=="Syringe empty");
  for (unsigned why:{MT_AXIS_OTHER,MT_AXIS_ADC_RANGE,MT_AXIS_STALL}) {
    JogBench b; b.start(MT_SYR,2); b.adc=154; b.halt(why); b.locked();
  }
  JogBench reverse; reverse.start(MT_SYR,2); reverse.adc=70;
  reverse.halt(MT_AXIS_ADC_DELTA);
  for (int i=0;i<6;++i) { reverse.tick(95); reverse.ack(MT_STATUS,JogBench::limit); }
  assert(reverse.board.last_result=="Syringe - Unexpected syringe movement");
  reverse.locked();
  JogBench mid(430); mid.start(MT_SYR,2); mid.adc=477; mid.halt(MT_AXIS_ADC_DELTA);
  mid.settle(); mid.finish(); assert(mid.board.last_result=="Syringe stopped");
  JogBench unstable; unstable.start(MT_SYR,2); unstable.adc=154;
  unstable.pins&=~MT_ADC_STABLE;
  unstable.halt(MT_AXIS_ADC_DELTA);
  for (int i=0;i<7;++i) { unstable.tick(95); unstable.ack(MT_STATUS,JogBench::limit); }
  assert(unstable.board.last_result=="Syringe - Unexpected syringe movement");
  unstable.locked();
  JogBench wet; wet.start(MT_SYR,2); wet.adc=153; wet.halt(MT_AXIS_ADC_DELTA);
  wet.pins|=MT_WET; wet.tick(95); wet.ack(MT_STATUS,JogBench::limit); wet.locked();
  JogBench drift; drift.start(MT_SYR,2); drift.adc=154; drift.halt(MT_AXIS_ADC_DELTA);
  drift.settle(); drift.adc=70; drift.ack(MT_CLEAR,0);
  assert(!drift.board.armed && drift.uart.request.op==MT_KILL);
  JogBench unverified; unverified.start(MT_SYR,2,0); unverified.adc=154;
  unverified.halt(MT_AXIS_ADC_DELTA); unverified.locked();
  JogBench legacy(108,false); legacy.start(MT_SYR,2); legacy.adc=154;
  legacy.halt(MT_AXIS_ADC_DELTA); legacy.locked();
  JogBench off; off.start(MT_SYR,2); off.adc=154; off.halt(MT_AXIS_ADC_DELTA);
  off.board.stop(); off.tick(5); assert(off.uart.request.op==MT_KILL && off.board.stopped());
  std::puts("Manual jogs passed: carousel, syringe, jitter, fault isolation, disarm and emergency stop");
}

static void recoverable_commands() {
  for (auto code:{MT_REJECT,MT_BUSY,MT_RANGE,MT_IO_ERR}) {
    JogBench b;
    assert(b.board.drive(MT_B,1,300) && b.board.drive(MT_A,1,300));
    b.tick(5); b.ack(MT_START,MT_ARMED,0,code);
    assert(b.board.idle() && b.board.armed && b.uart.sent.empty());
    assert(b.board.last_result==std::string("START - ")+mastertronic::result_name(code));
  }
  JogBench lcd;
  lcd.board.automatic_lcd(); lcd.tick(5);
  lcd.ack(MT_LINE,MT_ARMED,0,MT_IO_ERR);
  assert(lcd.board.idle() && lcd.board.armed && lcd.board.lcd.failed);
  assert(lcd.board.last_result=="LINE - I/O error" && lcd.uart.sent.empty());
  JogBench denied; denied.start(MT_Y,1); denied.halt(MT_AXIS_EDGE,MT_Y_SW);
  denied.ack(MT_CLEAR,0); denied.ack(MT_ARM,0,MT_AXIS_CAP,MT_REJECT);
  assert(denied.board.idle() && !denied.board.armed && denied.board.last_result=="ARM - Rejected");
  for (unsigned value:{30u,4095u}) {
    JogBench b;
    assert(b.board.manual_jog(MT_SYR,2,500,b.ref,2)); b.tick(5);
    b.adc=value;
    b.ack(MT_START,JogBench::limit,MT_AXIS_CAP|(MT_AXIS_ADC_RANGE<<28)|(3u<<26)|value,MT_REJECT);
    b.adc=110; b.settle(); b.finish();
    assert(b.board.last_result=="Syringe not started");
  }
  for (int delay:{300,305,400}) {
    JogBench slow;
    slow.tick(95); slow.uart.sent.clear();
    slow.uart.reply(MT_ARMED,MT_AXIS_CAP,slow.pins|(slow.adc<<16));
    slow.tick(delay);
    assert(slow.board.online==(delay<400));
    assert(slow.uart.request.op==(delay<400 ? MT_STATUS : MT_KILL));
  }
  JogBench active; active.start(MT_X,1);
  active.tick(95); active.uart.sent.clear();
  active.uart.reply(MT_ARMED|MT_BIT(MT_X),MT_AXIS_CAP,active.pins);
  active.tick(300);
  assert(!active.board.online && active.uart.request.op==MT_KILL);
  JogBench lost; lost.tick(95); lost.uart.sent.clear(); lost.tick(300);
  assert(!lost.board.online && lost.uart.request.op==MT_KILL);
}

int main() {
  using namespace mastertronic;
  recover_scale();
  recoverable_commands();
  manual_jogs();
  axis_sensor_stops();
  syringe_range_stops();
  assert(panel::direction_labels({"Unverified", "Unverified", "Unverified", "Dispense"}) == "Syringe Dispense");
  Optics scan{};
  References refs{};
  const unsigned counts[] = {2, 2639, 2099, 1691};
  for (unsigned i = 0; i < 4; ++i) assert(scan.store(i, 0x29500000 | counts[i], true));
  assert(scan.summary() == "D 2 R 2639 G 2099 B 1691");
  assert(scan.save(refs));
  for (unsigned i = 1; i < 4; ++i) assert(scan.relative(refs, i) == 100);
  scan.clear();
  for (unsigned i = 0; i < 4; ++i) assert(scan.store(i, 0x29500000, true));
  assert(scan.summary() == "D 0 R 0 G 0 B 0" && !scan.save(refs));
  assert(refs[RED] == 2639);
  mastertronic::Controller pi;
  Uart uart;
  pi.connect(0x12345678);
  pi.poll(&uart, 0);
  uart.expect("a55a010078563412010000004d494f32009600004d4f56314445503152494e3200005337");
  uart.reply(0, 0x324f494d);
  pi.poll(&uart, 5);
  assert(pi.online && !pi.armed);
  pi.arm();
  pi.poll(&uart, 10);
  uart.expect("a55a0300785634120200000000000000000000000000000000000000000000000000783a");
  uart.reply(0x8000);
  pi.poll(&uart, 15);
  assert(pi.armed && !pi.long_jog);
  assert(!pi.drive(MT_X, 1, 101));
  assert(pi.drive_pumps(800, 350, 600, 900, 5000));
  pi.poll(&uart, 20);
  uart.expect("a55a0b0f7856341203000000200388135e01000058020000840300000000000000003b46");
  uart.reply(0x800f);
  pi.poll(&uart, 25);
  assert(pi.mask == 15);
  pi.poll(&uart, 119);
  assert(uart.sent.empty());
  pi.poll(&uart, 120);
  uart.expect("a55a02007856341204000000000000000000000000000000000000000000000000001bba");
  pi.disarm();
  pi.poll(&uart, 225);
  assert(uart.sent.empty());  // Wait for STATUS before sending DISARM.
  uart.reply(0x800f);
  pi.poll(&uart, 230);
  uart.expect("a55a0a0078563412050000000000000000000000000000000000000000000000000008fc");
  pi.poll(&uart, 530);  // Missing DISARM acknowledgement.
  uart.expect("a55a070078563412060000000000000000000000000000000000000000000000000087de");
  assert(!pi.online && !pi.armed);
  std::puts("Pi UART vectors, heartbeat, serialization and stop timeout passed");
}
