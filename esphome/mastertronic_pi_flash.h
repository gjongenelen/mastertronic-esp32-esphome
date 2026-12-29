#pragma once
#include <array>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#ifdef ESP_PLATFORM
#include "mbedtls/sha256.h"
#else
#include <openssl/evp.h>
#endif

namespace mastertronic::service {

class Digest {
#ifdef ESP_PLATFORM
  mbedtls_sha256_context ctx{};
 public:
  Digest() { mbedtls_sha256_init(&ctx); }
  ~Digest() { mbedtls_sha256_free(&ctx); }
  bool start() { return mbedtls_sha256_starts(&ctx, 0) == 0; }
  bool add(const uint8_t *p, size_t n) { return mbedtls_sha256_update(&ctx, p, n) == 0; }
  bool finish(uint8_t *out) { return mbedtls_sha256_finish(&ctx, out) == 0; }
#else
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
 public:
  ~Digest() { EVP_MD_CTX_free(ctx); }
  bool start() { return ctx && EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) == 1; }
  bool add(const uint8_t *p, size_t n) { return EVP_DigestUpdate(ctx, p, n) == 1; }
  bool finish(uint8_t *out) { return EVP_DigestFinal_ex(ctx, out, nullptr) == 1; }
#endif
  std::string hex() {
    uint8_t bytes[32];
    if (!finish(bytes)) return {};
    constexpr char alphabet[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (auto v : bytes) { out += alphabet[v >> 4]; out += alphabet[v & 15]; }
    return out;
  }
};

// Fixed STM32F030R8 layout. No arbitrary addresses, erase commands, option
// writes, unprotect operations or raw memory reads are exposed over the API.
class Programmer {
 public:
  static constexpr unsigned limit = 28 * 1024, size = 64 * 1024;
  enum State { idle, checking, ready, uploading, rechecking, prepared, writing,
               body, vector, verifying, verified, failed };
  State state = idle;
  std::string current, tail, target;
  unsigned offset = 0;
  bool busy() const { return state != idle && state != ready && state != verified && state != failed; }
  const char *status() const {
    const char *names[] = {"idle","checking","ready","uploading","rechecking","prepared",
                           "writing","body","vector","verifying","verified","failed"};
    return state == failed ? error : names[state];
  }
  void clear() {
    staged.reset(); state = idle; owner = 0; current.clear(); target.clear(); tail.clear();
    offset = 0; used = need = 0; error = nullptr; stage = none;
  }
  void fail(const char *why) { error = why; state = failed; staged.reset(); }
  template<class Bus> void start(Bus *bus, uint32_t now) {
    clear(); state = checking;
    const uint8_t sync_byte = 0x7f;
    send(bus,now,sync,&sync_byte,1);
  }
  // The host binds a single session to the observed app, preserved region
  // and new image. A chunk is never forwarded to the ROM as it arrives.
  template<class Bus>
  const char *request(Bus *bus, uint32_t now, int ticket, const std::string &op,
                      int pos, const std::string &data) {
    if (op == "status") return status();
    if (ticket <= 0 || (owner && owner != ticket)) return "occupied";
    if (op == "begin" && state == ready && pos >= 256 && pos <= int(limit) &&
        data.size() == 192 && !data.compare(0,64,current) && !data.compare(64,64,tail)) {
      if (data.find_first_not_of("0123456789abcdef") != std::string::npos) return "bad_digest";
      // Only hold the application's occupied 256-byte blocks. Request
      // memory without throwing on an ESP build with exceptions disabled.
      const unsigned capacity=(unsigned(pos)+255u)&~255u;
      staged.reset(static_cast<uint8_t *>(std::malloc(capacity)));
      if (!staged) return "no_memory";
      target = data.substr(128);
      std::memset(staged.get(),0xff,capacity);
      length = unsigned(pos); offset = 0; owner = ticket; since = now;
      state = uploading;
      return status();
    }
    if (state != uploading || ticket != owner) return "refused";
    if (op == "cancel") { cancel(); return status(); }
    if (op == "chunk" && pos == int(offset) && data.size() && data.size() <= 1024 &&
        !(data.size() % 2) && offset + data.size()/2 <= length) {
      auto nibble = [](char c) {
        return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1;
      };
      for (unsigned i=0; i<data.size(); i+=2) {
        const int hi=nibble(data[i]), lo=nibble(data[i+1]);
        if (hi<0 || lo<0) return "bad_chunk";
        staged[offset+i/2] = uint8_t((hi<<4)|lo);
      }
      offset += data.size()/2; since = now;
      return status();
    }
    if (op == "commit" && pos == int(length) && offset == length && data == target && !bus->available()) {
      uint32_t sp, pc;
      std::memcpy(&sp, staged.get(), 4);
      std::memcpy(&pc, staged.get()+4, 4);
      if (sp<=0x20000000 || sp>0x20002000 || (sp&7) || !(pc&1) ||
          pc<base+0xc0 || pc>=base+length) return "invalid_vectors";
      if (!hash.start()) return "hash_error";
      for (unsigned i=0;i<limit;i+=256)
        if (!hash.add(image_block(i),256)) return "hash_error";
      if (hash.hex()!=target) return "digest_mismatch";
      scan(bus,now,rechecking);
      return status();
    }
    return "refused";
  }

  // Called only after the persistent interrupted-write guard is committed.
  template<class Bus> void authorize(Bus *bus, uint32_t now) {
    if (state != prepared || !staged || bus->available()) return fail("not_ready");
    state = writing; page = 0; offset = 0;
    erase(bus,now);
  }

 private:
  static constexpr uint32_t base = 0x08000000;
  enum Stage { none, sync, get, identify, read_cmd, read_addr, read_data, erase_cmd,
               erased, write_cmd, write_addr, written };
  Stage stage = none;
  Digest hash;
  std::unique_ptr<uint8_t[],decltype(&std::free)> staged{nullptr,&std::free};
  const uint8_t *image_block(unsigned at) const {
    // Padded bytes are still hashed and checked on readback across all
    // 28 application pages, including pages that only need erasing.
    static constexpr auto blank=[] {
      std::array<uint8_t,256> block{};
      for (auto &v:block) v=0xff;
      return block;
    }();
    return at<length ? staged.get()+at : blank.data();
  }
  uint32_t since = 0;
  unsigned length = 0, page = 0, used = 0, need = 0;
  int owner = 0;
  bool extended = false, options = false;
  const char *error = nullptr;
  uint8_t rx[257]{};

  void cancel() {
    staged.reset(); target.clear(); state = ready; owner = 0; offset = 0;
  }
  template<class Bus>
  void send(Bus *bus, uint32_t now, Stage next, const uint8_t *p, unsigned n, unsigned want=1) {
    since=now; stage=next; used=0; need=want;
    bus->write_array(p,n);
  }
  template<class Bus> void command(Bus *bus,uint32_t now,Stage next,uint8_t op,unsigned want=1) {
    uint8_t msg[]={op,uint8_t(~op)};
    send(bus,now,next,msg,2,want);
  }
  template<class Bus> void address(Bus *bus,uint32_t now,Stage next,uint32_t addr) {
    uint8_t p[]={uint8_t(addr>>24),uint8_t(addr>>16),uint8_t(addr>>8),uint8_t(addr),0};
    for(unsigned i=0;i<4;i++) p[4]^=p[i];
    send(bus,now,next,p,5);
  }
  template<class Bus> void scan(Bus *bus,uint32_t now,State next) {
    state=next; options=true; offset=0;
    if (!hash.start()) return fail("hash_error");
    command(bus,now,read_cmd,0x11);
  }
  template<class Bus> void erase(Bus *bus,uint32_t now) {
    if (state!=writing || page>=28) return fail("bounds");
    command(bus,now,erase_cmd,extended ? 0x44 : 0x43);
  }
  template<class Bus> void advance(Bus *bus,uint32_t now) {
    // Program the vector block last, only after the other bytes verify.
    while (offset<(page+1)*1024) {
      if (page>=28 || offset<256 || offset>=limit || offset%256) return fail("bounds");
      if (offset<length) for (unsigned i=0;i<256;i++)
        if (staged[offset+i]!=0xff) return command(bus,now,write_cmd,0x31);
      offset+=256;
    }
    if (++page<28) return erase(bus,now);
    scan(bus,now,body);
  }
  template<class Bus> void block(Bus *bus,uint32_t now) {
    if (options) {
      for (unsigned i=0;i<16;++i) {
        const uint8_t expected=i==0 ? 0xaa : i==1 ? 0x55 : i%2 ? 0 : 0xff;
        if (rx[i+1]!=expected) return fail("options_mismatch");
      }
      options=false;
      return command(bus,now,read_cmd,0x11);
    }
    if (offset >= size || offset%256) return fail("bounds");
    if (offset < limit && (state==body || state==verifying)) {
      if (state==body && offset==0) {
        for (unsigned i=1;i<=256;++i) if (rx[i]!=0xff) return fail("vector_not_erased");
      } else if (std::memcmp(rx+1,image_block(offset),256)) return fail("verify_failed");
    }
    if (!hash.add(rx+1,256)) return fail("hash_error");
    offset+=256;
    if (offset==limit) {
      const auto digest=hash.hex();
      if (digest.empty() || !hash.start()) return fail("hash_error");
      if (state==checking) current=digest;
      if (state==rechecking && current!=digest) return fail("app_changed");
      if (state==verifying && target!=digest) return fail("verify_failed");
    }
    if (offset<size) return command(bus,now,read_cmd,0x11);
    const auto preserved=hash.hex();
    if (preserved.empty()) return fail("hash_error");
    if (state==checking) {
      tail=preserved; state=ready; stage=none; return;
    }
    if (preserved!=tail) return fail("preserved_area");
    if (state==rechecking) { state=prepared; stage=none; return; }
    if (state==body) {
      state=vector; offset=0;
      return command(bus,now,write_cmd,0x31);
    }
    current=target; staged.reset(); state=verified; stage=none;
  }
 public:
  template<class Bus> void poll(Bus *bus,uint32_t now) {
    if (state==idle || state==failed || state==verified || state==prepared) return;
    const int n=bus->available();
    if (n<0) return fail("uart");
    if (state==ready || state==uploading) {
      if (n) return fail("unexpected_rx");
      if (state==uploading && now-since>=60000) cancel();
      return;
    }
    if (now-since>=3000) return fail("timeout");
    if (!n) return;
    if (used+unsigned(n)>sizeof(rx) || !bus->read_array(rx+used,n)) return fail("uart");
    used+=n;
    if (rx[0]!=0x79) return fail(rx[0]==0x1f ? "nack" : "bad_ack");
    if (stage==get && used>=2) {
      if (rx[1]<4 || rx[1]>40) return fail("get");
      need=rx[1]+4;
    }
    if (used<need) return;
    if (used!=need) return fail("unexpected_rx");
    switch (stage) {
      case sync: return command(bus,now,get,0x00,2);
      case get: {
        if (rx[need-1]!=0x79) return fail("get");
        auto has=[&](uint8_t op){ return std::memchr(rx+3,op,need-4)!=nullptr; };
        extended=has(0x44);
        if (!has(2) || !has(0x11) || !has(0x31) || extended==has(0x43)) return fail("commands");
        return command(bus,now,identify,0x02,5);
      }
      case identify:
        if (rx[1]!=1 || rx[2]!=4 || rx[3]!=0x40 || rx[4]!=0x79) return fail("wrong_id");
        return scan(bus,now,checking);
      case read_cmd: return address(bus,now,read_addr,options ? 0x1ffff800 : base+offset);
      case read_addr: return command(bus,now,read_data,options ? 15 : 255,options ? 17 : 257);
      case read_data: return block(bus,now);
      case erase_cmd: {
        if (page>=28) return fail("bounds");
        uint8_t p[]={0,0,0,uint8_t(page),uint8_t(page)};
        return send(bus,now,erased,p+(extended ? 0 : 2),extended ? 5 : 3);
      }
      case erased:
        offset=page ? page*1024 : 256;
        return advance(bus,now);
      case write_cmd:
        if (offset>=length || offset%256 || (offset==0)!=(state==vector)) return fail("bounds");
        return address(bus,now,write_addr,base+offset);
      case write_addr: {
        uint8_t p[258];
        p[0]=p[257]=255;
        for(unsigned i=0;i<256;i++) p[257]^=(p[i+1]=staged[offset+i]);
        return send(bus,now,written,p,sizeof(p));
      }
      case written:
        if (state==vector) return scan(bus,now,verifying);
        offset+=256;
        return advance(bus,now);
      default: return fail("unexpected");
    }
  }
};
}  // namespace mastertronic::service
