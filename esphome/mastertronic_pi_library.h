#pragma once
#include "mastertronic_pi_recipe.h"
#include <algorithm>
#include "mastertronic_pi_program.h"
#include "mastertronic_pi_builtin.h"
#ifdef ESP_PLATFORM
#include "nvs.h"
#endif

namespace mastertronic::recipe {

// One NVS record per recipe. Custom libraries are embedded. Firmware blocks
// remain linked so the same rinse is used after a firmware update.
struct RecipeStorage {
  static constexpr unsigned capacity=8;
#ifdef ESP_PLATFORM
  nvs_handle_t handle{};
  bool open() { return nvs_open("mt_recipes",NVS_READWRITE,&handle)==ESP_OK; }
  bool read(unsigned i,std::string &out) {
    auto key="recipe"+std::to_string(i);
    size_t size=0;
    auto err=nvs_get_blob(handle,key.c_str(),nullptr,&size);
    out.clear();
    if (err==ESP_ERR_NVS_NOT_FOUND) return true;
    if (err!=ESP_OK || !size || size>6144+49) return false;
    out.resize(size);
    return nvs_get_blob(handle,key.c_str(),out.data(),&size)==ESP_OK && size==out.size();
  }
  bool write(unsigned i,const std::string &record) {
    auto key="recipe"+std::to_string(i);
    auto err=record.empty() ? nvs_erase_key(handle,key.c_str()) :
                              nvs_set_blob(handle,key.c_str(),record.data(),record.size());
    if (err!=ESP_OK || nvs_commit(handle)!=ESP_OK) return false;
    std::string saved;
    return read(i,saved) && saved==record;
  }
#else
  std::array<std::string,capacity> records{};
  bool fail=false;
  bool open() { return true; }
  bool read(unsigned i,std::string &out) { out=records.at(i); return true; }
  bool write(unsigned i,const std::string &record) {
    if (fail) return false;
    records.at(i)=record;
    return true;
  }
#endif
};

struct RecipeInfo {
  std::string id,title,revision,startup;
  std::vector<std::string> slots;
  int storage=-1;
  bool builtin=false;
  void describe(JsonObject obj) const {
    obj["id"]=id; obj["title"]=title; obj["revision"]=revision;
    obj["startup"]=startup; obj["uploaded"]=storage>=0; obj["builtin"]=builtin;
    auto keys=obj["slots"].to<JsonArray>();
    for (const auto &s:slots) keys.add(s);
  }
};

class RecipeLibrary {
  using Files=std::vector<std::pair<std::string,std::string>>;
  RecipeStorage &store;
  std::vector<RecipeInfo> menu;
  bool healthy=false;

  static bool valid_id(const std::string &id) {
    return !id.empty() && id.size()<=48 && id[0]>='a' && id[0]<='z' &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789-")==std::string::npos;
  }
  static std::string trim(const std::string &s) {
    auto a=s.find_first_not_of(" \t\r\n");
    return a==std::string::npos ? std::string() : s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);
  }
  static std::string line(const std::string &row) {
    return trim(row.substr(0,row.find('#')));
  }
  static bool starts(const std::string &s,const char *op) {
    auto n=std::strlen(op);
    return s.compare(0,n,op)==0 && (s.size()==n || s[n]==' ' || s[n]=='\t');
  }
  static bool main_file(const std::string &source) {
    for (size_t pos=0;pos<source.size();) {
      auto end=source.find('\n',pos);
      auto row=line(source.substr(pos,end-pos));
      if (!row.empty()) return starts(row,"recipe");
      if (end==std::string::npos) break;
      pos=end+1;
    }
    return false;
  }
  static const char *built_in(const std::string &id) {
    for (auto &file:builtin_files) if (file.id==id) return file.source;
    return nullptr;
  }
  // A change tag prevents an open dashboard from running a different revision.
  static std::string tag(const std::string &s,bool uploaded) {
    uint64_t value=14695981039346656037ULL;
    for (unsigned char c:s) value=(value^c)*1099511628211ULL;
    return std::string(uploaded?"u":"b")+std::to_string(value);
  }
  static std::string expand(const std::string &source,const Files &files,std::string &out,
                            bool keep_builtin=false) {
    out.clear();
    std::vector<std::string> used;
    for (size_t pos=0;pos<source.size();) {
      auto end=source.find('\n',pos);
      auto row=source.substr(pos,end-pos);
      auto cmd=line(row);
      if (starts(cmd,"include")) {
        auto id=trim(cmd.substr(7));
        if (!valid_id(id)) return "Invalid include";
        std::string lib;
        for (auto &f:files) if (f.first==id) { lib=f.second; used.push_back(id); }
        auto original=built_in(id);
        if (lib.empty()) {
          if (!original) return "Missing library "+id+".mt";
          lib=original;
        }
        // Libraries may declare blocks only. Never splice in a second program.
        bool block=false;
        for (size_t at=0;at<lib.size();) {
          auto to=lib.find('\n',at);
          auto instruction=line(lib.substr(at,to-at));
          if (!instruction.empty()) {
            if (!block && !starts(instruction,"block")) return "Expected blocks in "+id+".mt";
            block=instruction!="end";
          }
          if (to==std::string::npos) break;
          at=to+1;
        }
        if (block) return "Unclosed block in "+id+".mt";
        row=keep_builtin && original && lib==original ? "include "+id : trim(lib);
      }
      out+=row;
      if (end!=std::string::npos) out+='\n';
      if (out.size()>6144) return "Expanded recipe exceeds 6144 bytes";
      if (end==std::string::npos) break;
      pos=end+1;
    }
    for (auto &f:files)
      if (std::find(used.begin(),used.end(),f.first)==used.end()) return "Unused library "+f.first+".mt";
    return "";
  }
  RecipeInfo *find(const std::string &id) {
    for (auto &entry:menu) if (entry.id==id) return &entry;
    return nullptr;
  }
  static std::string validate(RecipeInfo &info,const std::string &script,const Settings &cfg) {
    Plan p;
    if (!Compiler(p,cfg).parse(script)) return p.error;
    info.title=p.name; info.slots=p.slots;
    info.revision=tag(script,info.storage>=0);
    for (size_t pos=0;pos<script.size();) {
      auto end=script.find('\n',pos);
      auto row=trim(script.substr(pos,end-pos));
      if (row=="begin") break;
      if (row.compare(0,10,"# Startup:")==0) { info.startup=trim(row.substr(10)); break; }
      if (end==std::string::npos) break;
      pos=end+1;
    }
    return "";
  }
  // The card transports unmodified files. Only the controller interprets them.
  static std::string decode(const std::string &input,RecipeInfo &info,std::string &script) {
    if (input.empty() || input.size()>14336) return "Invalid upload size";
    JsonDocument doc;
    ProgramInput reader{input};
    if (deserializeJson(doc,reader,DeserializationOption::NestingLimit(2)) ||
        input.find_first_not_of(" \t\r\n",reader.pos)!=std::string::npos ||
        !doc.is<JsonArray>() || !doc.size() || doc.size()>9) return "Select a recipe and its libraries";
    Files files;
    std::string source;
    for (JsonObjectConst item:doc.as<JsonArrayConst>()) {
      if (!item["id"].is<const char *>() || !item["source"].is<const char *>()) return "Invalid file";
      auto id=item["id"].as<std::string>(), text=item["source"].as<std::string>();
      if (!valid_id(id) || text.empty() || text.size()>6144 || text.find('\0')!=std::string::npos)
        return "Use lowercase .mt names and 1-6144 bytes per file";
      if (id==info.id) return "Duplicate filename";
      for (auto &f:files) if (id==f.first) return "Duplicate filename";
      if (main_file(text)) {
        if (!source.empty()) return "Upload one recipe at a time";
        info.id=id; source=std::move(text);
      } else files.emplace_back(id,std::move(text));
    }
    if (source.empty()) return "Select a file starting with recipe";
    auto original=built_in(info.id);
    if (original && !main_file(original)) return "Reserved library name";
    return expand(source,files,script,true);
  }
  std::string load(const RecipeInfo &entry,std::string &script) const {
    if (entry.storage<0) {
      auto original=built_in(entry.id);
      if (!original || !expand(original,{},script).empty()) return "Cannot read built-in recipe";
    } else {
      std::string record;
      if (!store.read(entry.storage,record) || record.compare(0,entry.id.size()+1,entry.id+"\n")!=0)
        return "Cannot read saved recipe";
      auto err=expand(record.substr(entry.id.size()+1),{},script);
      if (!err.empty()) return err;
    }
    return tag(script,entry.storage>=0)==entry.revision ? "" : "Saved recipe changed";
  }
  void list(JsonObject root) const {
    auto items=root["recipes"].to<JsonArray>();
    for (const auto &entry:menu) entry.describe(items.add<JsonObject>());
    root["capacity"]=RecipeStorage::capacity;
  }
 public:
  explicit RecipeLibrary(RecipeStorage &s):store(s) {}
  bool setup(const Settings &cfg) {
    healthy=false; menu.clear();
    if (!store.open()) return false;
    for (auto &file:builtin_files) {
      if (!main_file(file.source)) continue;
      RecipeInfo info;
      info.id=file.id; info.builtin=true;
      std::string script;
      if (!expand(file.source,{},script).empty() || !validate(info,script,cfg).empty()) return false;
      menu.push_back(std::move(info));
    }
    for (unsigned i=0;i<RecipeStorage::capacity;i++) {
      std::string record;
      if (!store.read(i,record)) return false;
      if (record.empty()) continue;
      auto pos=record.find('\n');
      RecipeInfo info;
      info.id=record.substr(0,pos);
      if (!valid_id(info.id) || pos==std::string::npos) return false;
      auto old=find(info.id);
      if (old && old->storage>=0) return false;
      info.storage=i; info.builtin=old!=nullptr;
      std::string script;
      if (!expand(record.substr(pos+1),{},script).empty() || !validate(info,script,cfg).empty()) return false;
      if (old) *old=std::move(info);
      else menu.push_back(std::move(info));
    }
    return healthy=true;
  }
  std::string manage(Controller &m,const Settings &cfg,const std::string &op,
                     const std::string &id,const std::string &revision,const std::string &files,
                     JsonObject root) {
    if (!healthy) return "Recipe storage unavailable";
    if (op=="list") { list(root); return ""; }
    auto prev=find(id);
    std::string script;
    if (op=="read") {
      if (!prev || prev->revision!=revision) return "Recipe changed. Refresh first.";
      auto err=load(*prev,script);
      if (err.empty()) root["script"]=script;
      return err;
    }
    if (!m.idle() || m.armed || runner.running) return "Disable motion and wait until idle";
    if (op=="remove") {
      if (!prev || prev->revision!=revision || prev->storage<0) return "Refresh the saved recipe";
      RecipeInfo fallback;
      if (prev->builtin) {
        fallback.id=id; fallback.builtin=true;
        if (!expand(built_in(id),{},script).empty() || !validate(fallback,script,cfg).empty())
          return "Cannot restore built-in recipe";
      }
      if (!store.write(prev->storage,"")) return "Could not remove recipe";
      if (prev->builtin) *prev=std::move(fallback);
      else menu.erase(menu.begin()+(prev-menu.data()));
      list(root); return "";
    }
    if (op!="inspect" && op!="save") return "Unknown library operation";
    RecipeInfo info;
    std::string stored;
    auto err=decode(files,info,stored);
    if (!err.empty()) return err;
    err=expand(stored,{},script);
    if (!err.empty()) return err;
    prev=find(info.id);
    info.builtin=prev && prev->builtin;
    info.storage=prev ? prev->storage : -1;
    if (info.storage<0) {
      bool used[RecipeStorage::capacity]{};
      for (const auto &entry:menu) if (entry.storage>=0) used[entry.storage]=true;
      for (unsigned i=0;i<RecipeStorage::capacity;i++)
        if (!used[i]) { info.storage=i; break; }
    }
    if (info.storage<0) return "Remove an uploaded recipe to free space";
    err=validate(info,script,cfg);
    if (!err.empty()) return err;
    if (op=="inspect") {
      info.describe(root["candidate"].to<JsonObject>());
      root["previous"]=prev ? prev->revision : "new";
      root["script"]=script;
      return "";
    }
    if (info.id!=id || (prev ? prev->revision!=revision : revision!="new"))
      return "Recipe changed. Refresh first.";
    std::string record;
    if (!store.read(info.storage,record)) return "Could not read recipe";
    if (record!=id+"\n"+stored) {
      if (!store.write(info.storage,id+"\n"+stored)) return "Could not save recipe";
      if (prev) *prev=std::move(info);
      else menu.push_back(std::move(info));
    }
    list(root); return "";
  }
  // One explicit automation call starts a maintenance cycle or the current
  // revision of a stored test. Never accept script text from a trigger.
  bool schedule(Controller &m,const VialStore &stock,const Settings &cfg,
                const std::string &task,uint32_t now) {
    if (runner.running || !m.idle()) return panel::error(m,"Busy or offline - task skipped");
    if (m.inputs&MT_WET) return panel::error(m,"Leak detected - task skipped");
    if (task=="stir") {
      if (runner.stir(m,now)) return true;
    } else {
      auto entry=find(task);
      if (!healthy || !entry) return panel::error(m,"Unknown or unavailable recipe");
      std::string script;
      auto err=load(*entry,script);
      if (!err.empty()) { m.last_result=err; return false; }
      if (runner.schedule_test(m,stock,script,cfg,now)) return true;
    }
    m.last_result=runner.status;
    return false;
  }
  bool request(Controller &m,VialStore &stock,const Settings &cfg,const std::string &mode,
               const std::string &id,const std::string &revision,bool verified,uint32_t now) {
    if (runner.running) { m.last_result="Recipe already running"; return false; }
    auto entry=find(id);
    if (!healthy || !entry || entry->revision!=revision) {
      runner.status="Recipe changed or unavailable. Refresh recipes.";
      return false;
    }
    std::string script;
    auto err=load(*entry,script);
    if (!err.empty()) { runner.status=err; return false; }
    return runner.request(m,stock,mode,script,verified,cfg,now);
  }
};

inline RecipeStorage recipe_storage;
inline RecipeLibrary library(recipe_storage);
}  // namespace mastertronic::recipe
