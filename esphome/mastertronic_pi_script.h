#pragma once
#include "mastertronic_pi_panel.h"
#include "mastertronic_pi_vials.h"
#include "mastertronic_pi_prime.h"
#include <cstdlib>
#include <vector>

// The same parser is used on the ESP and in the native simulator. There is
// no eval, file access, raw UART, unbounded jump or permission to arm here.
namespace mastertronic::recipe {
// Stable order shared by the saved measurements and the ESPHome sensors.
enum class Parameter : unsigned { KH, Ca, Mg, NO3, PO4, Count };
inline constexpr unsigned parameter_count=unsigned(Parameter::Count);
inline Parameter parameter_id(const std::string &key) {
  constexpr const char *names[]={"kh","ca","mg","no3","po4"};
  for (unsigned i=0;i<parameter_count;i++) if (key==names[i]) return Parameter(i);
  return Parameter::Count;
}
enum class Op { X, Y, Tray, Syringe, Dispense, Pump, Mix, Wait, Read, Threshold, Until, Next, Result,
                Fraction, RequireAbove, Timer, Await,
                // Only a recorded draw can select the destination for a return.
                Return, Drain, ReturnRoute };
struct Step {
  Op op;
  unsigned line=0, a=0, b=0, c=0;
  float value=0;

  bool empties_at_rinse() const { return op==Op::Syringe && c==2 && a==0; }
  bool with_waste() const { return empties_at_rinse() && value!=0; }
};
struct Settings {
  References refs;
  Depths depths;
  panel::Values rates;
  unsigned hz;
  priming::Times times{};
};
struct Plan {
  std::string name,unit,error;
  Parameter parameter=Parameter::Count;
  std::vector<Step> code;
  std::vector<std::string> slots;
  std::array<unsigned,12> required{},mapped{};
  float pivot=0,gain=0,offset=0,low=0,high=0;
  unsigned axes=0;
  bool pumps=false,plunger=false;

  // Only the opening empty_at_rinse sequence may run before the lines
  // are full. Recognise its expansion so existing uploads work unchanged.
  unsigned startup_steps() const {
    unsigned i=0;
    while (i<code.size() && (code[i].op==Op::Y || code[i].op==Op::X)) ++i;
    if (i+1>=code.size() || !code[i].empties_at_rinse() || code[i].with_waste()) return 0;
    return code[i+1].op==Op::Y && !code[i+1].a ? i+2 : 0;
  }

  // Both routine titration and recovery use the same path. An absent draw
  // skips the vial visit. The next instruction always starts with Y raised.
  void append_return(unsigned line) {
    code.push_back({Op::Y,line,0});
    const auto branch=code.size();
    code.insert(code.end(),{
      {Op::ReturnRoute,line},{Op::X,line,1},{Op::Tray,line},
      {Op::Y,line,1,1},{Op::Return,line},{Op::Y,line,0}});
    code[branch].a=unsigned(code.size());
  }

  std::string requirements() const {
    std::string s;
    for (unsigned i=0;i<slots.size();i++) {
      char detail[40];
      std::snprintf(detail,sizeof(detail)," %s %.3f mL",slots[i].c_str(),double(required[i])/1000);
      s+=detail;
    }
    return s;
  }
  std::string bind(const Inventory &inv) {
    if (inv.pending) return "Check vial "+std::to_string(inv.pending)+" after interrupted draw";
    for (unsigned i=0;i<slots.size();++i) {
      mapped[i]=inv.find(slots[i]);
      if (!mapped[i]) return "Map "+slots[i]+" to a vial";
      if (inv.vials[mapped[i]-1].ul<required[i]) return "Not enough "+slots[i];
    }
    return "";
  }
};

inline bool decimal(const std::string &text,float lo,float hi,float &out) {
  if (text.empty() || text.size()>12) return false;
  size_t first=text[0]=='-' ? 1 : 0;
  size_t dot=text.find('.');
  if (first==text.size() || text.find_first_not_of("0123456789.",first)!=std::string::npos ||
      (dot!=std::string::npos && (dot==first || dot+1==text.size() ||
       text.find('.',dot+1)!=std::string::npos))) return false;
  out=std::strtof(text.c_str(),nullptr);
  return out>=lo && out<=hi;
}
inline bool integer(const std::string &text,unsigned lo,unsigned hi,unsigned &v) {
  if (text.empty() || text.size()>7 || text.find_first_not_of("0123456789")!=std::string::npos) return false;
  v=unsigned(std::strtoul(text.c_str(),nullptr,10));
  return v>=lo && v<=hi;
}
inline bool volume(const std::string &text,unsigned lo,unsigned hi,unsigned &ul) {
  float ml;
  auto dot=text.find('.');
  if ((dot!=std::string::npos && text.size()-dot>4) || !decimal(text,0,100,ml)) return false;
  ul=unsigned(ml*1000.f+0.5f);
  return ul>=lo && ul<=hi;
}

class Compiler {
  using Words=std::vector<std::string>;
  struct Line { unsigned number; Words words; };
  struct Block { std::string name; Words params; std::vector<Line> lines; };
  std::vector<Block> blocks;
  Words registers;
  // Only direct optical readings can be paired for absorbance.
  std::array<unsigned,17> color{};
  Plan &plan;
  const Settings &cfg;
  unsigned line=0,station=0,slot=0,loop=0,loop_count=0,position=0,timer=0;
  bool home=false,down=false,started=false,defining=false,has_result=false,loop_read=false;
  bool legacy_prime=false;
  bool error(const std::string &msg) {
    plan.error="Line "+std::to_string(line)+" - "+msg;
    return false;
  }
  static unsigned find(const Words &names,const std::string &name) {
    for (unsigned i=0;i<names.size();++i) if (name==names[i]) return i+1;
    return 0;
  }
  unsigned variable(const std::string &name) {
    if (!reagent_id(name) || name=="remaining") return 0;
    unsigned i=find(registers,name);
    if (i) return i;
    if (registers.size()>=16) return 0;
    registers.push_back(name);
    return registers.size();
  }
  bool emit(Op op,unsigned a=0,unsigned b=0,unsigned c=0,float value=0) {
    if (plan.code.size()>=256) return error("Too many expanded steps");
    plan.code.push_back({op,line,a,b,c,value});
    return true;
  }
  bool pump(const Words &w) {
    unsigned ch=channel(w[1]),ul;
    const bool reverse=w.size()==4;
    if (ch>MT_C || !volume(w[2],100,60000,ul) ||
        (reverse && (w[3]!="reverse" || ch>MT_A))) return error("Invalid pump, mL or direction");
    const unsigned dir=reverse ? 2 : 1;
    const unsigned n=Controller::volume_parts(ch,dir,ul,cfg.rates[ch],cfg.hz);
    if (!n) return error("Check pump rate or frequency");
    plan.pumps=true;
    for (unsigned i=0;i<n;++i)
      if (!emit(Op::Pump,ch,dir,ul/n+(i<ul%n))) return false;
    return true;
  }
  bool command(const Words &w,unsigned depth=0) {
    const auto &op=w[0];
    const unsigned n=w.size();
    unsigned a=0,b=0,c=0;
    if (loop && op!="read" && op!="mix" && op!="wait" && op!="dispense" && op!="end")
      return error("Only dispense, mix, wait and read inside until");
    if (op=="require" && n==3) {
      if ((w[2]!="down" && w[2]!="home") || station==0 ||
          station!=find({"vial","rinse","chamber"},w[1]) || (w[2]=="down" ? !down : !home))
        return error("Check X and Y before calling block");
      return true;
    }
    if (op=="call" && n>=2) {
      if (depth>=2) return error("Block nesting limit");
      unsigned times=1;
      if (n>=3 && !integer(w[2],1,12,times)) return error("Invalid repeat count");
      for (const auto &block:blocks) if (block.name==w[1]) {
        if (block.params.size()!=(n>3 ? n-3 : 0)) return error("Check block arguments");
        unsigned caller=line;
        for (unsigned i=0;i<times;++i) for (auto &row:block.lines) {
          line=row.number;
          auto args=row.words;
          for (size_t j=1;j<args.size();++j) if (args[j][0]=='$') {
            unsigned param=find(block.params,args[j].substr(1));
            if (!param) return error("Unknown block parameter");
            args[j]=w[param+2];
          }
          if (!command(args,depth+1)) return false;
        }
        line=caller;
        return true;
      }
      return error("Unknown block");
    }
    if (op=="prime" && n==2) {
      // Older uploads can contain several prime directives. The runner
      // owns both lines now, so none of these emit a pump instruction.
      if (priming::index(w[1])>=2) return error("Unknown supply line");
      legacy_prime=true;
      return true;
    }
    if (op=="pump" && (n==3 || n==4)) return pump(w);
    if (op=="wait" && n==2 && integer(w[1],1,600000,a)) return emit(Op::Wait,a);
    if (op=="timer" && n==2) {
      if (timer || !integer(w[1],1,1800000,timer)) return error("Invalid or overlapping timer");
      return emit(Op::Timer);
    }
    if (op=="await" && n==1) {
      if (!timer) return error("Start a timer before await");
      a=timer; timer=0;
      return emit(Op::Await,a);
    }
    if (op=="mix" && n==3 && integer(w[1],1,33,a) && integer(w[2],1,30000,b))
      return emit(Op::Mix,a,b);
    if (op=="y" && (n==2 || n==4)) {
      if (w[1]=="home" && n==2) { home=true; down=false; return emit(Op::Y,0); }
      if (w[1]!="down" || !home || !station || (station==1 && !slot))
        return error("Y down needs Home, station and matching vial");
      if (n==4 && (station!=1 || w[2]!="shorter" || !integer(w[3],1,MT_DEPTH_UNKNOWN-1,c)))
        return error("Use a positive depth reduction at Vial");
      plan.axes|=MT_BIT(station);
      home=false; down=true;
      return emit(Op::Y,1,station,c);
    }
    if (op=="x" && n==2) {
      if (!home) return error("Raise Y before X");
      station=find({"vial","rinse","chamber"},w[1]);
      return station ? emit(Op::X,station) : error("Invalid X station");
    }
    if (op=="tray" && n==2) {
      if (!home) return error("Raise Y before carousel");
      slot=find(plan.slots,w[1]);
      return slot ? emit(Op::Tray,slot-1) : error("Undeclared reagent");
    }
    if (op=="syringe" && (n==2 || (n==3 && w[2]=="drain")) && volume(w[1],0,800,a)) {
      if (!down) return error("Lower Y at a station first");
      if (n==3 && (station!=2 || a)) return error("Drain only while emptying at Rinse");
      if (n==3) plan.pumps=true;
      plan.plunger=true;
      if (station==1) {
        if (position || !a) return error("Draw into an empty syringe at a vial");
        plan.required[slot-1]+=a;
        if (plan.required[slot-1]>20000) return error("Vial capacity exceeded");
      }
      position=a;
      return emit(Op::Syringe,a,station==1 ? slot : 0,station,n==3 ? 1.f : 0.f);
    }
    if (op=="return_remaining" && n==1) {
      if (!down || station!=3 || !has_result || !slot)
        return error("Return after a result at Chamber");
      plan.append_return(line);
      position=station=slot=0;
      home=true; down=false;
      return plan.code.size()<=256 || error("Too many expanded steps");
    }
    if (op=="dispense" && n==2 && volume(w[1],1,800,a)) {
      const auto total=a*(loop ? loop_count : 1);
      if (!down || station!=3 || total>position) return error("Check dispense volume and chamber");
      position-=total;
      return emit(Op::Dispense,a);
    }
    if (op=="read" && n==4) {
      b=find({"red","green","blue"},w[2]);
      if (!b || !integer(w[3],700,29000,c) || !(a=variable(w[1]))) return error("Invalid optical read");
      color[a]=b;
      if (loop && a==plan.code[loop-1].a) loop_read=true;
      return emit(Op::Read,a,b,c);
    }
    if (op=="require_above" && n==3) {
      a=find(registers,w[1]);
      if (!color[a] || !integer(w[2],1,65534,b)) return error("Invalid reference minimum");
      return emit(Op::RequireAbove,a,b);
    }
    if (op=="fraction" && n==4) {
      float factor;
      b=find(registers,w[2]);
      if (!color[b] || !decimal(w[3],0.001f,0.999f,factor) || !(a=variable(w[1])) || a==b)
        return error("Invalid light fraction");
      color[a]=0;
      return emit(Op::Fraction,a,b,0,factor);
    }
    if (op=="threshold" && n==5) {
      float fraction;
      b=find(registers,w[2]); c=find(registers,w[3]);
      if (!b || !c || b==c || !decimal(w[4],0.001f,0.999f,fraction) || !(a=variable(w[1])))
        return error("Invalid absorbance threshold");
      color[a]=0;
      return emit(Op::Threshold,a,b,c,fraction);
    }
    if (op=="until" && n==5) {
      a=find(registers,w[1]); b=find(registers,w[3]);
      if (!a || !b || a==b || (w[2]!="above" && w[2]!="below") || !integer(w[4],1,100,loop_count))
        return error("Invalid endpoint or limit");
      loop=plan.code.size()+1; loop_read=false;
      return emit(Op::Until,a,b,loop_count,w[2]=="above" ? 1.f : -1.f);
    }
    if (op=="end" && n==1 && loop) {
      if (!loop_read) return error("Endpoint needs a fresh reading each cycle");
      unsigned start=loop-1;
      loop=0;
      return emit(Op::Next,start);
    }
    if (op=="result" && (n==8 || n==9 || n==10) && !has_result) {
      const unsigned first=n==8 ? 1 : 2;
      const auto &unit=w[first];
      // Older KH scripts only name the unit. Never guess which ion a
      // generic mg/L result belongs to.
      if (n>=9) {
        plan.parameter=parameter_id(w[1]);
        if (plan.parameter==Parameter::Count) return error("Unknown result parameter");
        if (unit!=(plan.parameter==Parameter::KH ? "dKH" : "mg/L"))
          return error("Unit does not match parameter");
      } else if (unit=="dKH") plan.parameter=Parameter::KH;
      if (unit.empty() || unit.size()>12 || unit.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/%._-")!=std::string::npos)
        return error("Invalid result unit");
      if (n==10) {
        // result <parameter> mg/L absorbance <blank> <final> <intercept> <slope> <min> <max>
        a=find(registers,w[4]); b=find(registers,w[5]);
        if (w[3]!="absorbance" || !color[a] || color[a]!=color[b] || a==b)
          return error("Use two distinct readings of the same color");
        if (!decimal(w[6],-10,10,plan.pivot) || !decimal(w[7],0.000001f,100000,plan.gain) ||
            !decimal(w[8],0,100000,plan.low) || !decimal(w[9],0,100000,plan.high) || plan.low>=plan.high)
          return error("Invalid absorbance scale or range");
        has_result=true; plan.unit=unit;
        return emit(Op::Result,a,b);
      }
      if (w[first+1]=="remaining") {
        if (!plan.plunger) return error("Syringe has no known position");
      } else if (!(a=find(registers,w[first+1]))) return error("Unknown result input");
      float *params[]={&plan.pivot,&plan.gain,&plan.offset,&plan.low,&plan.high};
      for (unsigned i=0;i<5;i++)
        if (!decimal(w[i+first+2],-100000,100000,*params[i])) return error("Invalid result parameter");
      if (!plan.gain || plan.low>=plan.high) return error("Invalid result scale or range");
      plan.unit=unit; has_result=true;
      return emit(Op::Result,a);
    }
    return error("Unknown instruction or invalid arguments");
  }
  bool parse_line(const Words &w) {
    if (started) return command(w);
    if (defining) {
      if (w[0]=="end" && w.size()==1) {
        if (blocks.back().lines.empty()) return error("Empty block");
        defining=false;
        return true;
      }
      if (w[0]=="block" || w[0]=="until" || w[0]=="begin")
        return error("Nested blocks are not supported");
      blocks.back().lines.push_back({line,w});
      return true;
    }
    if (plan.name.empty()) {
      if (w.size()<2 || w[0]!="recipe") return error("Expected recipe name");
      for (size_t i=1;i<w.size();++i) {
        if (i>1) plan.name+=" ";
        plan.name+=w[i];
      }
      if (plan.name.size()>32) return error("Recipe name too long");
      return true;
    }
    if (w.size()==1 && w[0]=="begin") { started=true; return true; }
    if (w.size()<2 || (w.size()!=2 && w[0]!="block")) {
      return error("Expected slot, block or begin");
    }
    if (!identifier(w[1],w[0]=="slot" ? 12 : 32)) return error("Use a lowercase identifier");
    if (w[0]=="slot" && plan.slots.size()<12 && !find(plan.slots,w[1])) {
      plan.slots.push_back(w[1]); return true;
    }
    if (w[0]=="block" && blocks.size()<16) {
      for (auto &block:blocks) if (block.name==w[1]) return error("Duplicate block");
      blocks.push_back({w[1],{},{}});
      auto &params=blocks.back().params;
      for (unsigned i=2;i<w.size();++i) {
        if (!reagent_id(w[i]) || find(params,w[i]) || params.size()>=7) return error("Invalid block parameter");
        params.push_back(w[i]);
      }
      defining=true; return true;
    }
    return error("Unknown or duplicate declaration");
  }
 public:
  Compiler(Plan &p,const Settings &s):plan(p),cfg(s) {}
  bool parse(const std::string &text) {
    plan={};
    if (text.empty() || text.size()>6144 || text.find('\0')!=std::string::npos)
      return error("Use a script of 1-6144 bytes");
    size_t from=0;
    while (from<text.size()) {
      ++line;
      auto to=text.find('\n',from);
      std::string row=text.substr(from,to-from);
      if (row.size()>180 || line>320) return error("Script too long");
      if (auto comment=row.find('#'); comment!=std::string::npos) row.resize(comment);
      Words w;
      size_t start=0;
      while ((start=row.find_first_not_of(" \t\r",start))!=std::string::npos) {
        auto end=row.find_first_of(" \t\r",start);
        w.push_back(row.substr(start,end-start));
        if (w.size()>10) return error("Too many arguments");
        if (end==std::string::npos) break;
        start=end;
      }
      if (!w.empty() && !parse_line(w)) return false;
      if (to==std::string::npos) break;
      from=to+1;
    }
    if (!started || defining || loop || timer || (plan.code.empty() && !legacy_prime))
      return error("Incomplete recipe");
    if (down) return error("End with Y home");
    return true;
  }
};
}  // namespace mastertronic::recipe
