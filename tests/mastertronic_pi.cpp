// Real ESP state machine + real STM32 command engine. Mock pins, UART and time.
#include "../esphome/mastertronic_pi_program.h"
#include "../esphome/mastertronic_pi_panel.h"
#include "../esphome/mastertronic_pi_prime.h"
#include "../esphome/mastertronic_pi_recipe.h"
extern "C" {
// Link the board engine as a separate C object. Each side compiles its own
// wire definition, as it does on the two chips.
void mt_tick(uint32_t);
void mt_position_poll(uint32_t);
void mt_setup_position(const volatile int32_t *,void (*)(unsigned));
void mt_corrupt(void);
int mt_request(const MtFrame *,MtFrame *,uint32_t);
int mt_finish_syringe(MtFrame *,uint32_t);
uint32_t hw_inputs(void);
uint32_t hw_encoder(unsigned);
uint16_t hw_adc(void);
uint32_t hw_emitted(void);
void hw_drive(unsigned,uint32_t,uint32_t,uint32_t);
void hw_off(unsigned);
int hw_light(uint32_t *);
int hw_line(unsigned,const uint8_t *);
}
#include <cassert>
#include <cstdio>
#include <deque>
#include <vector>
#include <algorithm>

static uint32_t pins,active,emitted,goal,hz,now,begin_step;
static uint16_t adc=1800;
static std::vector<uint32_t> starts;
static uint32_t began[MT_COUNT], ends[MT_COUNT];
static bool stalled=false;
static unsigned light_color=0, failed_light=99;
static uint32_t optical_sensor=0x29500000;
static unsigned counts[]={0,2100,3,2400};
static std::string lcd[2];
static unsigned lcd_writes=0;
static std::vector<unsigned> light_log;
static unsigned directions[MT_COUNT];
static bool encoder_still=false;
static unsigned half_period=15;
static int manual_y=-1;
uint32_t hw_encoder(unsigned ch) {
  if (ch==MT_Y && manual_y>=0) return manual_y;
  return encoder_still ? 0u : (now/half_period)&1;
}
uint32_t hw_inputs(void) { return pins; }
uint16_t hw_adc(void) { return adc; }
uint32_t hw_emitted(void) { return emitted; }
static bool brake_on;
void hw_off(unsigned ch) {
  if(ch==MT_SYR) brake_on=false;
  active&=~MT_BIT(ch); ends[ch]=now;
}
static void simulated_brake(unsigned ch) {
  hw_off(ch);
  if(ch==MT_SYR) brake_on=true;
}
void hw_drive(unsigned ch,uint32_t value,uint32_t count,uint32_t frequency) {
  assert(!(active&MT_BIT(ch)));
  if(ch==MT_SYR) brake_on=false;
  directions[ch]=value;
  if (ch==MT_LED) light_color=value;
  if(ch==MT_STEP) {
    goal=count; hz=frequency; emitted=0; begin_step=now;
  }
  began[ch]=now; active|=MT_BIT(ch); starts.push_back(active);
}
int hw_light(uint32_t *p) {
  const unsigned color=(active&MT_BIT(MT_LED)) ? light_color : 0;
  if (color) assert(now-began[MT_LED]>=700);
  light_log.push_back(color);
  *p=optical_sensor|counts[color];
  return color!=failed_light;
}
int hw_line(unsigned row,const uint8_t *p) {
  assert(!active && row<2);
  lcd[row].assign(reinterpret_cast<const char*>(p),16);
  ++lcd_writes;
  return 1;
}
struct Bus {
  std::deque<uint8_t> in;
  bool lose=false, corrupt=false;
  unsigned sent=0;
  unsigned commands[MT_MOVE+1]{};
  int available() { return in.size(); }
  bool read_array(uint8_t *p,size_t n) {
    while (n--) { *p++=in.front(); in.pop_front(); } return true;
  }
  MtFrame r{};
  bool waiting=false;
  void write_array(const uint8_t *p,size_t n) {
    assert(n==36); ++sent;
    MtRx rx{};
    for (unsigned i=0;i<n;++i) assert(mt_byte(&rx,p[i])==(i==35));
    ++commands[rx.value.op];
    waiting=!mt_request(&rx.value,&r,now);
    if (!waiting) reply();
  }
  void tick() {
    if (waiting && mt_finish_syringe(&r,now)) {
      waiting=false;
      reply();
    }
  }
  void reply() {
    const size_t n=sizeof(r);
    if (lose) return;
    if (corrupt) r.a^=1;
    auto b=reinterpret_cast<const uint8_t*>(&r);
    in.insert(in.end(),b,b+n);
  }
} bus;
mastertronic::Controller client;
void advance(unsigned n,bool host=true) {
  while(n--) {
    now++;
    if ((active&1) && !stalled) emitted=std::min(goal?goal:UINT32_MAX,(now-begin_step)*hz/1000);
    mt_tick(now);
    bus.tick();
    if (host && now%5==0) client.poll(&bus,now);
  }
}
void arm() { client.arm(); advance(35); assert(client.armed && !active); }
void run() {
  advance(1000); assert(!bus.sent && !active);
  client.connect(105); advance(40);
  assert(client.online && !client.armed && !active);
  assert(!client.drive_pumps(100,100,100,100,5000));
  mastertronic::priming::Times times{};
  const mastertronic::panel::Values rates{8800,1050,1050,1050};
  using namespace mastertronic::priming;
  assert(!save(client,times,"tank",60000,1));
  assert(!save(client,times,"tank",-1,50));
  assert(!save(client,times,"ro",500,-1));
  assert(!save(client,times,"other",500,100));
  assert(save(client,times,"tank",1250,350));
  assert(save(client,times,"ro",750,450));
  assert(summary(times)=="1250,350,750,450");
  arm();
  assert(!client.drive(MT_A,1,0) && !client.drive(MT_C,1,60001));
  assert(!client.drive_pumps(0,0,0,0,5000));
  assert(!client.drive_pumps(-1,200,0,0,5000));
  assert(!client.drive_pumps(65540,1,1,1,5000));
  assert(!client.drive_pumps(30,10,20,60001,5000));
  assert(!client.drive_pumps(10,10,10,10,0));
  advance(100); assert(starts.empty());
  assert(!save(client,times,"ro",100,500));
  assert(!mastertronic::priming::run(client,{},"tank",0,rates,2000,now));
  assert(!mastertronic::priming::run(client,times,"tank",61,rates,2000,now));
  assert(mastertronic::priming::run(client,times,"tank",0.5f,rates,2000,now));
  advance(100);
  assert(active==9 && began[MT_STEP]==began[MT_C] && hz==2000 && goal==0);
  advance(1300);
  assert(active==8 && ends[MT_STEP]-began[MT_STEP]==1250);
  advance(450);
  assert(active==1 && ends[MT_C]-began[MT_C]==1600 && began[MT_STEP]>=ends[MT_C] && goal==4400);
  advance(2500);
  assert(client.idle() && !active && emitted==4400);
  assert(client.calibration_run()=="Sample pump 4400 pulses");
  assert(mastertronic::priming::run(client,times,"ro",0,rates,2000,now));
  advance(900);
  assert(active==4 && began[MT_A]==began[MT_B] && ends[MT_A]-began[MT_A]==750);
  advance(500);
  assert(client.idle() && !active && ends[MT_B]-began[MT_B]==1200);
  assert(client.calibration_run()=="Sample pump 4400 pulses");
  assert(mastertronic::priming::run(client,times,"tank",7.8f,rates,2000,now));
  advance(2000);
  assert(active==1 && goal==34320 && client.program_step()==2);
  advance(17500);
  assert(active==1 && goal==34320 && client.program_step()==3);
  advance(17500);
  assert(client.idle() && !active);
  assert(client.calibration_run()=="Sample pump 68640 pulses");
  assert(client.drive(MT_C,1,9200)); advance(9600);
  assert(client.calibrate_pump(MT_STEP,7.8f)==8800);
  assert(client.calibration_run()=="Pump C 9200 ms");
  assert(mastertronic::priming::run(client,times,"tank",1,rates,2000,now));
  advance(150);
  client.stop_channel(MT_C);
  advance(2000);
  assert(!active && !client.program_step() && !client.armed);
  assert(client.calibration_run()=="No completed single run");
  arm();
  assert(mastertronic::priming::run(client,times,"ro",1,rates,2000,now));
  advance(900);
  client.disarm();
  advance(1500);
  assert(!active && !client.program_step() && !client.armed);
  assert(client.calibration_run()=="No completed single run");
  arm();
  assert(mastertronic::priming::run(client,times,"ro",2,rates,2000,now));
  advance(3800);
  assert(client.calibration_run()=="Pump A 2100 ms");
  assert(client.calibrate_pump(MT_A,2)==1050);
  // Run every nonempty subset. All starts share a timestamp, ends are independent.
  for (unsigned m=1;m<=15;m++) {
    assert(client.drive_pumps(m&1?160:0,m&2?250:0,m&4?340:0,m&8?430:0,5000));
    advance(45); assert(active==m && client.mask==m);
    unsigned first=0;
    for (unsigned i=0;i<4;i++) if (m&MT_BIT(i)) {
      if (!first) first=began[i];
      assert(began[i]==first);
    }
    advance(550); assert(!active && !client.mask && client.armed && !client.fault);
    for (unsigned i=0;i<4;i++) if (m&MT_BIT(i)) assert(ends[i]-first==160+90*i);
  }
  assert(client.drive(MT_B,1,900));
  assert(client.drive(MT_STEP,1,1200,5000));
  assert(client.drive(MT_C,1,2000));
  assert(client.drive(MT_A,2,1000));
  assert(!client.drive(MT_A,1,5000));
  advance(60); assert(active==15);
  assert(!client.drive(MT_X,1,50));
  client.stop_channel(MT_C); advance(30); assert(active==7);
  assert(client.drive(MT_C,1,200)); advance(35); assert(active==15);
  client.stop_channel(MT_STEP); advance(30); assert(active==14);
  advance(1100); assert(!active && ends[MT_A]-began[MT_A]==1000);
  assert(client.drive_pumps(1100,900,0,0,2000)); advance(50);
  assert(!client.drive_pumps(0,600,300,0,5000));
  assert(client.drive_pumps(0,0,600,900,5000)); advance(40); assert(active==15);
  client.disarm(); advance(35); assert(!active && !client.armed && client.online);
  arm();
  assert(client.drive(MT_A,1,800));
  assert(client.drive(MT_B,1,800));
  client.stop_channel(MT_B); advance(40); assert(active==2);
  assert(client.volume(MT_STEP,1,.25f,8800,5000)); advance(100);
  assert(active==3 && goal==2200);
  advance(500); assert(active==2 && emitted==2200);
  advance(400); assert(!active && client.online);
  assert(client.drive_pumps(400,200,300,400,5000));
  client.stop_channel(MT_STEP); client.stop_channel(MT_C);
  advance(60); assert(active==6);
  advance(450); assert(!active && client.online);
}

bool plan(const std::string &text) { return mastertronic::run_program(client,text,5000,now); }
void programs() {
  auto total=starts.size();
  for (auto bad:{"[]","[{}]","[3]",R"([{"a":{"duration_ms":100}}] [])",
      R"([{"a":{"duration_ms":100}},{"b":{}}])",
      R"([{"a":{"duration_ms":0}}])",R"([{"a":{"duration_ms":-3}}])",
      R"([{"sample":{"hz":5000}}])",R"([{"b":{"duration_ms":100,"reverse":true}}])",
      R"([{"a":{"duration_ms":100,"oops":1}}])",R"([{"a":{"duration_ms":"100"}}])",
      R"([{"a":{"duration_ms":5},"wait_ms":2}])",R"([{"b":{"duration_ms":3.5}}])",
      R"([{"sample":{"duration_ms":40,"pulses":1000}}])"}) assert(!plan(bad));
  advance(120); assert(starts.size()==total && client.armed);
  assert(plan(R"([{"a":{"duration_ms":200,"reverse":true},"b":{"duration_ms":400}},
                   {"wait_ms":250},{"sample":{"duration_ms":500,"hz":1000,"pulses":250},
                                   "c":{"duration_ms":310}}])"));
  advance(50); assert(active==6 && client.program_step()==1);
  assert(!client.drive(MT_C,1,1000));
  advance(500); assert(!active && client.program_step()==2);
  advance(300); assert(active==9 && client.program_step()==3 && goal==250 && hz==1000);
  advance(500); assert(!active && !client.program_step() && client.online && client.armed);
  assert(began[MT_C]-ends[MT_B]>=250);
  assert(client.calibration_run()=="No completed single run");
  assert(plan(R"([{"a":{"duration_ms":400},"b":{"duration_ms":800}},{"c":{"duration_ms":610}}])"));
  advance(80); assert(active==6);
  client.stop_channel(MT_A); advance(40); assert(active==4 && !client.program_step());
  total=starts.size(); advance(1200); assert(!active && starts.size()==total);
  assert(client.calibration_run()=="No completed single run");
}

void faults() {
  assert(client.drive_pumps(1000,1000,1000,1000,5000)); advance(70);
  pins=1; advance(1); assert(!active); pins=0; advance(160);
  assert(client.fault==MT_LEAK && !client.armed);
  client.clear(); advance(50);
  arm(); client.measure(2,1500); advance(2000);
  assert(client.light==0x29500003 && client.light_valid && !active);
  client.drive(MT_X,1,80); advance(20); assert(active);
  pins=2; advance(150); assert(!active && !client.fault && client.armed);
  arm(); client.drive_pumps(3000,3500,4000,4000,5000); advance(50); assert(active==15);
  advance(801,false); assert(!active);
  advance(60); assert(!client.online);
  client.connect(502); advance(50); assert(client.fault==MT_LOST);
  client.clear(); advance(50);
  arm(); client.drive_pumps(450,900,1000,1400,5000); advance(40); assert(active==15);
  client.stop(); advance(10); assert(!active && !client.online);
  client.connect(90); advance(40); arm(); bus.lose=true;
  client.drive(MT_A,1,2000); client.drive(MT_B,1,2000);
  advance(350); assert(!client.online && !active && starts.back()==2);
  bus.lose=false; client.connect(83); advance(50); arm();
  bus.corrupt=true; client.drive(MT_C,1,2000); advance(100); assert(!active && !client.online);
  bus.corrupt=false;
  client.connect(100); advance(50); arm(); client.drive(MT_A,1,3000); advance(100);
  client.wifi_lost(); advance(50); assert(!active && !client.online);
  client.connect(101); advance(50); arm();
  stalled=true; client.drive(MT_STEP,1,300,5000,1200); advance(450);
  assert(!active && client.fault==MT_TIMEOUT);
  stalled=false; client.clear(); advance(50); arm();
  advance(61000); assert(client.armed && client.online && !active);
  client.disarm(); advance(50); assert(!client.armed);
}

void bench() {
  pins=10; // raised for X and tray self-test steps
  assert(client.long_jog);
  const auto initial=starts.size();
  assert(client.begin_test() && !client.run_test_step(0,0));
  assert(starts.size()==initial && !client.review_test(true));
  arm();
  assert(!client.drive(MT_C,1,1000));
  assert(!client.drive_pumps(100,100,100,100,1000));
  assert(!plan(R"([{"a":{"duration_ms":100}}])"));
  for (unsigned ch:mastertronic::SelfTest::channels) {
    assert(client.test.current()==ch);
    if (ch>=MT_X) assert(!client.run_test_step(0,30));
    assert(client.run_test_step(ch==MT_Y?2:ch>=MT_X?1:0,30));
    assert(!client.run_test_step(0,30));
    advance(20);
    assert(active==MT_BIT(ch) && !client.review_test(true));
    advance(750);
    assert(!active && client.test.state==mastertronic::SelfTest::inspect);
    assert(client.review_test(true));
  }
  advance(50);
  assert(starts.size()==initial+9 && !client.armed && client.test.verified==9);
  pins=14; advance(150);
  assert(client.begin_test()); arm();
  for (unsigned i=0;i<5;i++) assert(client.review_test(false));
  assert(client.run_test_step(2,500)); advance(20);
  pins=10; advance(160);
  assert(!active && client.armed && !client.fault && client.test.state==mastertronic::SelfTest::inspect);
  assert(client.last_result=="Y sensor changed");
  client.abort_test(); advance(50); arm();
  assert(client.drive(MT_SYR,2,500)); advance(20); pins=14; advance(160);
  assert(!active && client.fault==MT_LIMIT && client.movement.text().find("PB13")!=std::string::npos);
  assert(client.movement.text().find("other axis sensor")!=std::string::npos);
  client.clear(); advance(50); arm();
  assert(!client.drive(MT_Y,1,501) && client.drive(MT_Y,1,500));
  advance(35); assert(!client.drive(MT_Y,1,500)); advance(650);
  assert(ends[MT_Y]-began[MT_Y]==500 && client.movement.elapsed==500 && !client.fault);
  assert(!client.drive(MT_X,1,500) && !client.drive(MT_TRAY,1,500));
  assert(client.drive(MT_Y,2,500)); advance(35);
  pins&=~MT_Y_SW; advance(250);
  encoder_still=true;
  assert(client.drive(MT_X,1,500)); advance(250);
  assert(client.fault==MT_LIMIT && ends[MT_X]-began[MT_X]==100);
  encoder_still=false;
  client.clear(); advance(50); arm();
  assert(client.drive(MT_SYR,2,500));
  // Timed jogs stop normally at the deadline or at rest after a reversal.
  for (int i=0;i<10;i++) { advance(50); adc+=10; }
  advance(150); assert(ends[MT_SYR]-began[MT_SYR]==500 && !client.fault);
  assert(client.drive(MT_SYR,2,500)); advance(30); adc-=121; advance(780);
  assert(client.idle() && client.armed && !client.fault && !active);
  assert((client.movement.report>>28&7)==MT_AXIS_STALL && client.last_result=="Syringe at rest");
  assert(client.begin_test() && client.run_test_step(0,0));
  advance(30); client.abort_test(); advance(30);
  assert(client.online && !client.armed && !active && !client.test.active());
}
void native_jogs() {
  using namespace mastertronic;
  assert(client.native_jogs());
  arm();
  const auto clears=bus.commands[MT_CLEAR], arms=bus.commands[MT_ARM], kills=bus.commands[MT_KILL];
  const References ref{110,711,110};
  for (auto bit:{MT_X_SW,MT_Y_SW,MT_INDEX,MT_HOME}) {
    const unsigned axis=bit==MT_X_SW ? MT_X : bit==MT_Y_SW ? MT_Y : MT_TRAY;
    for (unsigned dir:{1u,2u}) {
      auto n=starts.size();
      assert(client.manual_jog(axis,dir,500,ref,0));
      advance(40); assert(active==MT_BIT(axis));
      pins^=bit; advance(1); assert(!active);
      if (dir==2) pins^=bit; // One tick contact, gone by the next poll.
      advance(240);
      assert(client.armed && client.idle() && starts.size()==n+1);
      assert(((client.movement.report>>28)&7)==MT_AXIS_EDGE);
      assert(client.movement.elapsed==ends[axis]-began[axis]);
    }
    assert(client.begin_test());
    while (client.test.current()!=axis) assert(client.review_test(false));
    assert(client.run_test_step(axis==MT_Y ? 2 : 1,500)); advance(40);
    pins^=bit; advance(210);
    assert(!active && client.armed && !client.fault && client.test.state==SelfTest::inspect);
    assert(client.test.current()==axis && !client.test.verified);
    assert(client.review_test(true));
    while (client.test.active()) assert(client.review_test(false));
    advance(40); assert(!client.armed);
    arm();
  }
  assert(bus.commands[MT_ARM]==arms+4 && bus.commands[MT_CLEAR]==clears);
  for (unsigned rail:{30u,4095u}) {
    for (bool at_start:{true,false}) {
      adc=rail==30 ? 128 : 3538; advance(350);
      auto n=starts.size();
      auto requests=bus.commands[MT_START];
      assert(client.manual_jog(MT_SYR,rail==30 ? 1 : 2,500,ref,2));
      if (!at_start) { advance(35); assert(active==MT_BIT(MT_SYR)); }
      adc=rail; advance(20); assert(!active);
      adc=rail==30 ? 149 : 3630; advance(120);
      assert(client.finishing_jog() && !client.fault && client.armed);
      assert(!client.drive(MT_B,1,100));
      advance(550);
      assert(client.armed && client.idle() && starts.size()==n+!at_start);
      assert(bus.commands[MT_START]==requests+1 && client.movement.adc1==rail);
      assert(client.last_result==(at_start ? "Syringe not started" : "Syringe stopped"));
    }
  }
  struct Trace { unsigned start, peak, rest; };
  for (auto trace:{Trace{190,239,109}, Trace{190,239,149}, Trace{139,230,110}, Trace{168,496,114}}) {
    for (unsigned dir:{1u,2u}) {
      adc=trace.start; advance(250);
      const auto n=starts.size();
      const auto requests=bus.commands[MT_START];
      assert(client.manual_jog(MT_SYR,dir,500,ref,2));
      advance(30); adc=trace.peak; advance(15); assert(active==MT_BIT(MT_SYR));
      adc=trace.rest; advance(720);
      assert(client.idle() && client.armed && !client.fault && !active && !client.finishing_jog());
      assert(starts.size()==n+1 && bus.commands[MT_START]==requests+1);
      assert(client.last_result==(dir==1 && trace.rest<=115 ? "Syringe empty" : "Syringe at rest"));
    }
  }
  adc=160; advance(250);
  assert(client.manual_jog(MT_SYR,1,500,ref,2));
  for (int i=0;i<10;++i) { advance(45); adc+=45; }
  advance(200);
  assert(ends[MT_SYR]-began[MT_SYR]==500 && client.armed && !client.fault && client.idle());
  assert(((client.movement.report>>28)&7)==MT_AXIS_TIME);
  const auto empty_starts=starts.size();
  adc=50; advance(250);
  assert(client.manual_jog(MT_SYR,1,500,ref,2));
  advance(200);
  assert(starts.size()==empty_starts && client.last_result=="Syringe already empty");
  assert(bus.commands[MT_ARM]==arms+4 && bus.commands[MT_CLEAR]==clears && bus.commands[MT_KILL]==kills);
  assert(client.manual_jog(MT_Y,1,500,ref,0)); advance(40);
  pins^=MT_Y_SW; advance(2); client.disarm(); advance(160);
  assert(!active && client.online && !client.armed && !client.fault && bus.commands[MT_ARM]==arms+4);
  arm();
  const auto n=starts.size();
  assert(client.begin_test() && client.run_test_step(0,0)); client.abort_test(); advance(200);
  assert(client.online && !client.armed && starts.size()==n);
  arm();
  assert(!client.manual_jog(MT_X,1,500,ref,0));
  assert(client.manual_jog(MT_Y,2,500,ref,0)); advance(40);
  pins&=~MT_Y_SW; advance(230);
  assert(client.manual_jog(MT_X,1,500,ref,0)); advance(40);
  pins^=MT_X_SW|MT_Y_SW; advance(200);
  assert(!client.armed && !active && client.fault==MT_LIMIT && bus.commands[MT_CLEAR]==clears);
  assert(((client.movement.report>>28)&7)==MT_AXIS_OTHER);
  client.clear(); advance(60);
  puts("MCU jog stops passed: no CLEAR, re-arm or replay on contacts and syringe transients");
}

void direct() {
  MtFrame q{}, r{};
  q.op=MT_HELLO; q.a=MT_SIGNATURE; q.seq=1; q.session=543;
  auto send=[&](){
    if (!mt_request(&q,&r,now)) { advance(10,false); assert(mt_finish_syringe(&r,now)); }
    return r.result;
  };
  assert(send()==MT_OK);
  ++q.seq; q.op=MT_ARM; assert(send()==MT_OK);
  ++q.seq; q.op=MT_PUMPS; q.channel=15; q.a=(5000u<<16)|400; q.b=400; q.c=400; q.d=0;
  assert(send()==MT_RANGE && !active);
  ++q.seq; q.d=60001; assert(send()==MT_RANGE && !active);
  ++q.seq; q.d=400; assert(send()==MT_OK && active==15 && send()==MT_SESSION);
  ++q.seq; q.op=MT_STOP; q.channel=MT_C; assert(send()==MT_OK && active==7);
  ++q.seq; q.op=MT_PUMPS; q.channel=15; assert(send()==MT_BUSY && active==7);
  ++q.seq; q.op=MT_DISARM; assert(send()==MT_OK && !active);
  ++q.seq; q.op=MT_ARM; assert(send()==MT_OK);
  ++q.seq; q.op=MT_START; q.channel=MT_STEP; q.d=5000; q.c=0; q.b=1; q.a=0;
  assert(send()==MT_RANGE && !active);
  ++q.seq; q.a=300; assert(send()==MT_OK);
  mt_corrupt(); assert(!active);
  ++q.seq; q.op=MT_STATUS; assert(send()==MT_OK && (r.a>>16)==MT_CORRUPT);
  ++q.seq; q.op=MT_CLEAR; assert(send()==MT_OK);
  now=UINT32_MAX-40;
  ++q.seq; q.op=MT_ARM; assert(send()==MT_OK);
  ++q.seq; q.op=MT_PUMPS; q.channel=15; q.a=(5000u<<16)|50; q.b=30; q.c=80; q.d=90;
  assert(send()==MT_OK);
  advance(60,false); assert(active==12); advance(40,false); assert(!active);
}
void feedback() {
  using namespace mastertronic;
  // Simulate the ESPHome startup hook with a real STATUS exchange.
  pins=0; adc=2000;
  client=Controller{};
  client.automatic_lcd();
  const auto before=starts.size();
  auto connect=[]() { client.auto_connect(now,true,[]{ return 0u; }); };
  client.auto_connect(now,false,[]{ return 9u; }); advance(50);
  assert(!client.online);
  connect(); advance(160);
  assert(client.online && !client.armed && !active && before==starts.size());
  assert(lcd[0]=="Mastertronic    " && lcd[1]=="Connected       ");
  const unsigned sent=lcd_writes;
  advance(1000); assert(lcd_writes==sent);
  assert(!client.update_lcd("line\n","bad") && !client.update_lcd("12345678901234567","bad"));
  assert(client.update_lcd("My light test","Row two"));
  advance(50);
  assert(lcd[0]=="My light test   " && lcd[1]=="Row two         ");
  client.automatic_lcd();
  assert(!client.run_rgb(now));
  client.read_light(); advance(150);
  assert(client.light_valid && client.optics.valid==1 && client.optics.count[0]==0);
  assert(client.optics.sensor==0x2950 && client.optics.available);
  References ref{};
  light_log.clear();
  arm();
  assert(client.run_rgb(now));
  assert(!client.run_rgb(now) && !client.drive(MT_STEP,1,100,5000));
  advance(695); assert(light_log.empty());
  advance(140); assert(active==MT_BIT(MT_LED) && light_color==1);
  assert(!client.drive(MT_LED,2,1000) && !client.update_lcd("x","y"));
  advance(5100);
  assert(!client.scanning() && !active && client.optics.complete);
  assert((light_log==std::vector<unsigned>{0,1,2,3}));
  assert(lcd[0]=="D0 R2100        " && lcd[1]=="G3 B2400        ");
  assert(!client.capture(ref,OPT_SENSOR));
  client.disarm(); advance(80);
  assert(client.capture(ref,OPT_SENSOR));
  assert(client.optics.relative(ref,1)==100 && client.optics.relative(ref,2)==100);
  counts[1]=1050; counts[2]=0;
  arm(); assert(client.run_rgb(now)); advance(6000);
  assert(client.optics.relative(ref,1)==50 && client.optics.relative(ref,2)==0);
  assert(client.optics.available && client.optics.complete && !client.optics.save(ref));
  assert(client.run_rgb(now)); advance(920);
  client.stop_channel(MT_LED); advance(6000);
  assert(!client.armed && !client.scanning() && !active && !client.optics.complete);
  arm();
  failed_light=2;
  light_log.clear();
  assert(client.run_rgb(now)); advance(6100);
  assert((light_log==std::vector<unsigned>{0,1,2}));
  assert(client.online && !active && client.armed && !client.light_valid);
  assert(!client.optics.available && !client.optics.valid && client.result==MT_IO_ERR);
  assert(client.last_result=="LIGHT_READ - I/O error");
  assert(lcd[0].find("Optical error")==0);
  failed_light=99; optical_sensor=0x39340000;
  client.read_light(); advance(180);
  assert(client.optics.available && client.optics.sensor==0x3934);
  assert(std::isnan(client.optics.relative(ref,1)));
  arm();
  assert(client.run_rgb(now)); advance(1100);
  optical_sensor=0x29500000;
  advance(2000); assert(client.online && client.armed && !active && !client.scanning());
  assert(client.last_result=="Invalid or changed optical sensor");
  client.disarm(); advance(50);
  assert(client.online && !client.armed && !client.optics.valid);

  // The LCD setup writes cannot delay a stop or let a cancelled start through.
  arm();
  assert(client.drive(MT_MIX,13,1000)); advance(5);
  client.disarm(); advance(200);
  assert(!client.armed && !active && !client.mask);
  arm();
  assert(client.drive(MT_MIX,33,900)); advance(120);
  assert(active==MT_BIT(MT_MIX) && lcd[0].find("Mixer")==0);
  pins=1; advance(200); assert(!active && client.fault==MT_LEAK);
  assert(lcd[0].find("Fault")==0 && lcd[1].find("Leak")==0);
  client.clear(); advance(160); assert(client.fault==MT_LEAK);
  pins=0; advance(130); client.clear(); advance(100);
  assert(!client.fault && !client.armed);
  arm(); assert(client.drive(MT_C,1,2000)); advance(80);
  client.stop(); advance(3000); connect(); advance(50);
  assert(!active && client.stopped() && !client.online && !client.armed);
  client.connect(101); advance(60); assert(client.online && !client.armed && !client.stopped());
  arm(); assert(client.drive(MT_A,1,8000)); advance(70);
  const auto runs=starts.size();
  client.wifi_lost(); advance(1990); connect(); advance(80);
  assert(!client.online && !active);
  connect(); advance(200);
  assert(client.online && !client.armed && starts.size()==runs);
}

void calibrations() {
  using namespace mastertronic;
  References ref{};
  adc=110; advance(250);
  assert(client.capture(ref,ZERO_ADC) && syringe_ml(ref,110)==0 && syringe_ml(ref,30)==0);
  assert(std::isnan(syringe_ml(ref,111)) && !client.capture(ref,KNOWN_ADC,.5f));
  adc=711; advance(250);
  assert(client.capture(ref,KNOWN_ADC,.11f));
  for (unsigned zero:{140u,141u,110u,140u}) {
    adc=zero; advance(250);
    assert(client.capture(ref,ZERO_ADC) && ref[KNOWN_ADC]==711 && ref[MICROLITERS]==110);
    for (unsigned sample=0;sample<=4095;++sample) {
      const double want=sample<=zero ? 0. : .11*(sample-zero)/(711-zero);
      assert(std::abs(syringe_ml(ref,sample)-want)<1e-6);
    }
    assert(!panel::restore_syringe_reference(client,ref,zero,821,.2f));
    assert(ref[KNOWN_ADC]==711 && ref[MICROLITERS]==110);
  }
  adc=1000; advance(250);
  assert(client.capture(ref,ZERO_ADC) && syringe_ml(ref,1000)==0.f);
  assert(std::isnan(syringe_ml(ref,1500)) && !client.capture(ref,KNOWN_ADC,.5f));
  adc=3000; pins=MT_X_SW|MT_HOME; advance(250); // Three idle samples and a STATUS poll.
  assert(client.capture(ref,KNOWN_ADC,.8f) && syringe_ml(ref,2000)==.4f);
  assert(client.capture(ref,X_HOME) && client.capture(ref,VIAL));
  assert(reference_text(ref,pins,true)=="X home, Vial");
  assert(reference_text(ref,MT_X_SW,true)=="X home");
  arm();
  assert(!client.capture(ref,TRAY_HOME));
  assert(!client.jog(MT_Y,0,false,20));
  assert(client.jog(MT_Y,2,false,30)); advance(230);
  assert(directions[MT_Y]==2 && !active);
  assert(client.jog(MT_Y,2,true,30)); advance(230);
  assert(directions[MT_Y]==1 && !active);
  // Fill the rinse cup with A, then empty it into a graduated cylinder with B.
  assert(client.volume(MT_A,1,5,1050,8000)); advance(5500);
  assert(client.drive(MT_B,1,4767)); advance(200);
  assert(!client.calibrate_pump(MT_A,5));
  advance(4900);
  assert(client.calibration_run()=="Pump A 5250 ms | Pump B 4767 ms");
  client.disarm(); advance(60);
  assert(!client.calibrate_pump(MT_A,0.2f));
  assert(client.calibrate_pump(MT_A,5)==1050);
  assert(!client.calibrate_pump(MT_A,5));
  assert(client.calibration_run()=="Pump B 4767 ms");
  assert(client.calibrate_pump(MT_B,7)==681);
  arm();
  assert(client.drive(MT_A,1,900)); advance(1200);
  assert(client.drive(MT_B,1,4767)); advance(5100);
  assert(client.drive(MT_A,1,1100)); advance(1400);
  assert(client.calibration_run()=="Pump A 1100 ms | Pump B 4767 ms");
  assert(client.drive(MT_B,1,4000)); advance(300);
  client.stop_channel(MT_B); advance(300);
  assert(client.calibration_run()=="Pump A 1100 ms");
  assert(client.calibrate_pump(MT_A,1)==1100);
  puts("Pump calibration passed: A then B, independent replacement, cancellation and consumption");
  assert(client.drive(MT_A,1,1050)); advance(1250);
  assert(!client.calibrate_pump(MT_B,1) && !client.calibrate_pump(MT_A,0));
  client.disarm(); advance(60);
  assert(client.calibrate_pump(MT_A,1)==1050 && !client.calibrate_pump(MT_A,1));
  arm();
  assert(client.volume(MT_STEP,1,.25f,8800,5000)); advance(720);
  assert(client.calibrate_pump(MT_STEP,.25f)==8800);
  assert(client.drive(MT_A,2,1050)); advance(1300);
  assert(!client.calibrate_pump(MT_A,1));
  assert(client.drive(MT_B,1,1050)); advance(200);
  client.stop_channel(MT_B); advance(1200);
  assert(!client.calibrate_pump(MT_B,1));
  // Reproduce the card's pump_group action with the installed rates, first
  // one pump at a time, then a group in which B finishes well before A.
  const panel::Values installed{8800,1050,681,1050};
  auto deliver=[&](panel::Values ml) {
    assert(panel::pumps(client,"ml",ml,installed,8000,0,false,false));
  };
  for (unsigned ch=MT_A;ch<=MT_C;++ch) {
    panel::Values ml{};
    ml[ch]=7;
    deliver(ml); advance(7600);
    assert(client.calibrate_pump(ch,7)==installed[ch]);
  }
  puts("Individual card deliveries passed: A, B and C");
  deliver({0,7,7,0}); advance(5000);
  assert(active==MT_BIT(MT_A) && began[MT_A]==began[MT_B]);
  assert(client.calibration_run()=="Pump B 4767 ms");
  assert(!client.calibrate_pump(MT_B,7));
  advance(2600);
  assert(client.calibration_run()=="Pump A 7350 ms | Pump B 4767 ms");
  assert(client.calibrate_pump(MT_A,7)==1050);
  assert(client.calibration_run()=="Pump B 4767 ms");
  assert(client.calibrate_pump(MT_B,7)==681);
  // Overlap two START commands and stop just one member of a timed group.
  assert(client.drive(MT_A,1,10000)); advance(2000);
  assert(client.drive(MT_C,1,5000)); advance(5200);
  assert(client.calibration_run()=="Pump C 5000 ms");
  advance(3100);
  assert(client.calibration_run()=="Pump A 10000 ms | Pump C 5000 ms");
  assert(panel::pumps(client,"ms",{0,1050,1500,1050},installed,8000,0,false,false));
  advance(200); client.stop_channel(MT_B); advance(1500);
  assert(client.calibration_run()=="Pump A 1050 ms | Pump C 1050 ms");
  assert(client.calibrate_pump(MT_C,1)==1050 && !client.calibrate_pump(MT_B,1));
  // A stop while the start ACK is in flight must survive that ACK.
  deliver({0,1,1,0});
  for (unsigned i=0;i<100 && !active;++i) advance(1);
  assert(active==6 && !client.mask);
  client.stop_channel(MT_A); advance(1200);
  assert(client.calibration_run()=="Pump B 681 ms");
  puts("Grouped and overlapping deliveries passed: independent completion, cancellation and calibration");
  Phase group{};
  group.pump[0]={800,2,0,5000}; group.pump[1]={350,2,0,0};
  group.pump[2]={600,1,0,0}; group.pump[3]={900,1,0,0};
  assert(client.group(group)); advance(130);
  assert(active==15 && directions[0]==2 && directions[1]==2);
  assert(began[MT_STEP]==began[MT_C]);
  advance(1000);
  assert(!active && client.calibration_run()=="Pump B 600 ms | Pump C 900 ms");
  assert(client.calibrate_pump(MT_C,1)==900);
  assert(ends[MT_STEP]-began[MT_STEP]==800 && ends[MT_A]-began[MT_A]==350 &&
         ends[MT_B]-began[MT_B]==600 && ends[MT_C]-began[MT_C]==900);
  const std::array<float,4> rates{8800,1050,1000,1200};
  assert(!client.volume_group({0,0,0,0},rates,1,1,5000));
  assert(!client.volume_group({7,1,1,1},rates,1,1,500)); // Cannot meet the sample deadline.
  assert(!client.volume_group({1,1,NAN,1},rates,1,1,5000));
  assert(client.volume_group({.25f,0,.4f,.5f},rates,1,1,5000));
  advance(100); assert(active==13 && goal==2200 && began[MT_STEP]==began[MT_C]);
  advance(800); assert(!active && ends[MT_B]-began[MT_B]==400 && ends[MT_C]-began[MT_C]==600);
  assert(client.calibration_run()=="Sample pump 2200 pulses | Pump B 400 ms | Pump C 600 ms");
  assert(client.calibrate_pump(MT_C,.5f)==1200);
  assert(client.calibrate_pump(MT_STEP,.25f)==8800);
  assert(client.calibrate_pump(MT_B,.4f)==1000);
  client.disarm(); advance(50); pins=0;
}

void panel_controls() {
  using namespace mastertronic::panel;
  const Values rates{8800,1050,1000,1200};
  assert(status(client) == "Disarmed");
  assert(!quick_pump(client, 2, 1, rates, 5000));
  arm();
  const auto initial = starts.size();
  assert(!quick_pump(client, 0, 1, rates, 5000));
  assert(!quick_pump(client, 7, 1, rates, 5000));
  assert(!quick_pump(client, 1, 0, rates, 5000));
  assert(!pumps(client,"ms",{800,350,600,60001},rates,5000,0,false,false));
  assert(!pumps(client,"ms",{800,0,600,900},rates,5000,0,false,true));
  assert(!pumps(client,"ms",{0,350,600,900},rates,5000,10,false,false));
  assert(!pumps(client,"ms",{800,350,600,1.2f},rates,5000,0,false,false));
  assert(!pumps(client,"ml",{1,1,1,NAN},rates,5000,0,false,false));
  assert(!pumps(client,"ml",{1,1,1,1},rates,5000,10,false,false));
  assert(!jog(client, "a", 1, 50));
  assert(!jog(client, "y", 1, 501));
  light(client, "dark", 500);
  advance(120);
  assert(starts.size() == initial && !active);
  for (unsigned option=1; option<=6; ++option) {
    const unsigned ch=(option-1)%4;
    assert(quick_pump(client,option,0.2f,rates,5000));
    assert(!quick_pump(client,1,0.2f,rates,5000));
    advance(80);
    assert(active==MT_BIT(ch) && directions[ch]==(option>4 ? 2u : 1u));
    advance(600);
    assert(!active && client.armed);
  }
  assert(pumps(client,"ms",{800,350,600,900},rates,5000,0,false,false));
  advance(80);
  assert(active==15 && began[0]==began[3]);
  advance(970);
  assert(!active && ends[0]-began[0]==800 && ends[1]-began[1]==350 &&
         ends[2]-began[2]==600 && ends[3]-began[3]==900);
  assert(pumps(client,"ml",{0,1,1,1},rates,5000,0,false,true));
  advance(80);
  assert(active==14 && directions[1]==2);
  client.disarm(); advance(80);
  assert(!active && !client.armed);
  mastertronic::References ref{};
  mastertronic::Depths depths{};
  assert(reference(client,ref,depths,"zero",0) && !reference(client,ref,depths,"bad",0));
  puts("Compact controls passed: empty selection, invalid groups, six pump choices, group run and stop");
}

// Run with either generation of the real command engine. Model the
// syringe sensor, both pump outputs, the encoder and the two contacts.
void startup_drain() {
  using namespace mastertronic;
  const int32_t offsets[]={0,0,0,0};
  enum Scenario { Full, Empty, Stall, Long, LostReading, RinseOnly, RinseRetry, StartupRetry, Ripple, Cancel, Leak, LinkLoss };
  for (auto scenario:{Full,Empty,Stall,Long,LostReading,RinseOnly,RinseRetry,StartupRetry,Ripple,Cancel,Leak,LinkLoss}) {
    mt_setup_position(offsets,simulated_brake);
    pins=MT_Y_SW|MT_HOME|MT_INDEX;
    encoder_still=false;
    half_period=1;
    adc=scenario==Empty ? 95 : scenario==LostReading ? 65535 : 3600;
    bus=Bus{};
    client=Controller{};
    client.connect(12345); advance(320);
    if (client.fault) {client.clear(); advance(160);}
    arm();
    recipe::Runner script;
    recipe::Settings cfg{{95,3710,790},{1617,1628,900},{7700,668,953,935},8000,{1250,350,750,450}};
    if (scenario==Full) cfg.times={58000,2000,20000,5000};
    VialStore stock;
    const bool overlap=client.supports_drain();
    assert(client.supports_recipe_strokes());
    const bool inject=scenario==RinseRetry || scenario==StartupRetry;
    const bool rinse=scenario==RinseOnly || scenario==RinseRetry;
    if (rinse) assert(client.supports_rinse());
    assert(script.request(client,stock,"run",rinse ?
        "recipe Rinse waste\nbegin\ny home\nx rinse\ny down\nsyringe 0 drain\ny home\npump sample 1\n" :
        "recipe Startup\nbegin\ny home\nx rinse\ny down\nsyringe 0\ny home\npump sample 1\n",
        true,cfg,now));
    unsigned pump_start=0,plunger_start=0,draw_ms=0,lost_at=0,tank=0,ro=0;
    bool filled=false;
    for (unsigned ms=0;script.running && ms<170000;ms++) {
      if (active&MT_BIT(MT_X)) {
        if (directions[MT_X]==2 && now-began[MT_X]>10) pins|=MT_X_SW;
        if (directions[MT_X]==1 && now-began[MT_X]>10) pins&=~MT_X_SW;
      }
      if (active&MT_BIT(MT_Y)) {
        if (directions[MT_Y]==1) pins|=MT_Y_SW;
        else pins&=~MT_Y_SW;
      }
      if (scenario==LostReading && ms==13000) {
        assert(client.y_down() && !active && !pump_start && !plunger_start);
        adc=3600;
      }
      if (scenario==Ripple && !pump_start) adc=(ms/30)%2 ? 3600 : 3560;
      if (inject && lost_at && now-lost_at==8000) {
        assert(client.syringe_start_refused() && !active && !pump_start);
        assert(client.y_down() && client.station_id()==2 && adc==65535);
        adc=3600;
      }
      if (!tank && (active&MT_BIT(MT_STEP))) {
        tank=now;
        assert(!goal && active==(MT_BIT(MT_STEP)|MT_BIT(MT_C)));
        assert(directions[MT_STEP]==1 && began[MT_C]==tank);
        assert(ends[MT_B]-began[MT_B]==9530 && ends[MT_C]-began[MT_B]==9350);
        if (!rinse) assert(pump_start==began[MT_B] && client.y_raised());
      }
      if (!ro && (active&MT_BIT(MT_A))) {
        ro=now;
        assert(tank && active==(MT_BIT(MT_A)|MT_BIT(MT_B)));
        assert(directions[MT_A]==1 && began[MT_B]==ro);
        assert(ends[MT_STEP]-tank==cfg.times[0] && ends[MT_C]-tank==cfg.times[0]+cfg.times[1]);
      }
      if ((active&MT_DRAIN_MASK) && client.y_down() && (!rinse || ro)) {
        if (!pump_start) {
          pump_start=now;
          assert((active&MT_DRAIN_MASK)==(rinse ? MT_BIT(MT_B) : MT_DRAIN_MASK));
          assert(began[MT_B]==now);
          assert(client.y_down() && client.station_id()==2);
        }
        assert(began[MT_B]==pump_start && began[MT_C]==(rinse ? tank : pump_start));
        assert(!(active&~(MT_DRAIN_MASK|MT_BIT(MT_SYR))));
        if (now-pump_start==50) {
          if (scenario==Cancel) client.disarm();
          if (scenario==Leak) pins|=MT_WET;
          if (scenario==LinkLoss) { advance(805,false); break; }
        }
      }
      if (active&MT_BIT(MT_SYR)) {
        if (!plunger_start) plunger_start=now;
        assert(client.y_down() && directions[MT_SYR]==1);
        if (scenario!=Stall && adc>95 && (scenario!=Long || ++draw_ms%3==0)) --adc;
      }
      if ((active&MT_BIT(MT_STEP)) && directions[MT_STEP]==2) {
        assert(filled && directions[MT_A]==2 && began[MT_STEP]==began[MT_A]);
        assert(!(active&~(MT_BIT(MT_STEP)|MT_BIT(MT_A))));
      } else if ((active&MT_BIT(MT_STEP)) && goal) {
        assert(pump_start && now-pump_start>=9530 && client.y_raised());
        assert(ro && ends[MT_A]-ro==cfg.times[2]);
        if (!rinse) assert(ends[MT_B]-ro==cfg.times[2]+cfg.times[3]);
        assert(!(active&~MT_BIT(MT_STEP)));
        filled=true;
      }
      advance(1);
      if (now%5==0) script.poll(client,stock,now);
      // Drop the input between the ESP queue and the STM32 MOVE.
      if (inject && !lost_at && script.status.find(rinse ? "Emptying at Rinse + B" :
          "Emptying syringe and draining B+C")!=std::string::npos) {
        lost_at=now;
        adc=65535;
      }
    }
    advance(180,scenario!=LinkLoss);
    assert(pump_start && !active && !brake_on);
    assert(bus.commands[MT_PUMPS]==unsigned(rinse || !overlap)+(scenario<Cancel ? 3u : 0u));
    if (scenario>=Cancel) {
      assert(!filled && ends[MT_B]-pump_start<1000 && ends[MT_C]-pump_start<1000);
      continue;
    }
    assert(!script.running && !client.armed && !client.fault && filled);
    if (inject) {
      assert(lost_at && pump_start>=lost_at+8000);
      assert(script.status==(rinse ? "Rinse waste - Complete" : "Startup - Complete") && adc<=100);
    }
    assert(ends[MT_STEP]-began[MT_STEP]==cfg.times[0] && ends[MT_A]-began[MT_A]==cfg.times[2]);
    if (rinse) assert(ends[MT_B]-pump_start==9530 && began[MT_C]==tank && plunger_start==pump_start);
    if (scenario==Empty) assert(!plunger_start);
    else if (overlap) assert(plunger_start==pump_start);
    else assert(plunger_start>=pump_start+9530);
    if (scenario==Long && overlap) assert(ends[MT_SYR]>pump_start+9530);
  }
  printf("B+C and B-only drains passed: %s, reverse hoses, empty, long stroke, stall, ADC loss, cancel, leak, link loss\n",
         client.supports_drain() ? "simultaneous with syringe" : "before syringe");
}

void positions() {
  using namespace mastertronic;
  const int32_t offsets[]={-10,0,0,160};
  mt_setup_position(offsets,simulated_brake);
  pins=MT_Y_SW|MT_HOME|MT_INDEX;
  encoder_still=false;
  half_period=1;
  adc=140;
  bus=Bus{};
  client=Controller{};
  client.connect(12345); advance(260);
  assert(client.supports_targets() && !active);
  if(client.fault) {client.clear(); advance(160);}
  arm();
  References ref{140,711,110};
  Depths depths{};
  ref[14]=0x104; // Legacy contact pattern must never become a depth.
  auto move=[&](const char *axis,const char *target,float value=0) {
    return panel::move_to(client,ref,axis,target,value,depths);
  };
  auto done=[](const char *text) {
    if(client.last_result.find(text)!=0)
      fprintf(stderr,"Expected %s, got %s (mask=%u)\n",text,client.last_result.c_str(),client.mask);
    assert(!active && client.idle() && client.armed && client.last_result.find(text)==0);
  };
  assert(!move("x","rinse") && !move("tray","vial",5));
  assert(!move("y","down") && !move("y","down",1) && !move("x","down"));
  assert(!panel::jog(client,"x",1,50) && !panel::jog(client,"tray",2,50));
  assert(client.begin_test());
  while (client.test.current()!=MT_X) assert(client.review_test(false));
  assert(!client.run_test_step(1,30) && !active);
  client.abort_test(); advance(120); arm();
  assert(!move("tray","vial",13) && !move("tray","vial",2.5) && !move("y","vial"));
  assert(!move("syringe","volume",.8) && !move("syringe","volume",-1));
  assert(move("y","home")); advance(40);
  assert(active==MT_BIT(MT_Y) && directions[MT_Y]==2 && !move("x","home"));
  pins&=~MT_Y_SW; advance(550); done("Reached");
  auto n=starts.size();
  assert(move("y","home")); advance(150); done("Reached"); assert(starts.size()==n);
  assert(!move("y","down") && client.last_result=="Select X station first");
  // Use the real C mainboard and the real C++ recipe loop. A transient
  // peak can stop a progressing draw at the next 600 ms status report.
  for (bool flat:{false,true}) {
    recipe::Runner script;
    recipe::Settings cfg{{95,3710,790},{1617,1628,900},{7700,668,953,935},8000,{1250,350,750,450}};
    VialStore stock;
    adc=95; advance(300);
    const unsigned before=bus.commands[MT_MOVE];
    assert(script.request(client,stock,"run",
        "recipe Rinse\nbegin\ny home\nx rinse\ny down\nsyringe 0.800\ny home\n",
        true,cfg,now));
    bool saw_stop=false;
    unsigned draw_ms=0;
    for (unsigned ms=0;script.running && ms<40000;ms++) {
      if (active==MT_BIT(MT_X)) {
        if (directions[MT_X]==2 && now-began[MT_X]>10) pins|=MT_X_SW;
        if (directions[MT_X]==1 && now-began[MT_X]>10) pins&=~MT_X_SW;
      }
      if (active==MT_BIT(MT_Y)) {
        if (directions[MT_Y]==1) pins|=MT_Y_SW;
        else pins&=~MT_Y_SW;
      }
      if (active==MT_BIT(MT_SYR)) {
        assert(directions[MT_SYR]==2 && client.y_down());
        ++draw_ms;
        if (!flat) adc=draw_ms>=55 && draw_ms<=95 ? 720 : 95+draw_ms*54/100;
      }
      advance(1);
      if (now%5==0) script.poll(client,stock,now);
      if (client.move_code==MT_NO_TRAVEL && !saw_stop) {
        assert(!active && client.armed && script.running && client.movement.ch==MT_SYR);
        assert(flat || (client.movement.elapsed==590 && draw_ms==560 && adc>=390 && adc<=400));
        saw_stop=true;
      }
    }
    advance(180);
    assert(!script.running && saw_stop && client.y_raised() && !client.armed && !active);
    assert(bus.commands[MT_MOVE]==before+(flat ? 5 : 6));
    if (flat) assert(script.status=="Rinse - Complete - Rinse unverified at line 6");
    else assert(script.status=="Rinse - Complete" && std::abs(int(adc)-3756)<=15);
    arm();
  }
  puts("Rinse recipe passed on both engines: 590 ms short stop after 10 ms preflight, same target, flat signal, Y Home");
  adc=140; advance(300);
  auto station=[&](const char *target) {
    assert(move("x",target)); advance(50);
    assert(directions[MT_X]==2 && active==MT_BIT(MT_X));
    pins|=MT_X_SW; advance(850);
    assert(directions[MT_X]==1 && active==MT_BIT(MT_X));
    pins&=~MT_X_SW; advance(404);
    unsigned edges=*target=='r'?5:*target=='v'?1390:700;
    assert(directions[MT_X]==(*target=='c'?2u:1u) && active==MT_BIT(MT_X));
    if(edges>5) pins|=MT_X_SW;
    advance(edges*2);
    assert(!active && ends[MT_X]-began[MT_X]>=edges*2-1 && ends[MT_X]-began[MT_X]<=edges*2);
    advance(550); done("Reached - X");
  };
  auto raise=[&]() {
    assert(move("y","home")); advance(35);
    assert(active==MT_BIT(MT_Y) && directions[MT_Y]==2);
    assert(!move("tray","vial",2) && !panel::jog(client,"tray",1,30));
    pins&=~MT_Y_SW; advance(120);
    assert(!active && !move("x","home") && !panel::jog(client,"x",1,30));
    assert(!move("tray","home") && !panel::jog(client,"tray",2,30));
    advance(450); done("Reached - Y home");
    assert(client.y_raised());
  };
  // Artificially changing a stationary position needs three 50 ms samples,
  // 200 ms of stability, then up to 100 ms before the next STATUS.
  auto set_rest_adc=[](unsigned value) {
    adc=value;
    advance(450);
  };
  // A range of hypothetical motors. These are control regressions, not a
  // measurement of the actual plunger, seal, liquid volume or brake torque.
  unsigned runs=0,worst=0,longest=0,coast=0;
  auto syringe_model=[&](int from,int ul,double speed,double brake_tau,bool titrate=false) {
    const int goal=95+int(std::lround(3611.0*ul/800));
    double position=from,velocity=0;
    set_rest_adc(from);
    auto issue=[&] {
      return titrate ? client.move_to(MT_SYR,goal,"Dose",false,{},nullptr,Controller::StrokeMode::Titrate)
                     : move("syringe","volume",ul/1000.f);
    };
    assert(issue());
    const auto t0=now;
    unsigned on=0,braked=0,changes=0;
    bool last_drive=false;
    for(int ms=0;ms<15500;ms++) {
      advance(1);
      bool drive=active&MT_BIT(MT_SYR);
      if(drive) {
        assert(!brake_on && directions[MT_SYR]==(from<goal?2u:1u));
        if(!last_drive) ++changes;
        ++on;
      } else if(brake_on) ++braked;
      last_drive=drive;
      const double target=drive ? (from<goal?speed:-speed) : 0.;
      velocity+=(target-velocity)/(drive ? 18. : brake_on ? brake_tau : 160.);
      position+=velocity;
      adc=std::lround(position)+((ms*13)%5-2);
      if(ms>30 && client.idle()) break;
    }
    assert(!brake_on && (ul && !titrate ? changes>1 : changes==1) && on && braked>=120);
    done("Reached");
    const int delta=int(std::lround(position))-goal;
    // The free-running model has no end stop. At zero track the coast past
    // empty separately, bounded by brake decay plus filter lag and noise.
    if (!ul) {
      assert(delta<=0 && -delta<=std::ceil(speed*(brake_tau+5))+1);
      coast=std::max(coast,unsigned(-delta));
    } else {
      const unsigned error=std::abs(delta);
      assert(error<=15);
      worst=std::max(worst,error);
    }
    longest=std::max(longest,now-t0);
    auto before_repeat=starts.size();
    assert(issue());
    advance(125);
    assert(starts.size()==before_repeat && !active && !brake_on);
    done("Reached");
    runs++;
  };
  // Follow a 10 uL move through the two slowest bands of the old profile.
  // Check every drive and brake interval, including the very first window.
  using Mode=Controller::StrokeMode;
  auto check_stroke=[&](bool empty,bool draw,unsigned first_ms,unsigned final_ms,Mode mode=Mode::Manual) {
    const int goal=empty ? ref[ZERO_ADC] : ref[KNOWN_ADC];
    const int sign=draw ? -1 : 1;
    set_rest_adc(goal+sign*52);
    if (mode==Mode::Manual) assert(move("syringe","volume",empty ? 0.f : .110f));
    else assert(client.move_to(MT_SYR,goal,"Dose",empty,{},nullptr,mode));
    for(unsigned wait=0;!active && wait<200;wait++) advance(1);
    assert(active==MT_BIT(MT_SYR) && directions[MT_SYR]==(draw ? 2u : 1u));
    for(unsigned ms=0;ms<60;ms++) {
      if(ms==30) adc=goal+sign*15;
      const bool drive=ms%20<(ms<40 ? first_ms : final_ms);
      assert(active==(drive ? MT_BIT(MT_SYR) : 0u) && brake_on==!drive);
      advance(1);
    }
    adc=goal; advance(15);
    assert(!active && brake_on);
    advance(560); done("Reached");
    assert(!brake_on);
  };
  auto lower=[&](unsigned edges,const char *label) {
    assert(std::string(client.down_status())==label);
    assert(move("y","down")); advance(40);
    assert(active==MT_BIT(MT_Y) && directions[MT_Y]==1);
    pins|=MT_Y_SW; advance(edges*2);
    const unsigned duration=ends[MT_Y]-began[MT_Y];
    assert(!active && duration>=edges*2-1 && duration<=edges*2);
    advance(540); done("Reached - Y down");
    assert(client.y_down() && !client.y_raised() && client.y_depth()==edges);
    if (client.station_id()==3) {
      check_stroke(false,false,20,20,Mode::Titrate);
      check_stroke(false,false,15,15,Mode::Push);
      check_stroke(false,false,15,15); // manual dispense at Chamber
      check_stroke(false,true,8,5);    // draw retains its fine approach
      check_stroke(true,false,20,20);  // empty overrides the Chamber profile
      if (depths[2]) {
        // API Ca: 0.431 mL, 10 uL requested. Simulate both a stuck drive
        // and a motor that needs uninterrupted drive to break free.
        for (bool stuck:{true,false}) {
          set_rest_adc(2110);
          assert(client.move_to(MT_SYR,2063,"Ca dose",false,{},nullptr,Mode::Titrate));
          for (unsigned wait=0;!active && wait<200;wait++) advance(1);
          assert(active==MT_BIT(MT_SYR));
          const auto start=now;
          while (active && now-start<510) {
            assert(directions[MT_SYR]==1 && !brake_on);
            if (!stuck && now-start>=120) adc=2110-(now-start-120)/2;
            advance(1);
          }
          assert(!active);
          if (stuck) assert(now-start==500);
          else {
            assert(brake_on && adc>2063 && adc<=2072);
            adc=2063;
          }
          advance(550);
          done(stuck ? "No travel" : "Reached");
        }
        const auto saved=ref;
        ref={95,3706,800};
        for(double speed:{.30,.38,.55}) for(double brake_tau:{6.,16.,32.}) {
          syringe_model(1043,200,speed,brake_tau); // 0.210 to 0.200 mL
          syringe_model(1043,200,speed,brake_tau,true);
        }
        ref=saved;
        adc=ref[ZERO_ADC]; advance(310);
      }
    }
    if (std::string(label)=="Rinse") {
      check_stroke(false,false,8,5);
      check_stroke(true,false,20,20);
      client.disarm(); advance(160);
      assert(!panel::reference(client,ref,depths,"y_down",0));
      assert(!panel::reference(client,ref,depths,"y_raised",0));
      assert(reference_text(ref,pins,true)=="None");
      assert(ref[ZERO_ADC]==140 && ref[KNOWN_ADC]==711 && ref[MICROLITERS]==110);
      arm();
    }
    const auto count=starts.size();
    assert(!move("y","down") && !move("x","home") && !move("tray","vial",1));
    assert(!move("tray","vial",2) && client.last_result=="Move Y home first");
    assert(!move("tray","home") && client.last_result=="Move Y home first");
    for(unsigned dir:{1u,2u})
      assert(!panel::jog(client,"x",dir,30) && !panel::jog(client,"tray",dir,30));
    pins&=~MT_Y_SW; advance(180); // false low cannot release the latch
    assert(!move("x","rinse") && !client.drive(MT_TRAY,1,100));
    pins|=MT_Y_SW; advance(180);
    assert(!client.y_down() && reference_text(ref,pins,true)=="None");
    assert(starts.size()==count && client.armed && !client.fault);
    raise();
  };
  auto teach=[&](unsigned index,unsigned edges) {
    const char *names[]={"y_down_vial","y_down_rinse","y_down_chamber"};
    const auto old=depths;
    const auto old_refs=ref;
    assert(client.station_id()==index+1 && client.y_depth()==0);
    manual_y=0;
    auto pulse=[](unsigned count) {
      while(count--) {
        manual_y=1; mt_position_poll(now);
        manual_y=0; mt_position_poll(now);
      }
    };
    assert(panel::jog(client,"y",1,100)); advance(20);
    assert(active==MT_BIT(MT_Y)); pulse(17);
    pins|=MT_Y_SW; advance(1); assert(!active);
    pulse(3); // coast after leaving the upper contact
    advance(300); assert(client.y_depth()==20);
    assert(panel::jog(client,"y",1,60)); advance(20);
    assert(active==MT_BIT(MT_Y)); pulse(edges-7);
    advance(350); assert(client.y_depth()==edges+13);
    assert(panel::jog(client,"y",2,30)); advance(20);
    assert(active==MT_BIT(MT_Y)); pulse(13);
    advance(310);
    assert(client.y_depth()==edges && !client.y_down() && !client.y_raised());
    assert(!move("x","home") && !move("tray","home"));
    assert(!panel::reference(client,ref,depths,names[index],0));
    client.disarm(); advance(160);
    const auto runs=starts.size();
    assert(!panel::reference(client,ref,depths,names[(index+1)%3],0));
    assert(old==depths);
    assert(panel::reference(client,ref,depths,names[index],0));
    for(unsigned i=0;i<3;i++) assert(depths[i]==(i==index ? edges : old[i]));
    assert(old_refs==ref && !active && !client.armed && starts.size()==runs);
    manual_y=-1;
    arm(); raise();
    lower(edges,station_name(index+1));
  };
  for(auto target:{"rinse","vial","chamber"}) {
    station(target);
    if (*target=='v') assert(!move("y","down") && client.last_result=="Select carousel vial first");
    else if (*target=='r') { lower(1650,"Rinse"); teach(1,1517); }
    else { lower(730,"Chamber"); teach(2,652); }
    pins&=~MT_X_SW; advance(120);
  }
  assert(!move("y","down") && client.last_result=="Select X station first");
  // Model the two physical sensors independently. PF5 is only offered
  // when a home search is expected, never between indexed moves.
  auto marker=[](bool reverse) {
    auto signal=[](bool high,unsigned ms) {
      if(high) pins|=MT_INDEX;
      else pins&=~MT_INDEX;
      advance(ms);
    };
    assert(active==MT_BIT(MT_TRAY) && directions[MT_TRAY]==(reverse?1u:2u));
    signal(!reverse,20); // leave a partial marker, if any
    signal(reverse,1); signal(!reverse,10);
    assert(active==MT_BIT(MT_TRAY)); // contact bounce
    signal(reverse,20); signal(!reverse,10);
    assert(!active);
  };
  auto align=[]() {
    advance(820); assert(active==MT_BIT(MT_TRAY) && directions[MT_TRAY]==1);
    pins&=~MT_INDEX; // positive alignment trim backs into the marker
    advance(160); assert(!active && ends[MT_TRAY]-began[MT_TRAY]==160);
    advance(410);
  };
  auto home=[&]() {
    assert(active==MT_BIT(MT_TRAY) && directions[MT_TRAY]==2);
    pins&=~MT_HOME; advance(20);
    for(int i=0;i<11;i++) {
      pins&=~MT_INDEX; advance(600); pins|=MT_INDEX; advance(550);
    }
    assert(active==MT_BIT(MT_TRAY)); // PF5 can stay low over four seconds
    pins|=MT_HOME; advance(480);
    marker(false); align();
  };
  auto travel=[&](int steps) {
    if(!steps) return;
    bool reverse=steps<0;
    for(int i=0;i<std::abs(steps);i++) {
      if(i) advance(430);
      marker(reverse);
    }
    if(reverse) {
      advance(410);
      assert(active==MT_BIT(MT_TRAY) && directions[MT_TRAY]==1);
      advance(300);
      assert(!active && ends[MT_TRAY]-began[MT_TRAY]==300);
      advance(410);
      assert(active==MT_BIT(MT_TRAY) && directions[MT_TRAY]==2);
      pins|=MT_INDEX; advance(10);
      assert(!active);
    }
    align();
  };
  auto vial=[&](unsigned target,int steps,bool seek=false) {
    auto total=starts.size();
    assert(move("tray",target?"vial":"home",target)); advance(50);
    if(seek) home();
    travel(steps);
    advance(150); done("Reached");
    if(!steps && !seek) assert(starts.size()==total);
  };
  vial(0,0,true);
  vial(1,0); vial(0,0);
  {
    // Both firmware state machines, real command timings, simulated contacts.
    station("chamber");
    assert(client.station_id()==3 && (pins&MT_X_SW));
    client.disarm(); advance(160);
    recipe::Runner cycle;
    VialStore stock;
    const auto start=now;
    const auto groups=bus.commands[MT_PUMPS];
    unsigned mixes=0,steps=0,x_moves=0;
    assert(cycle.stir(client,now));
    while (cycle.running && now-start<300000) {
      advance(5);
      cycle.poll(client,stock,now);
      if (active==MT_BIT(MT_X)) {
        assert(client.y_raised() && !mixes && !steps && !x_moves);
        assert(cycle.status=="Stirring - Moving X to Vial");
        ++x_moves;
        // From Chamber the home contact starts high. Move to the falling
        // edge and count the calibrated 1390 encoder pulses towards Vial.
        assert(directions[MT_X]==1);
        advance(50);
        pins&=~MT_X_SW;
        advance(404);
        assert(active==MT_BIT(MT_X) && directions[MT_X]==1);
        pins|=MT_X_SW;
        advance(1390*2);
        assert(!active && ends[MT_X]-began[MT_X]>=2779 && ends[MT_X]-began[MT_X]<=2780);
        advance(550);
        assert(client.station_id()==1);
      } else if (active==MT_BIT(MT_TRAY)) {
        assert(client.y_raised() && client.station_id()==1 && mixes==steps+1);
        travel(1);
        ++steps;
      } else if (active==MT_BIT(MT_MIX)) {
        assert(client.y_raised() && client.station_id()==1 && client.vial_indexed() && directions[MT_MIX]==20);
        assert(steps==mixes);
        ++mixes;
        assert(cycle.status=="Stirring vial "+std::to_string(mixes)+"/12");
        advance(20000);
        assert(!active && ends[MT_MIX]-began[MT_MIX]==20000);
      } else assert(!active);
    }
    advance(160);
    assert(!cycle.running && !client.armed && client.idle() && client.vial_indexed());
    assert(x_moves==1 && mixes==12 && steps==12 && bus.commands[MT_PUMPS]==groups);
    assert(cycle.status=="Stirring complete - 12 vials");
    printf("Stirring passed: Chamber to Vial, 12 x 20 s, returned to Home, %u ms including simulated indexing\n",now-start);
    arm();
    vial(1,0);
    pins&=~MT_X_SW; advance(120);  // Restore the starting X contact for the next tests.
  }
  vial(12,-1); vial(11,-1); vial(10,-1); vial(11,1);
  vial(0,2); vial(5,4); vial(12,-5); vial(1,1);
  // Cover all ordered pairs, both wrap directions and both six-slot ties.
  for(int from=1;from<=12;from++) {
    if(from!=1) vial(from,1);
    for(int to=1;to<=12;to++) {
      int steps=to-from;
      if(steps>6) steps-=12;
      if(steps< -6) steps+=12;
      vial(to,steps); vial(from,-steps);
    }
  }
  client.disarm(); advance(160); arm();
  vial(11,-1);
  assert(move("tray","vial",10)); advance(100); client.stop_channel(MT_TRAY);
  advance(150); done("Cancelled");
  vial(10,-3,true); // lost the reference on interruption
  assert(panel::jog(client,"tray",1,30)); advance(240);
  vial(5,4,true);
  pins^=MT_INDEX; advance(150);
  vial(5,4,true); // external change invalidates position
  pins&=~(MT_INDEX|MT_HOME); advance(150);
  vial(0,0,true); // start I0 H0, keep H0 for 12.65 seconds while slots pass
  vial(1,0);
  pins&=~MT_HOME; advance(150);
  assert(move("tray","home")); advance(50);
  for(int i=0;i<14;i++) {
    pins|=MT_INDEX; advance(180); pins&=~MT_INDEX; advance(180);
  }
  advance(120); done("Marker not found"); // lost flag, motor still turning
  vial(1,0,true);
  puts("Carousel passed: 144 pairs, both directions, Home = 1, same vial, jog, re-index, long low flag and missing flag");
  station("vial");
  const auto before_descent=starts.size();
  lower(1650,"Vial");
  // Only the descent and ascent may have run. Requests while immersed
  // or while the upper sensor was settling must never run later.
  advance(1200);
  assert(client.idle() && client.armed && !client.fault && !active);
  assert(starts.size()==before_descent+2 && starts[before_descent]==MT_BIT(MT_Y)
         && starts[before_descent+1]==MT_BIT(MT_Y));
  vial(2,1); // a new, explicit request now succeeds from vial 1
  teach(0,1643);
  assert((depths==Depths{1643,1517,652}));
  assert(panel::depth_status(client,depths)==" / Y: Vial 0 / Depths: 1643 1517 652");
  puts("Y teaching passed: multiple jogs, coast, reverse trim, three saved targets and exact recall");
  puts("Vial interlock passed: no carousel jog, Home or indexing until Y is raised, no replay");
  assert(move("y","down")); advance(40); pins|=MT_Y_SW; advance(40);
  client.stop_channel(MT_Y); advance(180); done("Cancelled");
  assert(client.y_depth()==MT_DEPTH_UNKNOWN);
  assert(!move("x","rinse") && !move("tray","home") && !move("y","down") && !client.y_down());
  assert(move("y","home")); advance(40); pins&=~MT_Y_SW; advance(40);
  client.disarm(); advance(160); arm();
  assert(!client.y_raised() && !move("x","rinse") && !move("tray","vial",3));
  const auto holds=starts.size();
  assert(move("y","home")); advance(550); done("Reached");
  assert(client.y_raised() && holds==starts.size());
  encoder_still=true;
  assert(move("y","down")); advance(40); pins|=MT_Y_SW; advance(180); done("No travel");
  encoder_still=false;
  assert(!move("x","home")); raise();
  assert(panel::jog(client,"x",1,30)); advance(210);
  assert(!move("y","down") && client.last_result=="Select X station first");
  puts("Needle passed: all stations, indexed vial, blocked X and tray, jog, test, false low, STOP and stall");
  assert(move("syringe","volume",.5)); advance(45);
  assert(active==MT_BIT(MT_SYR) && directions[MT_SYR]==2);
  for(adc=145;adc<2735;adc+=5) advance(10);
  assert(client.mask==MT_BIT(MT_SYR) && !active && brake_on);
  advance(560); done("Reached - Syringe 0.500 mL");
  assert(move("syringe","volume",0)); advance(45);
  assert(active==MT_BIT(MT_SYR) && directions[MT_SYR]==1);
  for(;adc>140;adc-=5) advance(10);
  advance(550); done("Reached - Syringe empty");
  set_rest_adc(105); n=starts.size();
  assert(move("syringe","volume",0)); advance(160);
  done("Reached"); assert(starts.size()==n);
  ref={140,3706,800};
  set_rest_adc(1541);
  assert(move("syringe","volume",.5)); advance(45);
  assert(active==MT_BIT(MT_SYR) && directions[MT_SYR]==2);
  adc=2368; advance(30); assert(!active && brake_on);
  adc=2369; advance(540); done("Reached - Syringe 0.500 mL");
  assert(move("syringe","volume",.11)); advance(45);
  assert(active==MT_BIT(MT_SYR) && directions[MT_SYR]==1);
  adc=630; advance(540); done("Reached - Syringe 0.110 mL");
  // Salifert KH, first rinse draw. A delayed breakaway or a brief pause
  // while taking up the seal must not end the move at the first STATUS.
  ref={95,3710,790};
  set_rest_adc(95);
  assert(move("syringe","volume",.8f)); advance(210);
  assert(client.mask==MT_BIT(MT_SYR) && active==MT_BIT(MT_SYR));
  assert(directions[MT_SYR]==2);
  adc=224; advance(360);
  assert(client.mask==MT_BIT(MT_SYR) && active==MT_BIT(MT_SYR));
  for (unsigned step=1;step<=5;step++) {
    adc=224+step; advance(155);
    assert(active==MT_BIT(MT_SYR) && directions[MT_SYR]==2);
  }
  for (unsigned value=230;value<3756;value+=4) { adc=value; advance(10); }
  adc=3756; advance(600); done("Reached - Syringe 0.800 mL");
  // Near-target dispense with a loaded motor. Ignore the initial flat
  // region but still stop on the actual requested position.
  assert(move("syringe","volume",.79f)); advance(370);
  assert(client.mask==MT_BIT(MT_SYR) && directions[MT_SYR]==1);
  adc=3710; advance(600); done("Reached - Syringe 0.790 mL");
  // Only an explicit zero command treats the end of travel as completion.
  // The MCU must still stop driving and its raw report stays available.
  assert(move("syringe","volume",0));
  for (int i=0;i<70;++i) { adc=3710+(i%3)-1; advance(10); }
  done("Stroke complete");
  assert(client.empty_stroke_done() && client.move_code==MT_NO_TRAVEL && !brake_on);
  assert(syringe_ml(ref,client.adc)>.78f);
  puts("Rinse draw passed: delayed start, pause, slow progress and short dispense");
  for (auto rest:{146u,184u,186u,187u,240u}) {
    set_rest_adc(rest);
    auto drives=starts.size();
    assert(move("syringe","volume",0));
    advance(630);
    // The first terminal report completes the command, even without ADC_STABLE.
    done("Stroke complete");
    assert(starts.size()>drives && directions[MT_SYR]==1);
    drives=starts.size();
    advance(400);
    assert(client.move_code==MT_NO_TRAVEL && starts.size()==drives);
    assert(client.empty_stroke_done() && client.adc==rest && ref[ZERO_ADC]==95);
    assert(move("syringe","volume",.010f));
    advance(1000);
    if (rest==146) done("Reached");
    else done("No travel");
    assert(!client.empty_stroke_done() && syringe_ml(ref,client.adc)>0);
  }
  // Reach zero then release the seal above the target.
  set_rest_adc(300);
  assert(move("syringe","volume",0)); advance(90);
  adc=95; advance(45); adc=239; advance(640);
  done("Stroke complete");
  assert(client.move_code==MT_OUTSIDE_TARGET && client.empty_stroke_done());
  set_rest_adc(146);
  assert(move("syringe","volume",0)); advance(230);
  client.disarm(); advance(500);
  assert(!active && client.idle() && !client.armed && !client.empty_stroke_done());
  arm();
  assert(move("syringe","volume",0)); advance(630);
  for (unsigned i=0;i<16;++i) { adc=i%2 ? 148 : 173; advance(90); }
  done("Stroke complete");
  assert(client.empty_stroke_done());
  set_rest_adc(146);
  assert(move("syringe","volume",.8f)); advance(850); done("No travel");
  assert(!client.empty_stroke_done());
  puts("Empty stroke passed: no retry, rebound, unchanged ADC, 10 uL target, blocked draw and disarm");
  ref={95,3706,800};
  for(double speed:{.30,.38,.55}) for(double brake_tau:{6.,16.,32.}) {
    for(int from:{940,1046,95,3706}) syringe_model(from,200,speed,brake_tau);
    syringe_model(95,800,speed,brake_tau);
    syringe_model(3706,0,speed,brake_tau);
  }
  printf("Syringe simulation: %u single-direction moves, max nonzero target error %u counts, "
         "empty coast %u counts, longest %u ms\n",runs,worst,coast,longest);
  set_rest_adc(998); n=starts.size();
  assert(move("syringe","volume",.2)); advance(150); done("Reached");
  assert(starts.size()==n && !brake_on);
  set_rest_adc(940);
  assert(move("syringe","volume",.2)); advance(60);
  client.disarm(); advance(500); assert(!client.armed && !active && !brake_on);
  arm();
  assert(move("syringe","volume",.2)); advance(60);
  adc=998; advance(12); assert(!active && brake_on);
  n=starts.size(); adc=1046; advance(600); done("Stopped short or overshot");
  assert(starts.size()==n && !brake_on);
  assert(move("syringe","volume",.2)); advance(50);
  adc=4095; advance(660); done("Check syringe ADC");
  assert(client.syringe_paused() && !client.recipe_position_available() && !client.syringe_start_refused());
  assert(!brake_on); adc=1046; advance(360);
  assert(client.recipe_position_available() && client.syringe_paused() && !client.syringe_at_target());
  // At 2 ms per sample, up to two rail readings leave the median intact.
  // Three pause the drive until five fresh samples arrive, in the same MOVE.
  for (unsigned gap:{1u,2u,4u,6u,100u,499u,500u}) for (unsigned from:{198u,1250u}) {
    set_rest_adc(from);
    const unsigned requests=bus.commands[MT_MOVE];
    assert(move("syringe","volume",.2));
    for (unsigned ms=0;ms<100 && !active;++ms) advance(1);
    assert(active==MT_BIT(MT_SYR));
    const unsigned direction=from<998 ? 2 : 1;
    assert(directions[MT_SYR]==direction);
    adc=from<998 ? 406u : 1100u; advance(12);
    adc=from<998 ? 4095u : 0u; advance(gap);
    assert(!client.idle() && client.armed && !client.syringe_paused());
    assert(gap<=4 ? active==MT_BIT(MT_SYR) && !brake_on : !active);
    adc=from<998 ? 420u : 1099u; advance(8);
    assert(gap<=4 ? active==MT_BIT(MT_SYR) && !brake_on : !active);
    advance(2); assert(active && directions[MT_SYR]==direction);
    adc=998; advance(610); done("Reached");
    assert(bus.commands[MT_MOVE]==requests+1 && client.syringe_at_target());
  }
  // A dropout during the brake or settling must never restart the motor.
  for (unsigned delay:{0u,30u,200u}) {
    set_rest_adc(720);
    assert(move("syringe","volume",.2)); advance(40);
    if (delay) { adc=998; advance(delay); }
    n=starts.size(); adc=65535; advance(500);
    assert(!active && !client.idle());
    adc=998; advance(630); done("Reached");
    assert(starts.size()==n && client.syringe_at_target());
  }
  set_rest_adc(420);
  assert(move("syringe","volume",.2)); advance(60);
  adc=0; advance(300); n=starts.size();
  client.disarm(); advance(160); set_rest_adc(440);
  assert(!active && !client.armed && !brake_on && starts.size()==n);
  arm();
  puts("STM32 ADC gaps passed: one MOVE through 500 ms, no reversal, no replay after disarm");
  adc=1046; advance(15); n=starts.size();
  assert(move("syringe","volume",.2)); advance(110);
  assert(client.syringe_start_refused() && !client.syringe_paused() && starts.size()==n);
  advance(250);
  pins|=MT_X_SW; advance(150);
  encoder_still=true;
  assert(move("x","home")); advance(260); done("No travel");
  encoder_still=false;
  pins^=MT_INDEX; advance(150);
  assert(move("tray","home")); advance(60);
  pins&=~MT_HOME; advance(30); pins|=MT_HOME; advance(4700); done("Marker not found");
  assert(move("tray","home")); advance(80);
  client.stop_channel(MT_TRAY); advance(1200); done("Cancelled");
  assert(move("tray","home")); advance(80); client.disarm(); advance(1100);
  assert(!active && !client.armed && client.idle() && client.destination().empty());
  arm(); assert(move("x","home")); advance(60);
  pins|=MT_WET; advance(250);
  assert(!active && !client.armed && client.fault==MT_LEAK);
  pins&=~MT_WET; advance(160); client.clear(); advance(150);
  arm(); assert(move("tray","home")); advance(80); assert(active);
  advance(810,false); assert(!active);
  puts("Position targets passed: X encoder, Y home, carousel 1/5/12, 0.500 mL, empty, missing signals, stop, leak and heartbeat");
}

int main() {
  run();
  programs();
  faults();
  bench();
  native_jogs();
  feedback();
  calibrations();
  panel_controls();
  direct();
  startup_drain();
  positions();
  puts("MTIO v2 OK: 15 groups, deadlines, faults, reconnect, interlocks, LCD, RGB and calibration");
}
