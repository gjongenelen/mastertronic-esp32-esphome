#include "../esphome/mastertronic_pi_library.h"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace mastertronic;
using namespace mastertronic::recipe;

static std::string files(const std::string &id,const std::string &text,bool shared=false) {
  JsonDocument data;
  auto row=data.add<JsonObject>();
  row["id"]=id; row["source"]=text;
  if (shared) {
    auto lib=data.add<JsonObject>();
    lib["id"]="extra"; lib["source"]="block pause\nwait 200\nend\n";
  }
  std::string json;
  serializeJson(data,json);
  return json;
}

int main() {
  Controller m;
  m.online=true;
  Settings cfg{{95,3710,790},{1617,1628,900},{7700,668,953,935},8000,{10000,5000,10000,5000}};
  RecipeStorage disk;
  RecipeLibrary catalog(disk);
  assert(catalog.setup(cfg));
  JsonDocument response;
  auto call=[&](std::string op,std::string id="",std::string rev="",std::string input="") {
    response.clear();
    const bool was_busy=m.recipe_busy;
    auto err=catalog.manage(m,cfg,op,id,rev,input,response.to<JsonObject>());
    assert(!m.mask && m.recipe_busy==was_busy);
    return err;
  };
  const std::string kh="salifert-kh";
  assert(call("list").empty());
  const auto builtins=response["recipes"].size();
  const char *ids[]={"salifert-kh","api-ca","api-no3-marine","red-sea-mg","red-sea-po4"};
  const char *last_slots[]={"kh_reagent","ca_api_2","no3_api_2","mg_rs_c","po4_rs_b"};
  // Additional .mt files can change the order after KH.
  auto entry=[&](const char *id) {
    for (auto info:response["recipes"].as<JsonArray>())
      if (info["id"]==id) return info.as<JsonObject>();
    return JsonObject{};
  };
  for (size_t i=0;i<std::size(ids);++i) {
    auto info=entry(ids[i]);
    assert(info && info["builtin"]==true && info["uploaded"]==false);
    assert(info["slots"][i==3 ? 2 : 1]==last_slots[i]);
  }
  auto row=response["recipes"][0];
  assert(row["id"]==kh && row["title"]=="Salifert KH" && row["slots"][1]=="kh_reagent");
  std::string stock=row["revision"].as<std::string>();
  assert(call("read",kh,stock).empty());
  auto original=response["script"].as<std::string>();
  assert(original.find("prime ")==std::string::npos && original.find("block empty_at_rinse")!=std::string::npos);
  for (size_t i=1;i<std::size(ids);++i) {
    assert(call("list").empty());
    auto revision=entry(ids[i])["revision"].as<std::string>();
    assert(call("read",ids[i],revision).empty());
    const auto expanded=response["script"].as<std::string>();
    assert(expanded.find("prime ")==std::string::npos);
    assert(expanded.find("block rinse_needle")!=std::string::npos && expanded.find("include ")==std::string::npos);
    std::ifstream src(std::string("recipes/")+ids[i]+".mt");
    const std::string script{std::istreambuf_iterator<char>(src),{}};
    // Override and restore without uploading any of the shared libraries.
    auto update=files(ids[i],script+"\n# bench override\n");
    assert(call("inspect","","",update).empty() && response["previous"]==revision);
    const auto next=response["candidate"]["revision"].as<std::string>();
    assert(call("save",ids[i],revision,update).empty());
    assert(call("read",ids[i],next).empty() && response["script"].as<std::string>().find("bench override")!=std::string::npos);
    assert(call("remove",ids[i],next).empty());
    assert(call("read",ids[i],revision).empty() && response["script"]==expanded);
  }
  const std::string text="recipe My test\ninclude common\ninclude extra\nbegin\ncall pause\n";
  auto upload=files("my-test",text,true);
  assert(call("inspect","","",upload).empty());
  assert(response["previous"]=="new" && response["candidate"]["id"]=="my-test");
  const auto tag=response["candidate"]["revision"].as<std::string>();
  assert(call("read","my-test",tag)!="");
  assert(call("save","my-test","new",upload).empty());
  assert(response["recipes"].size()==builtins+1);
  assert(call("save","my-test","new",upload)!="");
  assert(call("read","my-test",tag).empty());
  auto saved=response["script"].as<std::string>();
  assert(saved.find("block pause")!=std::string::npos && saved.find("include ")==std::string::npos);
  assert(disk.records[0].find("include common\n")!=std::string::npos);
  assert(disk.records[0].find("block pause")!=std::string::npos);
  assert(disk.records[0].find("block rinse_needle")==std::string::npos);
  assert(saved.find("block rinse_needle")!=std::string::npos);
  for (bool legacy:{false,true}) {
    RecipeStorage restored=disk;
    if (legacy) restored.records[0]="my-test\n"+saved;
    RecipeLibrary loaded(restored);
    JsonDocument read;
    assert(loaded.setup(cfg));
    assert(loaded.manage(m,cfg,"read","my-test",tag,"",read.to<JsonObject>()).empty());
    assert(read["script"]==saved);
    assert(loaded.manage(m,cfg,"save","my-test",tag,upload,read.to<JsonObject>()).empty());
    assert(restored.records[0]==disk.records[0]);
  }
  for (auto bad:{files("../my-test",text),files("my-test",text),files("my-test","recipe Bad\nbegin\nwait 0"),
                 files("my-test","recipe Bad\nbegin\nx vial\n"),files("my-test","recipe Bad\nbegin\nwait 5",true),
                 files("common","recipe Common\nbegin\nwait 10"),files("my-test",std::string(6145,'!')),
                 upload+"[]",std::string("[]"),std::string("{")})
    assert(!call("save","my-test",tag,bad).empty());
  auto updated=files("my-test","recipe Changed\nbegin\nwait 1234");
  disk.fail=true;
  assert(!call("save","my-test",tag,updated).empty());
  disk.fail=false;
  assert(call("read","my-test",tag).empty() && response["script"]==saved);
  m.armed=true;
  assert(!call("remove","my-test",tag).empty());
  assert(!call("save","my-test",tag,updated).empty());
  m.armed=false;
  assert(call("save","my-test",tag,updated).empty());
  std::string rev=response["recipes"][builtins]["revision"].as<std::string>();
  assert(tag!=rev && !call("remove","my-test",tag).empty());
  assert(call("save",kh,stock,files(kh,"recipe Custom KH\nbegin\nwait 100")).empty());
  std::string override_tag=response["recipes"][0]["revision"].as<std::string>();
  RecipeLibrary reboot(disk);
  assert(reboot.setup(cfg));
  assert(reboot.manage(m,cfg,"list","","","",response.to<JsonObject>()).empty());
  assert(response["recipes"][0]["revision"]==override_tag && response["recipes"][0]["builtin"]==true);
  assert(response["recipes"][builtins]["title"]=="Changed");
  assert(!reboot.request(m,vial_store,cfg,"run","my-test",tag,true,0));
  assert(!reboot.request(m,vial_store,cfg,"run","my-test",rev,true,0));
  assert(reboot.request(m,vial_store,cfg,"check","my-test",rev,false,0));
  assert(!m.recipe_busy && !m.armed);
  assert(!reboot.schedule(m,vial_store,cfg,"unknown",0));
  assert(!reboot.schedule(m,vial_store,cfg,"red-sea-mg",0)); // No stock.
  m.inputs=MT_WET;
  assert(!reboot.schedule(m,vial_store,cfg,"my-test",0));
  m.inputs=0;
  assert(m.idle() && !m.armed);
  assert(reboot.schedule(m,vial_store,cfg,"my-test",0));
  assert(runner.running && m.recipe_busy && !m.armed && runner.status=="Changed - Enabling motion");
  assert(!reboot.schedule(m,vial_store,cfg,"stir",10));
  assert(!reboot.schedule(m,vial_store,cfg,"my-test",10));
  assert(runner.status=="Changed - Enabling motion");
  m.disarm();
  runner.poll(m,vial_store,15);
  assert(!runner.running && !m.recipe_busy);
  m=Controller{};
  m.online=true;
  m.armed=true;
  assert(reboot.request(m,vial_store,cfg,"run","my-test",rev,true,100));
  assert(m.recipe_busy && runner.running);
  assert(!call("remove","my-test",rev).empty());
  runner.poll(m,vial_store,100);
  assert(runner.running && m.recipe_busy && runner.status=="Changed - Draining B+C (10 mL each)");
  // No UART reply. The uploaded wait must not run ahead of startup.
  runner.poll(m,vial_store,1340);
  assert(runner.running && runner.status=="Changed - Draining B+C (10 mL each)");
  m.disarm();
  runner.poll(m,vial_store,1350);
  assert(!runner.running && !m.recipe_busy);
  m=Controller{};
  m.online=true;
  assert(call("remove",kh,override_tag).empty());
  assert(call("read",kh,stock).empty() && response["script"]==original);
  for (unsigned i=1;i<RecipeStorage::capacity;++i) {
    auto id="t"+std::to_string(i);
    assert(call("save",id,"new",files(id,"recipe Demo\nbegin\nwait 5")).empty());
  }
  assert(!call("save","overflow","new",files("overflow","recipe Full\nbegin\nwait 1")).empty());
  assert(call("remove","my-test",rev).empty());
  assert(call("save","overflow","new",files("overflow","recipe Full\nbegin\nwait 1")).empty());
  assert(!call("remove",kh,stock).empty());
  assert(!call("read","my-test",rev).empty());
  m.armed=true;
  assert(reboot.request(m,vial_store,cfg,"run","my-test",rev,true,0)==false);
  assert(!runner.running);
  std::cout<<"Recipe library passed: includes, validation, NVS model, reboot, overwrite, stale clients, rollback and capacity\n";
}
