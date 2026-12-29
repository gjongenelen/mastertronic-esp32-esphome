// Standalone F030R8 ROM and GPIO simulation. Never opens a device.
#include "../esphome/mastertronic_pi_boot.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <iostream>
#include <vector>
using namespace mastertronic;
using namespace mastertronic::service;
constexpr uint8_t options[]={0xaa,0x55,0xff,0,0xff,0,0xff,0,0xff,0,0xff,0,0xff,0,0xff,0};

struct Rom {
  std::vector<uint8_t> mem=std::vector<uint8_t>(65536,0x33), rx;
  unsigned sent=0;
  unsigned phase=0, addr=0, erase_count=0, writes=0, options_read=0;
  bool ext=true, badid=false, badopt=false, corrupt=false, badfinal=false, nack=false;
  int available() { return std::min<int>(rx.size(),37); }
  bool read_array(uint8_t *p,size_t n) {
    assert(n<=rx.size()); std::copy_n(rx.begin(),n,p); rx.erase(rx.begin(),rx.begin()+n);
    return true;
  }
  void write_array(const uint8_t *p,size_t n) {
    ++sent; assert(rx.empty());
    rx={0x79};
    if (nack) { rx={0x1f}; return; }
    uint8_t sum=0;
    for (size_t i=0;i<n;++i) sum^=p[i];
    if (phase==0) {
      if (n==1) { assert(*p==0x7f); return; }
      assert(n==2 && sum==0xff);
      switch (*p) {
        case 0: rx={0x79,6,0x21,0,1,2,0x11,0x31,uint8_t(ext?0x44:0x43),0x79}; return;
        case 2: rx={0x79,1,4,uint8_t(badid?0x42:0x40),0x79}; return;
        case 0x11: case 0x31: case 0x43: case 0x44: phase=*p; return;
        default: assert(false);
      }
    }
    if (phase==0x43 || phase==0x44) {
      assert(phase==(ext?0x44:0x43) && n==(ext?5:3) && sum==0);
      for (size_t i=0;i<n-2;++i) assert(!p[i]);
      assert(p[n-2]==erase_count && erase_count<28 && options_read==2);
      std::fill_n(mem.data()+1024*erase_count++,1024,0xff);
    } else if (phase==0x11 || phase==0x31) {
      assert(n==5 && !sum);
      addr=0; for(int i=0;i<4;i++) addr=(addr<<8)|p[i];
      ++phase;
      return;
    } else if (phase==0x12) {
      assert(n==2 && sum==0xff);
      if (addr==0x1ffff800) {
        assert(*p==15); ++options_read;
        rx.insert(rx.end(),options,options+16);
        if (badopt) rx[1]^=1;
      } else {
        assert(*p==255 && addr>=0x08000000 && addr<=0x0800ff00);
        const uint8_t *q=mem.data()+(addr-0x08000000u);
        rx.insert(rx.end(),q,q+256);
        if ((corrupt && options_read==3 && addr==0x08000100) ||
            (badfinal && options_read==4 && addr==0x08000000)) rx[9]^=1;
      }
    } else {
      assert(phase==0x32 && n==258 && p[0]==255 && !sum);
      assert(addr>=0x08000000 && addr<0x08007000 && !(addr&255));
      unsigned off=addr-0x08000000;
      assert(erase_count==off/1024+1 || (!off && erase_count==28));
      assert(options_read==(off ? 2u : 3u));
      ++writes;
      for(unsigned i=0;i<256;i++) { assert(mem[off+i]==255); mem[off+i]=p[i+1]; }
    }
    phase=0;
  }
};

struct SimPins {
  bool boot=false, low=false, even=false, can_save=true, wiring_ok=true;
  unsigned assertions=0;
  Guard guard{};
  Guard load() { return guard; }
  bool save(const Guard &g) { if (!can_save) return false; guard=g; return true; }
  bool setup(bool b) { boot=b; low=false; return true; }
  bool select(bool b) { boot=b; return true; }
  bool reset(bool b) { low=b; if(b) ++assertions; return true; }
  bool levels(bool b,bool l) { return wiring_ok && boot==b && low==l; }
  bool parity(Rom *,bool b) { assert(low); even=b; return true; }
};
std::string hash_bytes(const uint8_t *p,size_t n) {
  Digest d;
  assert(d.start() && d.add(p,n));
  return d.hex();
}
std::string encode(const uint8_t *p,size_t n) {
  std::string out;
  while(n--) {
    char v[3];
    std::snprintf(v,sizeof(v),"%02x",unsigned(*p++));
    out+=v;
  }
  return out;
}
struct Bench {
  Rom bus;
  SimPins pins;
  Controller m;
  BootControl svc;
  uint32_t now=0;
  std::vector<uint8_t> image=std::vector<uint8_t>(Programmer::limit,0xff);
  unsigned length=6616;
  std::string expected;
  explicit Bench(unsigned bytes=6616) : length(bytes) {
    std::fill_n(image.begin(),length,0x42);
    uint32_t vectors[]={0x20002000,0x080000c1};
    std::memcpy(image.data(),vectors,8);
    expected=hash_bytes(image.data(),image.size());
    svc.setup(m,pins);
    assert(!pins.assertions && !svc.active());
  }
  std::string req(std::string op,int pos=0,std::string data="",int ticket=23) {
    return svc.request(&bus,now,ticket,op,pos,data);
  }
  void step(unsigned ms=5) {
    now+=ms;
    svc.poll(m,&bus,pins,now);
    if(svc.active()) { m.auto_connect(now,true,[]{return 19u;}); m.poll(&bus,now); }
  }
  void wait() {
    for(int n=0;n<20000 && svc.flash.busy();++n) step();
    assert(!svc.flash.busy());
  }
  void enter() {
    const auto sent=bus.sent;
    assert(svc.change(m,pins,true,now));
    step(499); assert(pins.boot && !pins.low);
    step(1); assert(pins.low);
    step(499); assert(pins.low);
    step(1); assert(!pins.low && pins.even);
    step(1999); assert(bus.sent==sent);
    step(1); assert(bus.sent==sent+1);
    assert(!svc.change(m,pins,false,now));
    assert(!svc.change(m,pins,true,now,true));
    wait();
  }
  void upload(bool corrupt=false) {
    assert(req("begin",length,svc.flash.current+svc.flash.tail+expected)=="uploading");
    assert(req("chunk",0,"aa",12)=="occupied");
    assert(req("chunk",2,"aa")=="refused");
    assert(req("chunk",0,"zz")=="bad_chunk");
    assert(!svc.change(m,pins,false,now));
    for(unsigned n=0;n<length;n+=512) {
      auto part=encode(image.data()+n,std::min(512u,length-n));
      if(corrupt && n==512) part[0]='0';
      assert(req("chunk",n,part)=="uploading");
    }
    assert(req("commit",length,expected)==(corrupt ? "digest_mismatch" : "rechecking"));
  }
};

// Line-oriented mock of the ESPHome action for the offline Python test.
int simulate() {
  Bench b;
  b.enter();
  std::string op, data;
  int ticket, offset;
  while (std::cin >> ticket >> op >> offset >> data) {
    if (data=="-") data.clear();
    const std::string status=b.req(op,offset,data,ticket);
    auto &flash=b.svc.flash;
    std::cout << status << ' ' << ticket << ' ' << flash.offset << ' ' << flash.current
              << ' ' << flash.tail << ' ' << (flash.target.empty() ? "-" : flash.target)
              << ' ' << b.svc.locked() << ' ' << b.bus.erase_count << std::endl;
    if (op=="commit" && flash.state==Programmer::rechecking) b.wait();
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc==2 && std::string(argv[1])=="--simulate") return simulate();
  for (auto length:{256u,257u,7156u,Programmer::limit-1,Programmer::limit}) {
    Bench b(length);
    b.enter(); b.upload(); b.wait();
    assert(b.req("status")=="verified" && !b.svc.locked() && b.bus.erase_count==28);
    assert(std::equal(b.image.begin(),b.image.end(),b.bus.mem.begin()));
  }
  // Interrupted final acknowledgement after writing the vector block.
  // A full readback can verify the exact target without a second erase.
  {
    Bench b(7156);
    b.enter(); b.upload();
    while (b.svc.flash.state!=Programmer::verifying) {
      assert(b.svc.flash.busy());
      b.step();
    }
    assert(b.svc.locked());
    Bench restart;
    restart.pins.guard=b.pins.guard;
    restart.bus.mem=b.bus.mem;
    restart.svc.setup(restart.m,restart.pins);
    assert(restart.svc.locked() && restart.svc.bootloader());
    assert(restart.svc.change(restart.m,restart.pins,true,0,true));
    restart.step(500); restart.step(500); restart.step(2000); restart.wait();
    assert(!restart.svc.locked() && restart.req("status")=="verified");
    assert(!restart.bus.erase_count && !restart.bus.writes && restart.svc.flash.current==b.expected);
  }
  for(bool extended:{false,true}) {
    Bench b;
    b.now=UINT32_MAX-800;
    b.bus.ext=extended;
    b.m.online=true; b.m.armed=true;
    assert(!b.svc.change(b.m,b.pins,true,b.now));
    b.m.armed=false; b.m.arm();
    assert(!b.svc.change(b.m,b.pins,true,b.now));
    b.m.disarm(); b.m.suspend(); b.m.resume(0);
    assert(b.req("begin")=="application");
    b.enter();
    assert(b.req("status")=="ready" && b.bus.erase_count==0 && b.pins.guard.mode==1);
    const auto old=b.bus.mem;
    assert(b.svc.flash.current==hash_bytes(old.data(),Programmer::limit));
    assert(b.svc.flash.tail==hash_bytes(old.data()+Programmer::limit,65536-Programmer::limit));
    b.upload(true);
    assert(b.bus.erase_count==0 && b.req("cancel")=="ready");
    b.upload();
    while (!b.svc.locked()) b.step();
    assert(b.pins.guard.mode==2 && b.bus.erase_count==0);
    assert(!b.svc.change(b.m,b.pins,false,b.now));
    assert(!b.svc.change(b.m,b.pins,true,b.now,true));
    b.m.wifi_lost(); b.m.stop(); b.m.connect(15);
    b.wait();
    assert(b.req("status")=="verified" && !b.svc.locked());
    assert(b.bus.options_read==4 && b.bus.erase_count==28);
    assert(std::equal(b.image.begin(),b.image.end(),b.bus.mem.begin()));
    assert(std::equal(old.begin()+Programmer::limit,old.end(),b.bus.mem.begin()+Programmer::limit));
    assert(b.svc.change(b.m,b.pins,false,b.now));
    b.step(500); assert(!b.pins.boot && b.pins.low);
    b.step(500); assert(!b.pins.low && !b.pins.even);
    b.step(2000); assert(!b.svc.active() && !b.m.armed && b.pins.guard.mode==0);
  }
  {
    Bench b;
    assert(b.svc.change(b.m,b.pins,false,b.now,true));
    b.step(500); b.step(500); b.step(2000);
    assert(b.pins.assertions==1 && !b.pins.boot && !b.svc.active() && !b.bus.sent);
    b.enter();
    assert(b.svc.change(b.m,b.pins,true,b.now,true));
    b.step(500); b.step(500); b.step(2000); b.wait();
    assert(b.pins.assertions==3 && b.req("status")=="ready" && !b.bus.erase_count);
  }
  for(unsigned fault=0;fault<3;fault++) {
    Bench b;
    b.bus.nack=fault==0; b.bus.badid=fault==1; b.bus.badopt=fault==2;
    b.enter(); assert(b.svc.flash.state==Programmer::failed && !b.bus.erase_count);
    assert(b.svc.change(b.m,b.pins,false,b.now));
  }
  {
    Bench b; b.enter(); b.upload(); b.pins.can_save=false; b.wait();
    assert(b.req("status")=="storage_error" && !b.bus.erase_count);
  }
  {
    Bench b; b.enter(); b.upload(); b.bus.mem[15]^=1; b.wait();
    assert(b.req("status")=="app_changed" && !b.bus.erase_count);
  }
  {
    Bench b; b.enter(); b.upload(); b.bus.mem.back()^=1; b.wait();
    assert(b.req("status")=="preserved_area" && !b.bus.erase_count);
  }
  {
    Bench b; b.enter(); b.upload(); b.bus.corrupt=true; b.wait();
    assert(b.req("status")=="verify_failed" && b.svc.locked());
    assert(b.bus.mem[0]==255 && b.bus.mem[255]==255);
    assert(!b.svc.change(b.m,b.pins,false,b.now));
    // Simulate an ESP restart while the write lock is set.
    Bench recovery;
    recovery.pins.guard=b.pins.guard;
    recovery.bus.mem=b.bus.mem;
    recovery.svc.setup(recovery.m,recovery.pins);
    assert(recovery.pins.assertions==0 && recovery.svc.locked());
    assert(!recovery.svc.change(recovery.m,recovery.pins,false,0));
    assert(recovery.svc.change(recovery.m,recovery.pins,true,0,true));
    recovery.step(500); recovery.step(500); recovery.step(2000); recovery.wait();
    assert(recovery.req("begin",recovery.length,std::string(192,'a'))=="recovery_image_required");
    recovery.upload(); recovery.wait();
    assert(recovery.req("status")=="verified" && !recovery.svc.locked());
  }
  std::puts("PI ROM simulation passed: GPIO timing, 8E1/8N1, guards, erase variants, readback, disconnect and recovery");
}
