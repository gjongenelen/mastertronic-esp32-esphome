#pragma once
#include "mastertronic_pi_panel.h"
#include <vector>

namespace mastertronic::priming {
// Tank intake / extra drain, RO intake / extra drain. All values in ms.
// Zero intake is unconfigured. Never guess a line length at first boot.
using Times=std::array<uint32_t,4>;
inline unsigned index(const std::string &line) { return line=="tank" ? 0 : line=="ro" ? 1 : 2; }
inline bool valid(unsigned intake,unsigned tail) {
  return intake>=100 && intake<=MT_MAX_MS && tail<=MT_MAX_MS-intake;
}
inline std::string summary(const Times &times) {
  return std::to_string(times[0])+","+std::to_string(times[1])+","+
         std::to_string(times[2])+","+std::to_string(times[3]);
}
inline bool save(Controller &m,Times &times,const std::string &line,int intake,int tail) {
  if (!m.idle() || m.armed || (m.inputs&MT_WET))
    return panel::error(m,"Disable motion before saving line times");
  const auto i=index(line);
  if (i>=2 || intake<0 || tail<0 || !valid(intake,tail))
    return panel::error(m,"Intake at least 0.1 s, total at most 60 s");
  times[2*i]=intake;
  times[2*i+1]=tail;
  m.last_result=line=="tank" ? "Tank prime saved" : "RO prime saved";
  return true;
}
inline bool phase(Phase &p,const Times &times,unsigned i,unsigned hz) {
  if (i>=2) return false;
  const auto intake=times[2*i],tail=times[2*i+1];
  if (!valid(intake,tail)) return false;
  p={};
  p.pump[i]={intake,1,0,i==MT_STEP ? hz : 0};
  p.pump[i==MT_STEP ? MT_C : MT_B]={intake+tail,1,0,0};
  MtFrame check{};
  return p.encode(check);
}
// Empty both supply hoses in one command. The extra waste run belongs
// only to forward priming. Neither drain is active in reverse.
inline bool empty_lines(Phase &p,const Times &times,unsigned hz) {
  p={};
  if (!valid(times[0],0) || !valid(times[2],0)) return false;
  p.pump[MT_STEP]={times[0],2,0,hz};
  p.pump[MT_A]={times[2],2,0,0};
  MtFrame check{};
  return p.encode(check);
}
// Manual prime and optional dose share one finite pump sequence. Both motor
// deadlines are in one MCU frame, independent of HA and Wi-Fi scheduling.
inline bool run(Controller &m,const Times &times,const std::string &line,float ml,
                const panel::Values &rates,unsigned hz,uint32_t now) {
  const auto i=index(line);
  Phase first;
  if (!phase(first,times,i,hz)) return panel::error(m,"Set prime times first");
  if (ml==0) return m.program(&first,1,now,true);
  if (!(ml>=0.1f && ml<=11)) return panel::error(m,"Use 0.1 to 11 mL after priming");
  const unsigned ul=unsigned(ml*1000.f+0.5f);
  const unsigned parts=Controller::volume_parts(i,1,ul,rates[i],hz);
  if (!parts) return panel::error(m,"Check dose and pump rate");
  std::vector<Phase> steps(parts+1);
  steps[0]=first;
  for (unsigned j=0;j<parts;++j) {
    const unsigned amount=ul/parts+(j<ul%parts);
    if (!Controller::volume_drive(steps[1+j].pump[i],i,1,amount/1000.f,rates[i],hz))
      return panel::error(m,"Check dose and pump rate");
  }
  return m.program(steps.data(),steps.size(),now,true);
}
}  // namespace mastertronic::priming
