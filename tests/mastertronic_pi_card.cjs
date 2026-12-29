const {chromium} = require('playwright-core');
const assert = require("node:assert/strict");
const fs=require("node:fs");
fs.mkdirSync("build/mastertronic-pi",{recursive:true});
(async()=>{
const browser = await chromium.launch({executablePath:process.env.CHROMIUM_PATH,headless:true});
try {
const p=await browser.newPage({viewport:{width:392,height:812},deviceScaleFactor:1});
p.setDefaultTimeout(2000);
let errors=[];
p.on("pageerror", e=>{console.error(e.message);errors.push(e.message)});
await p.route('**/*',r=>r.abort());
await p.setContent('<style>body{background:#121314;margin:12px;--card-background-color:#202327;--primary-text-color:#ebf0f3;--secondary-text-color:#acb6bd;}mastertronic-pi-card{max-width:480px;margin:auto}</style>');
await p.addScriptTag({path:'home-assistant/mastertronic-pi-card.js'});
await p.evaluate(()=>{
 const card=window.mc=document.createElement('mastertronic-pi-card');
 card.setConfig({node:"mastertronic_monitor",prefix:"mastertronic"}); document.body.append(card);
 window.calls=[];
 const fake=window.fake={states:{},connected:true,callService:async(...a)=>calls.push(a)};
 const stock={id:"salifert-kh",revision:"b123",title:"Salifert KH",builtin:true,uploaded:false,
       startup:"Raise Y, empty the syringe at Rinse. The ESP32 fills both supply lines.",slots:["kh_ind","kh_reagent"]};
 const list=[stock];
 window.requests=[];
 fake.callWS=async request=>{
   requests.push(request);
   const {operation,recipe_id,files}=request.service_data;
   if(operation==="list") return {response:{ok:true,recipes:[...list]}};
   if(operation==="read") return {response:{ok:true,script:"recipe Salifert KH"}};
   if(operation==="remove") { list.splice(1); return {response:{ok:true,recipes:[...list]}}; }
   const [{id,source}]=JSON.parse(files);
   if(source==="bad") return {response:{ok:false,error:"Line 1 - Expected recipe name"}};
   const previous=list.find(r=>r.id===id)?.revision || "new";
   const candidate={id,title:source.split("\n")[0].slice(7),revision:previous+"1",uploaded:true,slots:[]};
   if(operation==="inspect") return {response:{ok:true,candidate,previous,script:"block flush_chamber"}};
   if(operation==="save" && recipe_id===id && request.service_data.revision===previous) {
     list[1]=candidate;
     return {response:{ok:true,recipes:[...list]}};
   }
   throw Error("Unexpected request");
 };
 window.update=(data)=>{
  const domains={link:"binary_sensor",leak:"binary_sensor",enable:"switch",stop:"button",clear:"button",recover:"button",scan:"button",bootloader_enabled:"switch",reset_mcu:"button"};
  const k={link:"mainboard_connected",leak:"leak_detected",enable:"enable_motion",stop:"emergency_stop",clear:"clear_faults",recover:"reconnect",scan:"run_rgb_test"};
  for(const [a,b] of Object.entries(data)) fake.states[(domains[a]||"sensor")+".mastertronic_"+(k[a]||a)]={state:b};
  card.hass=fake;
 };
 update({link:"on",leak:"off",stop:"unknown",scan:"unknown",recover:"unknown",clear:"unknown",enable:"off",fault_description:"None",active_outputs:"Off",status:"Disarmed",
   rgb_result:"D 2 R 2639 G 2099 B 1691",optical_sensor:"ID 0x50 at 0x29",last_command_result:"D 2 R 2639 G 2099 B 1691",axis_directions:"Syringe Dispense",position_sensors:"X1 Y1 I1 H1 / 500 ms",pump_settings:"S 8800, A 1050, B 1050, C 1050, 5000 Hz",syringe_position_adc:"2519",self_test_status:"Not started",pump_calibration_run:"No completed single run"});
});
const el=id=>p.locator('#'+id), cmd=key=>p.locator('[data-cmd="'+key+'"]'), tab=i=>p.click('[data-tab="'+i+'"]');
const screenshot=name=>p.locator('mastertronic-pi-card').screenshot({path:'build/mastertronic-pi/'+name+'.png'});
const updates=async data=>p.evaluate(d=>update(d),data);
const last=()=>p.evaluate(()=>calls.at(-1));
assert(await cmd('run').isDisabled());
await p.click('#enable');
assert.deepEqual(await last(),['switch','turn_on',{entity_id:'switch.mastertronic_enable_motion'}]);
await updates({enable:"on",status:"Ready"});
await el('p0').fill("0.5");
await p.click('[data-unit="ms"]');
assert.equal(await el('p0').inputValue(),"");
for(let i=0;i<4;i++)await el('p'+i).fill(['800','350','600','900'][i]);
await p.waitForTimeout(510);
await el("p3").blur();
await screenshot("pumps");
await cmd('run').click();
assert.deepEqual(await last(),['esphome','mastertronic_monitor_pump_group',{unit:'ms',sample:800,a:350,b:600,c:900,reverse_sample:false,reverse_a:false,pulses:0}]);
await updates({active_outputs:'Sample pump, Pump A, Pump B, Pump C',status:'Running - Sample pump, Pump A, Pump B, Pump C'});
assert(await cmd("run").isDisabled());
await cmd('stop').click();
assert.deepEqual(await last(),['button','press',{entity_id:'button.mastertronic_emergency_stop'}]);
await updates({link:'off',enable:'off',status:'Emergency stop - reconnect manually'});
assert(await el("enable").isDisabled());
assert(await el("recover").isVisible());
await updates({link:'on',enable:'on',status:'Ready',active_outputs:'Off'});
await tab(2);
await p.waitForTimeout(520);
for(let i=0;i<4;i++) assert.equal(await el('rgb'+i).textContent(),['2','2639','2099','1691'][i]);
assert.equal((await el("net").textContent()).replace(/\s/g,""),"R2637·G2097·B1689");
await screenshot('optics');
await cmd('rgb').click();assert.equal((await last())[2].entity_id,'button.mastertronic_run_rgb_test');
await tab(1);
await p.waitForFunction(()=>!mc.pending);
assert(await cmd('move').isDisabled());
await p.evaluate(()=>{fake.services={esphome:{mastertronic_monitor_move_to:{}}};update({});});
for (const contact of ["X0 Y1 I0 H0 / 500 ms","X0 Y0 I0 H0 / 500 ms / Down: Move Y home first","Unknown"]) {
  await updates({position_sensors:contact});
  for (const index of [0,2]) {
    await el("axis").selectOption({index});
    for (const key of ["move","dir1","dir2"]) assert(await cmd(key).isDisabled());
    assert.match(await el("goal-note").textContent(),/Move Y to Home/);
    assert(await cmd("stop").isEnabled());
  }
  await el("axis").selectOption({index:1});
  assert(await cmd("move").isEnabled());
  await el("goal").selectOption({label:"Down"});
  assert(await cmd("move").isDisabled());
}
for (const name of ["X","Carousel"]) {
  await updates({position_sensors:"X1 Y1 I0 H0 / 500 ms / Down: Reached",
    self_test_status:"7/9 "+name+" - Check clearance, select direction 1 or 2"});
  assert(await cmd("test1").isDisabled() && await cmd("test2").isDisabled());
  assert(await cmd("skip").isEnabled() && await cmd("abort").isEnabled());
}
await updates({self_test_status:"Not started"});
for(const note of ["Select X station first","Select carousel vial first","Y down needs mainboard update"]) {
  await updates({position_sensors:"X0 Y0 I0 H0 / 500 ms / Down: "+note});
  assert(await cmd("move").isDisabled());
  assert.equal(await el("goal-note").textContent(),note);
}
await updates({position_sensors:"X0 Y0 I0 H0 / 500 ms / Down: Rinse / Saved pattern: Y raised"});
assert.match(await el("goal-note").textContent(),/Lower at Rinse/);
await screenshot("y-down");
for(const [i,choice,axis,target,value] of [
  [0,2,"x","rinse",0],[1,1,"y","down",0],[1,0,"y","home",0],[2,5,"tray","vial",5],
  [2,0,"tray","home",0],[3,0,"syringe","volume",0.5],[3,0,"syringe","volume",0]
]) {
  await el("axis").selectOption({index:i});
  if(i===3) await el("goal-ml").fill(String(value));
  else await el("goal").selectOption({index:choice});
  await updates({status:"Ready"});
  if(value===5) {
    await cmd("move").waitFor();
    await p.waitForFunction(()=>!mc.shadowRoot.querySelector('[data-cmd="move"]').disabled);
    await screenshot("positions");
  }
  await cmd("move").click();
  assert.deepEqual(await p.evaluate(()=>calls.pop()),["esphome","mastertronic_monitor_move_to",{axis,target,value}]);
}
await updates({status:"Moving to Vial 5",active_outputs:"Carousel"});
assert(await cmd('move').isDisabled() && await cmd('dir1').isDisabled() && await cmd('stop').isEnabled());
await updates({status:"Ready",active_outputs:"Off"});
await p.evaluate(()=>fake.locale={language:"nl"});
await updates({syringe_volume:"0.109999999403954",syringe_position_adc:"711.0"});
for(const id of ["position","syringe"]) assert.equal(await el(id).textContent(),"0,11 mL · ADC 711");
await updates({syringe_volume:String((410-110)*.11/601),syringe_position_adc:"410.0"});
for(const id of ["position","syringe"]) assert.equal(await el(id).textContent(),"0,055 mL · ADC 410");
await updates({syringe_volume:String((1109-110)*.11/601),syringe_position_adc:"1109.0"});
for(const id of ["position","syringe"]) assert.equal(await el(id).textContent(),"0,183 mL · ADC 1109");
await updates({syringe_volume:"0",syringe_position_adc:"108.0"});
assert.equal(await el("position").textContent(),"0,00 mL · ADC 108");
for (const [adc,ml] of [[30,"0,00"],[140,"0,00"],[425,"0,055"],[711,"0,11"],[1282,"0,22"]]) {
 await updates({syringe_volume:String(Math.max(0,adc-140)*.11/571),syringe_position_adc:String(adc),last_command_result:"Zero saved at ADC 140"});
 for(const id of ["position","syringe"]) assert.equal(await el(id).textContent(),ml+" mL · ADC "+adc);
}
await updates({syringe_volume:"unknown",last_command_result:"Zero saved at ADC 140"});
assert.equal(await el("position").textContent(),"Check zero and reference · ADC 1282");
await updates({status:"Checking stop",fault_description:"Axis protection"});
assert(await cmd('dir1').isDisabled() && await el('warning').isHidden());
await updates({status:"Axis protection",last_movement:"Syringe - Unexpected syringe movement / ADC 711 to 752"});
assert((await el("warning").textContent()).includes("711 to 752"));
await updates({status:"Ready",fault_description:"None",syringe_volume:"0.11",syringe_position_adc:"711",last_command_result:"Reference saved at ADC 711"});
await p.waitForTimeout(520);
const beforeStops=await p.evaluate(()=>calls.length);
for(const [index,axis,dir1,dir2] of [[0,"X","Right","Left"],[1,"Y","Direction 1","Direction 2"]]){
 await updates({axis_directions:"X Right, Syringe Dispense"});
 await el("axis").selectOption({index});
 assert.equal(await cmd("dir1").textContent(),dir1);
 assert.equal(await cmd("dir2").textContent(),dir2);
 await updates({status:"Checking stop",fault_description:"Axis protection",last_movement:"Checking stop"});
 assert(await el("warning").isHidden() && await el("clear").isHidden());
 await updates({status:"Ready",fault_description:"None",last_movement:axis+" sensor changed / 31 ms"});
 assert(await cmd("dir1").isEnabled() && await cmd("dir2").isEnabled());
 assert(await el("warning").isHidden() && await el("clear").isHidden());
}
await el("axis").selectOption({index:3});
assert.equal(await cmd("dir1").textContent(),"Dispense");
assert.equal(await cmd("dir2").textContent(),"Draw");
for(const [peak,rest,display] of [[30,149,"0,007"],[4095,3630,"0,644"],[4070,3993,"0,711"]]){
 await updates({status:"Checking stop",fault_description:"Axis protection",last_movement:"Checking stop",
                syringe_position_adc:String(peak),syringe_volume:"unknown"});
 assert(await el("warning").isHidden() && await el("clear").isHidden());
 assert(await cmd("dir1").isDisabled() && await cmd("dir2").isDisabled());
 await updates({status:"Ready",fault_description:"None",last_movement:"Syringe stopped / 61 ms",
                syringe_position_adc:String(rest),syringe_volume:String((rest-110)*.11/601)});
 assert.equal(await el("syringe").textContent(),display+" mL · ADC "+rest);
 assert(await cmd("dir1").isEnabled() && await cmd("dir2").isEnabled());
}
assert.equal(await p.evaluate(()=>calls.length),beforeStops);
await cmd("dir1").click();
assert.deepEqual(await last(),['esphome','mastertronic_monitor_jog',{axis:'syringe',direction:1,duration_ms:30}]);
await updates({leak:'on'});assert(await cmd('dir1').isDisabled());
await updates({leak:'off',enable:'off',status:'Disarmed',pump_calibration_run:'Pump A 1050 ms'});
await tab(3);
await p.waitForTimeout(520);
await el('setup').selectOption({index:1});
const beforeZero=await p.evaluate(()=>calls.length);
await cmd('zero').click();
assert.equal(await p.evaluate(()=>calls.length),beforeZero+1);
assert.deepEqual(await p.evaluate(()=>calls.pop()),['esphome','mastertronic_monitor_save_reference',{point:'zero',volume_ml:0}]);
await updates({syringe_volume:"0",syringe_position_adc:"139",last_command_result:"Zero saved at ADC 140"});
assert.equal(await el("syringe").textContent(),"0,00 mL · ADC 139");
await el("setup").selectOption({index:2});
await el("point").selectOption({label:"Y down"});
await p.waitForFunction(()=>!mc.pending);
assert(await cmd("point").isDisabled());
await updates({position_sensors:"X0 Y1 I0 H0 / 500 ms / Down: Reached"});
assert(await cmd("point").isDisabled());
const depths=(station,value)=>"X1 Y1 I0 H0 / 500 ms / Down: Move Y home first / Y: "+station+" "+value+" / Depths: 1643 1517 0 / Saved pattern: X home";
for(const [station,value] of [["Unknown","?"],["Unindexed",300],["Vial",0],["Chamber","?"],["Rinse",4095]]) {
  await updates({position_sensors:depths(station,value)});
  assert(await cmd("point").isDisabled());
}
for(const station of ["Vial","Rinse","Chamber"]) {
  await updates({position_sensors:depths(station,652)});
  await p.waitForFunction(()=>!mc.pending);
  assert.equal(await cmd("point").textContent(),"Save Y down · "+station);
  assert.equal(await el("setup-depth-2").textContent(),"Factory");
  assert.equal(await el("setup-depth-live").textContent(),station+" · 652");
  if(station==="Chamber") await screenshot("depth-setup");
  await cmd("point").click();
  assert.deepEqual(await p.evaluate(()=>calls.pop()),["esphome","mastertronic_monitor_save_reference",{point:"y_down_"+station.toLowerCase(),volume_ml:0}]);
}
await tab(1);
await el("axis").selectOption({index:1});
await updates({enable:"on",status:"Ready",position_sensors:depths("Rinse",1481)});
await p.waitForFunction(()=>!mc.pending);
assert(await cmd("depth").isVisible() && await cmd("depth").isDisabled());
assert.match(await el("depth-help").textContent(),/Disable motion/);
await updates({enable:"off",status:"Disarmed"});
await screenshot("depth-jog");
assert.equal(await cmd("depth").textContent(),"Save Y down · Rinse");
await cmd("depth").click();
assert.deepEqual(await p.evaluate(()=>calls.pop()),["esphome","mastertronic_monitor_save_reference",{point:"y_down_rinse",volume_ml:0}]);
await tab(3);
await el('setup').selectOption({index:0});
await p.waitForTimeout(520);
assert.equal(await el("pump").inputValue(),"Pump A");
await updates({status:"Ready",enable:"on",pump_calibration_run:"Pump A 5250 ms"});
await el('ml').fill("5");
await updates({active_outputs:"Pump B",status:"Running - Pump B"});
assert(await cmd("calibrate").isDisabled());
await updates({active_outputs:"Off",status:"Ready",pump_calibration_run:"Pump A 5250 ms | Pump B 4767 ms"});
assert.equal(await el("pump").inputValue(),"Pump A");
assert.equal(await el("calibration").textContent(),"Pump A 5250 ms");
assert.equal(await el("ml").inputValue(),"5");
assert(await cmd("calibrate").isEnabled());
await screenshot("pump-a-after-b");
await cmd('calibrate').click();
assert.deepEqual(await last(),['esphome','mastertronic_monitor_calibrate_pump',{pump:'a',collected_ml:5}]);
await updates({enable:"off",status:"Disarmed",pump_calibration_run:"Pump B 4767 ms"});
await p.waitForFunction(()=>!mc.pending);
assert.equal(await el("pump").inputValue(),"Pump A");
assert.equal(await el("ml").inputValue(),"");
assert(await cmd("calibrate").isDisabled());
await el("pump").selectOption("Pump B");
assert.equal(await el("calibration").textContent(),"Pump B 4767 ms");
await el("ml").fill("7");
assert(await cmd("calibrate").isEnabled());
await updates({pump_calibration_run:"Sample pump 68640 pulses | Pump A 2100 ms | Pump B 4767 ms | Pump C 8000 ms"});
assert.equal(await el("ml").inputValue(),"7");
await el("pump").selectOption("Sample");
assert.equal(await el("calibration").textContent(),"Sample pump 68640 pulses");
assert.equal(await el("ml").inputValue(),"");
await el("pump").selectOption("Pump C");
assert.equal(await el("calibration").textContent(),"Pump C 8000 ms");
await el("ml").fill("7");
await updates({pump_calibration_run:"Pump C 1000 ms"});
assert.equal(await el("ml").inputValue(),"");
// Real 7 mL group. B finishes 2583 ms before A. Keep the selected channel
// visible and prevent calibration until the last motor has stopped.
await el("pump").selectOption("Pump B");
await updates({enable:"on",status:"Running - Pump A",active_outputs:"Pump A",
  last_command_result:"PUMPS - OK",pump_calibration_run:"Pump B 4767 ms"});
assert.equal(await el("calibration").textContent(),"Pump B 4767 ms");
await el("ml").fill("7");
assert(await cmd("calibrate").isDisabled());
await updates({status:"Ready",active_outputs:"Off",pump_calibration_run:"Pump A 7350 ms | Pump B 4767 ms"});
assert.equal(await el("ml").inputValue(),"7");
assert(await cmd("calibrate").isEnabled());
await el("pump").selectOption("Pump A");
assert.equal(await el("calibration").textContent(),"Pump A 7350 ms");
assert.equal(await el("ml").inputValue(),"");
for (const [pump,ms] of [["A",7350],["B",4767],["C",7350]]) {
  const record="Pump "+pump+" "+ms+" ms";
  await updates({last_command_result:"START - OK",pump_calibration_run:record});
  await el("pump").selectOption("Pump "+pump);
  assert.equal(await el("calibration").textContent(),record);
}
await updates({enable:"off",status:"Disarmed",pump_calibration_run:"Pump C 1000 ms"});
console.log("Passed: stable pump selection, per-pump calibration, cleared stale measurements");
for(const width of [320,390,840]){
 await p.setViewportSize({width,height:820});
 for(const i of [0,1,2,3,4]){
  await tab(i);
  if(i===1)await p.evaluate(()=>mc.all("details").forEach(d=>d.open=true));
  for (let j=0;j<(i===3?7:1);j++){
   if(i===3)await el('setup').selectOption({index:j});
   const overflow=await p.evaluate(()=>mc.all('section:not([hidden]),.row,.pair,.actions,.pump,.stack').filter(e=>e.scrollWidth>e.clientWidth+1).map(e=>[e.className,e.scrollWidth,e.clientWidth]));
   assert.deepEqual(overflow,[],JSON.stringify({width,i,j,overflow}));
  }
 }
}
await p.waitForTimeout(510);
await tab(3);
await updates({bootloader_enabled:"off",reset_mcu:"unknown"});
await p.evaluate(()=>{window.confirm=()=>true});
await cmd("boot").click();
assert.deepEqual(await last(),['switch','turn_on',{entity_id:'switch.mastertronic_bootloader_enabled'}]);
await updates({bootloader_enabled:"on",status:"MCU - writing",link:"off"});
await p.waitForTimeout(520);
assert(await cmd('boot').isDisabled() && await cmd('reset-mcu').isDisabled());
assert(await el("recover").isHidden());
await updates({status:"Bootloader ready"});
await screenshot("bootloader");
await cmd("reset-mcu").click();
assert.deepEqual(await last(),['button','press',{entity_id:'button.mastertronic_reset_mcu'}]);
await updates({bootloader_enabled:"off",status:"Disarmed",link:"on"});
await p.waitForTimeout(520);
// Recipe files are data. File selection, checking and editing never arm.
const slots=(first,second)=>[first,second,...Array(10).fill("=0")].join(",");
const pop=()=>p.evaluate(()=>calls.pop());
await updates({vials:slots("kh_ind=1780","kh_reagent=8400"),recipe:"Not started",
   line_priming:"1250,350,750,450",enable:"off",status:"Disarmed",active_outputs:"Off"});
await tab(4);
await p.evaluate(()=>mc.all("details").forEach(d=>d.open=false));
await updates({vials:slots("=0","=0")});
await p.click("[data-vial='3']");
await p.click("[data-reagent='kh_ind']");
assert.equal(await el("reagent").inputValue(),"kh_ind");
await updates({vials:slots("kh_ind=1780","kh_reagent=8400")});
await p.click("[data-vial='0']");
assert.equal(await el("vial-note").textContent(),"Editing vial 1");
assert.equal(await p.locator("[data-vial]").count(),12);
assert.equal(await el("reagent").inputValue(),"kh_ind");
assert.equal(await el("stock").inputValue(),"1.78");
assert(await cmd("run-recipe").isDisabled());
await screenshot("recipe");
await cmd("check-recipe").click();
const check=await pop();
assert.deepEqual(check,["esphome","mastertronic_monitor_water_test",
  {mode:"check",recipe_id:"salifert-kh",revision:"b123",pumps_verified:false}]);
assert.match(await el("recipe-startup").textContent(),/empty the syringe at Rinse/);
assert.match(await el("recipe-startup").textContent(),/The ESP32 fills both supply lines/);
assert(await el("recipe-startup").isVisible());
assert.deepEqual(await p.evaluate(()=>requests.at(-1)),{type:"call_service",domain:"esphome",
  service:"mastertronic_monitor_recipe_library",return_response:true,
  service_data:{operation:"list",recipe_id:"",revision:"",files:""}});
await p.click("[data-vial='2']");
await el("reagent").fill("demo");
await el("stock").fill("9.785");
await updates({recipe:"Checked"});
assert.equal(await el("stock").inputValue(),"9.785");
await cmd("save-vial").click();
assert.deepEqual(await pop(),["esphome","mastertronic_monitor_set_vial",{slot:3,reagent:"demo",remaining_ml:9.785}]);
await updates({enable:"on",status:"Ready"});
await p.waitForTimeout(510);
assert(await cmd("save-vial").isDisabled());
assert(await cmd("run-recipe").isDisabled());
await el("verified").check();
await cmd("run-recipe").click();
assert.deepEqual(await pop(),["esphome","mastertronic_monitor_water_test",{...check[2],mode:"run",pumps_verified:true}]);
await updates({vials:slots("kh_ind=1560!","kh_reagent=8400"),status:"Recipe running"});
assert.match(await el("supplies").textContent(),/1.56 mL.*Drawing/);
assert(await cmd("run-recipe").isDisabled());
assert(await cmd("stop").isEnabled());
assert(await el("enable").isEnabled());
await updates({status:"Disarmed",enable:"off"});
assert.match(await el("supplies").textContent(),/1.56 mL.*Check/);
await updates({vials:slots("kh_ind=1560","kh_reagent=8400"),status:"Disarmed",enable:"off"});
await p.evaluate(()=>mc.el("files").closest("details").open=true);
await el("files").setInputFiles({name:"other.mt",mimeType:"text/plain",buffer:Buffer.from("recipe Other\ninclude common\nbegin\nwait 5")});
assert.equal(await el("recipe-name").inputValue(),"salifert-kh");
await cmd("upload-recipe").click();
await p.waitForFunction(()=>mc.recipe?.title==="Other");
assert.equal(await el("recipe-name").inputValue(),"other");
assert.deepEqual(await p.evaluate(()=>requests.slice(-2).map(r=>r.service_data.operation)),["inspect","save"]);
assert(await el("recipe-startup").isHidden());
assert.match(await el("script").inputValue(),/block flush_chamber/);
const sendFile=async source=>{
  await el("files").setInputFiles({name:"other.mt",mimeType:"text/plain",buffer:Buffer.from(source)});
  await cmd("upload-recipe").click();
  await p.waitForFunction(()=>!mc.libraryBusy);
};
await sendFile("bad");
assert.match(await el("library-status").textContent(),/Expected recipe/);
assert.equal(await el("recipe-name").inputValue(),"other");
await sendFile("recipe Updated\nbegin\nwait 10");
assert.equal(await p.evaluate(()=>mc.recipe.title),"Updated");
assert.equal(await p.evaluate(()=>requests.at(-1).service_data.revision),"new1");
await cmd("refresh-library").click();
assert.equal(await el("recipe-name").inputValue(),"other");
await updates({enable:"on",status:"Ready"});
assert(await cmd("remove-recipe").isDisabled());
assert(await el("files").isDisabled());
await updates({enable:"off",status:"Disarmed"});
await cmd("remove-recipe").click();
assert.equal(await el("recipe-name").inputValue(),"salifert-kh");
await cmd("read-recipe").click();
assert.equal(await el("script").inputValue(),"recipe Salifert KH");
assert(await cmd("remove-recipe").isHidden());
await screenshot("recipe-library");
await tab(0);
if(!await el("intake").isVisible()) await p.click("#prime-panel summary");
assert.equal(await el("intake").inputValue(),"1.25");
await el("line").selectOption({index:1});
assert.equal(await el("tail").inputValue(),"0.45");
await el("intake").fill("1.35");
await cmd("save-prime").click();
assert.deepEqual(await pop(),["esphome","mastertronic_monitor_save_prime",{line:"ro",intake_ms:1350,tail_ms:450}]);
await updates({enable:"on",status:"Ready",line_priming:"1250,350,1350,450"});
await p.waitForTimeout(520);
await el("post-dose").fill("7.8");
await screenshot("prime-lines");
await cmd("prime-dose").click();
assert.deepEqual(await pop(),["esphome","mastertronic_monitor_prime_line",{line:"ro",dose_ml:7.8}]);
await updates({enable:"off",status:"Disarmed"});
await p.waitForTimeout(520);
console.log("Passed: ESP32 catalog, upload, update, removal, invalid recipe, dry check, live gate, vials, line times and prime + dose");
await updates({rgb_result:"D 2 R 0 G 0 B 0"});
assert(await cmd('baseline').isDisabled());
await p.evaluate(()=>{
 const next={};
 for(const [key,old] of Object.entries(aliases)){
   const domain=domains[key]||'sensor';
   const current=fake.states[domain+'.mastertronic_'+old];
   if(current) next[domain+'.mastertronic_monitor_'+(shortNames[key]||old)]=current;
 }
 fake.states=next; mc.hass=fake;
});
assert(!(await el("enable").isDisabled()));
assert(!(await cmd("stop").isDisabled()));
await p.evaluate(()=>{delete fake.states['button.mastertronic_monitor_emergency_stop'];mc.hass=fake});
assert(await el("enable").isDisabled());
await p.evaluate(()=>{fake.connected=false;mc.hass=fake});
assert(await el("enable").isDisabled());
assert.equal(await p.evaluate(()=>calls.length),8);
// Test mixed prefixes, visual editing, isolated mappings and service selection.
await p.setViewportSize({width:390,height:820});
await p.evaluate(()=>{
  mc.remove();
  const Card=customElements.get("mastertronic-pi-card");
  const h=window.reg={states:{},devices:{},entities:{},areas:{lab:{name:"Lab"}},
    services:{esphome:{}},connected:true, callService:async(...a)=>calls.push(a)};
  const add=window.addBoard=(device,node,name)=>{
    h.devices[device]={name:node.replaceAll("_","-"),name_by_user:name,area_id:"lab",identifiers:[["esphome",device]]};
    for(const action of ["pump_group","calibrate_pump","jog","move_to","save_reference","self_test","light","configure","stop_channel","display","mix"])
      h.services.esphome[node+"_"+action]={};
    const values={enable:"off",stop:"unknown",link:"on",status:"Disarmed",leak:"off",active:"Off",fault:"None",
      rgb:"D 2 R 2639 G 2099 B 1691",rates:"S 8800, A 1050, B 1050, C 1050, 5000 Hz",adc:"2519",ml:"unknown",
      result:"DISARM - OK",contacts:"X1 Y1 I1 H1 / 500 ms",run:"Pump B 2200 ms",boot:"off",test:"Not started"};
    for (const [k,suffix] of Object.entries(aliases)) {
      const prefix=device+"_room_rig_"+(["boot","reset"].includes(k) ? "":"rig_");
      const id=(domains[k] || "sensor")+"."+prefix+suffix;
      h.entities[id]={device_id:device,platform:"esphome"};
      h.states[id]={state:values[k] || "unknown"};
    }
  };
  add("first","lab_monitor","Reef tank");
  window.only=Card.getStubConfig(h);
  add("second","other_monitor","Spare board");
  window.both=Card.getStubConfig(h);
  const editor=window.editor=Card.getConfigElement();
  window.changes=[];
  editor.addEventListener("config-changed",e=>changes.push(e.detail.config));
  editor.hass=h;
  editor.setConfig({type:"custom:mastertronic-pi-card",visibility:[{condition:"user"}]});
  document.body.append(editor);
});
assert.deepEqual(await p.evaluate(()=>only),{device_id:"first"});
assert.deepEqual(await p.evaluate(()=>both),{});
await el("device_id").selectOption("first");
assert.equal(await el("summary").textContent(),"26 entities matched. Save to use the controls.");
await el("title").fill("Reef lab");
await el("title").blur();
await el("initial_tab").selectOption("setup");
const editorPage=p.locator("mastertronic-pi-editor");
await editorPage.screenshot({path:"build/mastertronic-pi/editor.png"});
await editorPage.locator("summary").click();
assert.equal(await editorPage.locator("[data-role]").count(),26);
assert.equal(await editorPage.locator('[data-role="adc"] option').filter({hasText:"second_"}).count(),0);
await editorPage.locator('[data-role="adc"]').selectOption("sensor.first_room_rig_rig_syringe_position_adc");
assert.equal(await p.evaluate(()=>changes.at(-1).entities.adc),"sensor.first_room_rig_rig_syringe_position_adc");
await el("device_id").selectOption("second");
assert.equal(await p.evaluate(()=>changes.at(-1).entities),undefined);
assert.equal(await p.evaluate(()=>changes.at(-1).visibility[0].condition),"user");
await el("device_id").selectOption("first");
await p.evaluate(()=>{
  editor.remove(); mc.setConfig(changes.at(-1)); mc.hass=reg; document.body.append(mc);
});
assert.equal(await el("board-title").textContent(),"Reef lab");
assert.equal(await el("setup").isVisible(),true);
assert.equal(await el("calibration").textContent(),"Pump B 2200 ms");
assert.equal(await el("pump").inputValue(),"Pump B");
assert.equal(await p.evaluate(()=>mc.entity("boot")),"switch.first_room_rig_bootloader_enabled");
assert.equal(await p.evaluate(()=>mc.entity("stop")),"button.first_room_rig_rig_emergency_stop");
assert.equal(await p.evaluate(()=>calls.length),8);
// With two service prefixes registered, use only the selected board.
await tab(1);
assert(await cmd("move").isDisabled());
await p.evaluate(()=>{
  window.setFakeMotion=(armed)=>{
    for (const [k,v] of Object.entries({status:armed?"Ready":"Disarmed",enable:armed?"on":"off",
        contacts:"X1 Y0 I0 H1 / 500 ms",ml:"0.314",adc:"1541",result:"HELLO - OK (positioning)"}))
      reg.states[mc.entity(k)]={state:v};
    mc.hass={...reg};
  };
  setFakeMotion(true);
});
await el("axis").selectOption({index:2});
await el("goal").selectOption({index:5});
await screenshot("vial-5");
await cmd("move").click();
assert.deepEqual(await p.evaluate(()=>calls.pop()),["esphome","lab_monitor_move_to",{axis:"tray",target:"vial",value:5}]);
await p.waitForTimeout(510);
await p.evaluate(()=>setFakeMotion(false));
await tab(3);
await el("ml").fill("2");
await screenshot("calibration");
await cmd("calibrate").click();
assert.deepEqual(await last(),["esphome","lab_monitor_calibrate_pump",{pump:"b",collected_ml:2}]);
await p.waitForTimeout(510);
await p.evaluate(()=>{
  mc.setConfig({...changes.at(-1),node:"other_monitor"});
  mc.hass=reg;
});
assert(await el("enable").isDisabled());
assert(await cmd("calibrate").isDisabled());
await p.evaluate(()=>{
  mc.setConfig({...changes.at(-1),entities:{stop:"button.second_room_rig_rig_emergency_stop"}});
});
assert(await cmd("stop").isDisabled());
assert(await el("enable").isDisabled());
await p.evaluate(()=>{
  mc.setConfig(changes.at(-1));
  const other="button.first_spare_emergency_stop";
  reg.entities={...reg.entities,[other]:{device_id:"first",platform:"esphome"}};
  reg.states[other]={state:"unknown"}; mc.hass={...reg};
});
assert(await el("enable").isDisabled());
await p.evaluate(()=>mc.setConfig({...changes.at(-1),entities:{stop:"button.first_room_rig_rig_emergency_stop"}}));
assert(await el("enable").isEnabled());
await p.evaluate(()=>{mc.preview=true;mc.update();return mc.clickButton({cmd:"arm"});});
assert.equal(await p.evaluate(()=>calls.length),9);
await p.evaluate(()=>{
  mc.preview=false; mc.setConfig({...changes.at(-1),device_id:"second"});
});
await p.click("#enable");
assert.deepEqual(await last(),["switch","turn_on",{entity_id:"switch.second_room_rig_rig_enable_motion"}]);
assert.equal(await p.evaluate(()=>calls.length),10);
// A renamed node needs an explicit action choice. Renamed entities stay
// selectable only on the chosen device, even when their suffix is unknown.
await p.evaluate(()=>{
  mc.remove();
  const entities={...reg.entities};
  delete entities["sensor.second_room_rig_rig_syringe_position_adc"];
  entities["sensor.my_probe"]={device_id:"second",platform:"esphome"};
  const devices={...reg.devices,second:{...reg.devices.second,name:"Workshop board"}};
  editor.hass={...reg,entities,devices};
  editor.setConfig(mc.config);
  document.body.append(editor);
});
assert.equal(await el("node").inputValue(),"");
assert.equal(await el("node").locator("option").filter({hasText:"lab_monitor"}).count(),0);
await el("node").selectOption("other_monitor");
assert.match(await el("summary").textContent(),/Syringe ADC/);
await editorPage.locator('[data-role="adc"]').selectOption("sensor.my_probe");
assert.equal(await p.evaluate(()=>changes.at(-1).entities.adc),"sensor.my_probe");
assert.equal(await el("summary").textContent(),"26 entities matched. Save to use the controls.");
assert.equal(await p.evaluate(()=>calls.length),10);
console.log("Passed: device picker, title and start tab, scoped entities, duplicate guards, preview and action routing");
assert.deepEqual(errors,[]);
console.log("Passed: no unintended commands, group payload, stop, link loss, leak, RGB, mapped jog, pump calibration, mobile/desktop layout");
} finally{await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1;});
