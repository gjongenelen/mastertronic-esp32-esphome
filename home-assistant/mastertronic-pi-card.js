// Mastertronic Pi · standalone Home Assistant dashboard card.
// No external requests or timers that drive hardware. Each operation is
// submitted as a single ESPHome action through the current HA connection.
// The ESP32 owns all recipe text, validation, execution and saved revisions.
function inventory(value) {
  const rows=value.split(",").map(row=>{
    const v=row.match(/^([a-z][a-z0-9_]{0,11}|)=(\d{1,5})(!?)$/);
    return v && {id:v[1],ml:Number(v[2])/1000,pending:!!v[3]};
  });
  return rows.length===12 && rows.every(Boolean) ? rows : [];
}
const pumps = ["Sample", "Pump A", "Pump B", "Pump C"];
const names = ["sample", "a", "b", "c"];
const axes = ["x", "y", "tray", "syringe"];
const axisTitles = ["X axis", "Y axis", "Carousel", "Syringe"];
const stations = ["Vial","Rinse","Chamber"];
function needleState(contacts) {
  const match=contacts.match(/ \/ Y: (Vial|Rinse|Chamber|Unindexed|Unknown) (\?|\d+) \/ Depths: (\d+) (\d+) (\d+)\b/);
  if (!match) return null;
  const index=stations.indexOf(match[1]);
  const value=Number(match[2]);
  return {index,station:match[1],value,saved:match.slice(3).map(Number),
    valid:index>=0 && value>0 && value<4095 && /\bY1\b/.test(contacts),
    summary:contacts.replace(match[0],"").replace(/ \/ Down: [^/]+?(?= \/ |$)/,"")};
}
const positions = [
  ["Home","Vial","Rinse","Chamber"], ["Home · raised","Down"],
  ["Home",...Array.from({length:12},(_,i)=>"Vial "+(i+1))], []
];
const directions = [["Left","Right"],["Up","Down"],["Clockwise","Counterclockwise"],["Draw","Dispense"]];
const unavailable = new Set(["unknown","unavailable",undefined,null]);
const css = `
  :host{display:block;color:var(--primary-text-color,#182b39);font:14px/1.45 var(--ha-font-family-body,system-ui,sans-serif);
    --muted:var(--secondary-text-color,#526578);--teal:#007768;--line:color-mix(in srgb,currentColor 14%,transparent);
    --wash:color-mix(in srgb,var(--teal) 8%,transparent);--soft:color-mix(in srgb,currentColor 5%,transparent)}
  *{box-sizing:border-box}
  ha-card{display:block;overflow:hidden;background:var(--ha-card-background,var(--card-background-color,#fff));
    border:1px solid var(--line);border-radius:var(--ha-card-border-radius,20px)}
  header,section,footer{padding:18px}
  header{padding-bottom:14px}
  .row,.line,nav,.toggle,.actions{display:flex;align-items:center;gap:8px}
  .row,.line{justify-content:space-between}
  .line{margin:12px 0}
  .row>*{min-width:0}
  .actions{flex-wrap:wrap}
  .actions>*{flex:1}
  h2,h3,p{margin:0}
  h2{overflow-wrap:anywhere;font-size:21px;font-weight:650;letter-spacing:-.6px}
  h3{font-size:16px;font-weight:620;letter-spacing:-.2px}
  small,.note,footer{color:var(--muted);font-size:12px}
  label{display:grid;gap:5px;font-weight:550;font-size:13px;min-width:0}
  input,select,button{font:inherit;color:inherit;min-width:0;min-height:42px;border-radius:10px;padding:8px 11px}
  input,select{width:100%;border:1px solid var(--line);background:var(--card-background-color,#fff);font-size:16px}
  input[type=number]{font-variant-numeric:tabular-nums;appearance:textfield;-moz-appearance:textfield}
  input::-webkit-inner-spin-button{appearance:none}
  input:invalid:not(:placeholder-shown){border-color:#d05757}
  button{font-weight:600;cursor:pointer;background:var(--soft);border:0;line-height:1.2}
  button:not(:disabled):hover{filter:brightness(.93)}
  button:active:not(:disabled){transform:translateY(1px)}
  button:disabled{opacity:.52;cursor:default}
  :focus-visible{outline:2px solid #009fbe;outline-offset:2px}
  button.primary{background:var(--teal);color:white;min-height:46px}
  button.stop{background:#b8293d;color:#fff;display:flex;align-items:center;justify-content:center;gap:7px;min-width:84px}
  .stop:before{content:"";width:11px;height:11px;background:white;border-radius:2px}
  .status{color:var(--muted);font-size:13px;font-weight:500;display:flex;align-items:center;gap:7px;margin-top:3px;overflow-wrap:anywhere}
  .status:before{content:"";display:inline-block;width:8px;height:8px;border-radius:50%;background:#a1aab2;flex-shrink:0}
  .status[data-state=active]:before{background:#13ad83}
  .status[data-state=alarm]:before{background:#da3d42}
  #enable{width:100%;margin-top:14px;border:1px solid var(--line);background:transparent}
  #enable[data-on=true]{background:var(--wash);border-color:#27b199}
  nav{padding:0 12px;gap:0;border-bottom:1px solid var(--line)}
  nav button{flex:1;border-radius:0;font-size:13px;color:var(--muted);padding:10px 0;border-bottom:3px solid transparent;background:none}
  nav button[aria-pressed=true]{border-color:#10ad96;color:inherit}
  .toggle{background:var(--soft);padding:3px;gap:2px;border-radius:11px}
  .toggle button{min-height:34px;background:transparent;padding:5px 12px;font-size:13px;flex:1}
  .toggle button[aria-pressed=true]{background:var(--card-background-color,#fff);box-shadow:0 1px 5px #0001}
  .pump{display:grid;grid-template-columns:1fr minmax(84px,1fr) minmax(78px,1fr);align-items:center;gap:8px}
  .pump select,.pump .fixed{font-size:13px}
  .fixed{text-align:center;color:var(--muted)}
  .amount{position:relative}
  .amount input{padding-right:34px;text-align:right}
  .amount small{position:absolute;right:9px;top:50%;transform:translateY(-50%);pointer-events:none}
  .stack{display:grid;gap:12px}
  .pair{display:grid;grid-template-columns:1fr 1fr;gap:10px}
  .quad{display:grid;grid-template-columns:repeat(4,1fr);gap:6px}
  .depths{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:6px}
  .depths .metric[data-current=true]{box-shadow:inset 0 0 0 1px #10ad96;background:var(--wash)}
  .depths .metric strong{font-size:15px}
  .metric{background:var(--soft);padding:10px 2px;text-align:center;border-radius:10px;font-size:12px;color:var(--muted)}
  .metric strong{display:block;color:var(--primary-text-color,#182b39);font-size:18px;font-weight:600;letter-spacing:-.4px}
  .metric i{display:block;width:9px;height:9px;margin:0 auto 6px;border-radius:50%}
  .readout{border-radius:10px;padding:11px 12px;background:var(--wash);font-size:13px;overflow-wrap:anywhere}
  .readout small{display:block;margin-bottom:3px}
  details{border-top:1px solid var(--line);padding-top:10px}
  summary{cursor:pointer;font-weight:550;min-height:32px;line-height:32px}
  details[open] summary{margin-bottom:10px}
  #warning,#error{background:#b8293d15;padding:10px 12px;border-left:3px solid #d34b60;overflow-wrap:anywhere;font-size:13px;margin-top:10px}
  footer{border-top:1px solid var(--line);padding:13px 18px;display:grid;gap:3px;overflow-wrap:anywhere}
  footer b{color:var(--primary-text-color,#182b39);font-weight:550}
  #vial-grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:6px}
  #vial-grid button{display:grid;gap:4px;padding:9px 5px;font-size:12px;overflow-wrap:anywhere;align-content:center}
  #vial-grid [aria-pressed=true]{box-shadow:inset 0 0 0 2px var(--teal);background:var(--wash)}
  #vial-grid [data-flag=true]{box-shadow:inset 0 0 0 2px #c47421}
  #vial-grid small{font-weight:400}
  .verify{display:flex;align-items:center;font-weight:450}
  .verify input{width:20px;min-width:20px;accent-color:var(--teal)}
  #script{width:100%;background:var(--soft);border:1px solid var(--line);border-radius:8px;color:inherit;padding:8px;font:12px/1.5 monospace}
  #files{font-size:13px;width:100%}
  #library-status{overflow-wrap:anywhere}
  #library-status[data-error=true]{color:var(--error-color,#dc5664)}
  #script{box-sizing:border-box;resize:vertical}
  #supplies{gap:4px;font-size:13px;overflow-wrap:anywhere}
  #supplies span{text-align:right}
  #supplies:empty{display:none}
  .stack>*{min-width:0}
  [hidden]{display:none!important}
  @media(max-width:420px){header,section{padding:14px} .pump{gap:5px}.pump select{padding:6px 4px} .quad{gap:4px} .metric strong{font-size:16px}}
`;

// Templates contain only constants. Device data is rendered with textContent.
const options = (values) => values.map(v => `<option>${v}</option>`).join("");
const button = (cmd, title, gate="idle", type="") =>
  `<button data-cmd="${cmd}" data-gate="${gate}" class="${type}">${title}</button>`;
const field = (id,title,min,max,step,value="") =>
  `<label>${title}<input id="${id}" type="number" inputmode="${step===1?"numeric":"decimal"}"
   min="${min}" max="${max}" step="${step}" value="${value}" required></label>`;
const select = (id,title,items) =>
  `<label>${title}<select id="${id}">${options(items)}</select></label>`;
const info = (title,id) => `<div class="readout"><small>${title}</small><span id="${id}">—</span></div>`;
const depthPanel = id => `<div id="${id}" class="stack" hidden>
  <div class="row"><strong>Y depth · pulses</strong><span id="${id}-live"></span></div>
  <div class="depths">${stations.map((s,i)=>`<div class="metric">${s}<strong id="${id}-${i}"></strong></div>`).join("")}</div>
</div>`;
const tabs = ["Pumps", "Motion", "Optics", "Setup", "Tests"];
const template = `<style>${css}</style><ha-card>
  <header>
    <div class="row"><div><h2 id="board-title">Select a device</h2><div class="status" id="status" role="status">Connecting</div></div>
      <button class="stop" data-cmd="stop" aria-label="Emergency stop">Stop</button>
    </div>
    <div id="warning" hidden></div>
    <div class="actions">
      <button id="recover" data-cmd="recover" hidden>Reconnect</button>
      <button id="clear" data-cmd="clear" hidden>Clear faults</button>
    </div>
    <button id="enable" data-cmd="arm" disabled>Enable motion</button>
    <div id="error" role="alert" hidden></div>
  </header>
  <nav aria-label="Controls">${tabs.map((t,i)=>`<button data-tab="${i}" aria-pressed="${!i}">${t}</button>`).join("")}</nav>
  <section class="stack">
    <div class="row"><h3>Pump group</h3><div class="toggle">
      <button data-unit="ml" aria-pressed="true">mL</button><button data-unit="ms" aria-pressed="false">ms</button>
    </div></div>
    ${pumps.map((name,i)=>`<div class="pump">
      <label for="p${i}">${name}</label>
      ${i < 2 ? `<select id="d${i}" aria-label="${name} direction">${options(["Forward","Reverse"])}</select>` : '<span class="fixed">Forward</span>'}
      <div class="amount"><input id="p${i}" type="number" min="0" max="7" step="0.01" inputmode="decimal" placeholder="0"><small>mL</small></div>
    </div>`).join("")}
    <details id="pulse-row" hidden><summary>Sample pulse target</summary>${field("pulses","Pulses · 0 runs by time",0,120000,1,0)}</details>
    <p class="note" id="help">0.1–7 mL per pump. Leave unused pumps blank.</p>
    <div class="actions">${button("reset","Reset","any")}${button("run","Run pumps","motion","primary")}</div>
    <details id="prime-panel"><summary>Prime lines</summary><div class="stack">
      ${select("line","Supply",["Tank water · Sample + C","RO water · A + B"])}
      ${info("Saved timing","timing")}
      <div class="pair">${field("intake","Intake · s",0.1,60,0.001)}${field("tail","Extra drain · s",0,59.9,0.001)}</div>
      <p class="note">Both pumps start together. The drain keeps running after intake stops. Total up to 60 s per line. Disable motion to save.</p>
      ${button("save-prime","Save timing","locked")}
      ${field("post-dose","Dose after draining · mL (optional)",0.1,11,0.01)}
      <div class="pair">${button("prime","Prime only","motion")}${button("prime-dose","Prime & dose","motion","primary")}</div>
      <p class="note">Use Prime only to verify drainage first. Check capacity and pump calibration before dosing 0.1–11 mL.</p>
    </div></details>
    <div id="channels" hidden><div class="line"><strong>Running</strong><span id="running"></span></div>
      <div class="actions">${pumps.map((p,i)=>button("stop-"+i,"Stop "+(i ? p.slice(-1) : p),"channel")).join("")}</div></div>
  </section>
  <section class="stack" hidden>
    <h3>Move to position</h3>
    <div class="pair">${select("axis","Axis",axisTitles)}
      ${select("goal","Position",positions[0])}
      <div id="volume-field" hidden>${field("goal-ml","Volume · mL",0,0.8,0.001)}</div>
    </div>
    <p class="note" id="goal-note"></p>
    ${button("move","Move to position","motion","primary")}
    <h3>Manual jog</h3>
    ${field("jog-ms","Duration · ms",1,100,1,30)}
    <div class="pair">${button("dir1","Direction 1","motion","primary")}${button("dir2","Direction 2","motion","primary")}</div>
    ${depthPanel("jog-depth")}
    <p class="note" id="depth-help" hidden></p>
    ${button("depth","Save Y depth","locked")}
    <p class="note" id="contacts"></p>
    ${info("Syringe","position")}
    <details><summary>Mixer</summary><div class="stack">
      <div class="pair">${field("speed","Speed · 1–33",1,33,1,10)}${field("mix-ms","Duration · ms",1,30000,1,2000)}</div>
      ${button("mix","Start mixer","motion","primary")}
    </div></details>
    <details><summary>Direction calibration</summary><div class="stack">
      <p class="note">Select the direction you observed for direction 1 on this axis.</p>
      ${select("mapping","Direction 1",["Unverified",...directions[0]])}${button("mapping","Save direction","locked")}
    </div></details>
    <details><summary>Last movement</summary><div class="note" id="movement"></div></details>
  </section>
  <section class="stack" hidden>
    <div class="row"><h3>Optical scan</h3><small>Raw counts</small></div>
    <div class="quad">${["Dark","Red","Green","Blue"].map((c,i)=>`<div class="metric"><i style="background:${["#737d89","#e4525f","#10ad85","#5192ec"][i]}"></i>${c}<strong id="rgb${i}">—</strong></div>`).join("")}</div>
    ${info("Above dark · counts","net")}
    <p class="note" id="sensor"></p>
    ${button("rgb","Run RGB test","motion","primary")}
    ${button("baseline","Save clear-water reference","locked")}
    <small id="save-hint" hidden>Disable motion to save a clear-water reference.</small>
    <details><summary>Individual light test</summary><div class="stack">
      ${select("color","Light",["Dark","Red","Green","Blue"])}
      <div class="pair">${button("sample","Read","idle")}${button("led","Light for 3 s","motion")}</div>
    </div></details>
  </section>
  <section class="stack" hidden>
    ${select("setup","Maintenance",["Pump calibration","Syringe calibration","Position reference","Guided self-test","Display","Stepper frequency","MCU firmware"])}
    <div class="stack" data-setup>
      ${info("Last delivery for selected pump","calibration")}
      <p class="note">Dose with A or Sample, then use B or C to collect the water. Select the pump that delivered the dose and enter the volume you collected.</p>
      <div class="pair">${select("pump","Pump",pumps)}${field("ml","Collected · mL",.1,100,.01)}</div>
      ${button("calibrate","Apply calibration","idle","primary")}
      <small id="rates"></small>
    </div>
    <div class="stack" data-setup hidden>
      ${info("Current syringe position","syringe")}
      <p class="note">Save zero with the syringe empty. This keeps the measured reference. At or below zero the volume is 0 mL. To change the scale, move to a known volume and save the reference.</p>
      ${button("zero","Save zero","locked")}
      ${field("known","Reference · mL",.01,.8,.01)}
      ${button("syringe","Save reference","locked","primary")}
    </div>
    <div class="stack" data-setup hidden>
      <p class="note" id="patterns"></p>
      ${select("point","Observed position",["X home","Y raised","Carousel home","Vial","Rinse","Chamber","Y down"])}
      ${depthPanel("setup-depth")}
      <p class="note" id="point-note"></p>
      ${button("point","Save position","locked","primary")}
    </div>
    <div class="stack" data-setup hidden>
      ${info("Guided check","test")}
      <div class="actions">${button("begin","Begin","idle")}${button("abort","Abort","online")}</div>
      ${button("step","Run step","test-run","primary")}
      <div class="pair">${button("test1","Direction 1 · 30 ms","test-axis")}${button("test2","Direction 2 · 30 ms","test-axis")}</div>
      <div class="actions">${button("confirm","Confirm","test-check")}${button("skip","Skip","test-skip")}</div>
    </div>
    <div class="stack" data-setup hidden>
      <label>Line 1<input id="top" maxlength="16" placeholder="Mastertronic"></label>
      <label>Line 2<input id="bottom" maxlength="16" placeholder="ESPHome"></label>
      <div class="actions">${button("auto","Automatic","locked")}${button("display","Update LCD","locked","primary")}</div>
    </div>
    <div class="stack" data-setup hidden>
      <p class="note" id="frequency"></p>
      ${field("hz","New frequency · Hz",500,10000,1)}
      ${button("hz","Save frequency","locked","primary")}
    </div>
    <div class="stack" data-setup hidden>
      ${info("Mainboard","boot-status")}
      <button data-cmd="boot" disabled>Enter bootloader</button>
      <button data-cmd="reset-mcu" disabled>Reset MCU</button>
      <p class="note">Use the local Python tool after Bootloader ready. Keep power connected. Do not start ESP OTA during programming.</p>
    </div>
    <p id="locked-hint" class="note">Disarm to change settings.</p>
  </section>
  <section class="stack" hidden>
    <div class="row"><h3>Water tests</h3><small id="recipe-origin"></small></div>
    ${select("recipe-name","Recipe",[])}
    <p class="note" id="recipe-startup" hidden></p>
    <div id="supplies" class="stack"></div>
    ${info("Progress & result","recipe-info")}
    <div class="pair">${button("check-recipe","Check only","idle")}${button("run-recipe","Run test","motion","primary")}</div>
    <label class="verify"><input type="checkbox" id="verified">I verified pump rates, line timing and vial contents.</label>
    <p class="note">Supervised trial. Check only uses no liquid. A run controls the pumps and needle. Stay nearby until the final rinse finishes.</p>
    <small id="library-status" role="status" aria-live="polite"></small>
    <details><summary>Recipe library</summary><div class="stack">
      <div class="row"><small id="recipe-file"></small>${button("refresh-library","Refresh","online")}</div>
      <div class="pair">${button("read-recipe","View script","online")}${button("remove-recipe","Remove","locked")}</div>
      <textarea id="script" rows="10" readonly aria-label="Expanded script" hidden spellcheck="false"></textarea>
      <label>Recipe and optional libraries<input type="file" id="files" accept=".mt,text/plain" multiple></label>
      <small>Disable motion to upload a recipe. Use the same .mt filename to update it. The ESP32 includes common.mt.</small>
      ${button("upload-recipe","Upload recipe","locked","primary")}
    </div></details>
    <div class="row"><h3>Vials</h3><small>Estimated mL</small></div>
    <div id="vial-grid"></div>
    <p class="note" id="vial-note"></p>
    <div class="actions" id="reagent-picks"></div>
    <div class="pair">
      <label>Reagent ID<input id="reagent" list="known-ids" maxlength="12" placeholder="e.g. kh_ind" autocapitalize="off" spellcheck="false"></label>
      <datalist id="known-ids"></datalist>
      ${field("stock","Remaining · mL",0,20,0.001)}
    </div>
    <div class="actions">${button("clear-vial","Clear vial","locked")}${button("save-vial","Save vial","locked","primary")}</div>
    <small>Disable motion to edit. Enter usable volume. Adjust after filling or manual draws. A flagged vial needs a physical check after an interrupted draw.</small>
  </section>
  <footer><span>Last result</span><b id="result" aria-live="polite">—</b></footer>
</ha-card>`;

const aliases = {
  prime:"line_priming", recipe:"recipe", vials:"vials",
  boot:"bootloader_enabled", reset:"reset_mcu",
  status:"status", result:"last_command_result", active:"active_outputs", fault:"fault_description",
  rgb:"rgb_result", sensor:"optical_sensor", ml:"syringe_volume", adc:"syringe_position_adc",
  rates:"pump_settings", mapping:"axis_directions", contacts:"position_sensors", run:"pump_calibration_run",
  test:"self_test_status", movement:"last_movement", link:"mainboard_connected", leak:"leak_detected",
  enable:"enable_motion", stop:"emergency_stop", clear:"clear_faults", recover:"reconnect", scan:"run_rgb_test"
};
// Fresh HA registries may use the current display label when creating IDs.
const shortNames = {result:"last_result", fault:"fault", adc:"syringe_adc", mapping:"directions",
  rates:"pump_rates", contacts:"contacts", sensor:"optics", run:"calibration_run", test:"self_test",
  link:"mainboard", leak:"leak", ml:"syringe_volume"};
const domains = {link:"binary_sensor",leak:"binary_sensor",enable:"switch",boot:"switch",reset:"button",stop:"button",clear:"button",recover:"button",scan:"button"};
// Bind by HA registry device, independent of the area, device name and entity prefix.
const roles = {
  prime:"Line priming", recipe:"Recipe", vials:"Vials",
  link:"Mainboard", enable:"Enable motion", stop:"Emergency stop", status:"Status", fault:"Fault",
  leak:"Leak", active:"Active outputs", result:"Last result", scan:"Run RGB test", rgb:"RGB result",
  sensor:"Optics", ml:"Syringe volume", adc:"Syringe ADC", rates:"Pump rates", run:"Calibration run",
  mapping:"Directions", contacts:"Contacts", movement:"Last movement", test:"Self-test",
  clear:"Clear faults", recover:"Reconnect", boot:"Bootloader enabled", reset:"Reset MCU"
};
const domainOf = key => domains[key] || "sensor";
function registryChanged(owner,hass) {
  const refs=[hass.entities,hass.devices,hass.areas,hass.services];
  if(owner.registry && refs.every((v,i)=>v===owner.registry[i])) return false;
  owner.registry=refs;
  return true;
}
const slug = s => (s || "").toLowerCase().replace(/[^a-z0-9]+/g,"_").replace(/^_|_$/g,"");
const unique = list => list.length===1 ? list[0] : "";
const bySuffix = Object.keys(roles).flatMap(key=>[...new Set([aliases[key],shortNames[key]].filter(Boolean))]
  .map(suffix=>({key,suffix}))).sort((a,b)=>b.suffix.length-a.suffix.length);

function deviceEntities(hass, device) {
  return Object.entries(hass.entities || {}).filter(([,entry])=>device && entry.device_id===device);
}
function deviceName(hass, id) {
  const d=hass.devices?.[id];
  return d?.name_by_user || d?.name || id;
}
function deviceOptions(hass) {
  const ids=new Set();
  for (const [id,d] of Object.entries(hass.devices || {})) {
    if (d.identifiers?.some(pair=>pair[0]==="esphome")) ids.add(id);
  }
  for(const entry of Object.values(hass.entities || {})) {
    if(entry.device_id && entry.platform==="esphome") ids.add(entry.device_id);
  }
  return [...ids].map(id=>{
    const d=hass.devices?.[id], area=hass.areas?.[d?.area_id]?.name;
    const label=deviceName(hass,id);
    return [id,[label,area,d?.name!==label && d?.name].filter(Boolean).join(" · ")];
  }).sort((a,b)=>a[1].localeCompare(b[1]));
}
function actionNodes(hass) {
  return Object.keys(hass.services?.esphome || {}).filter(s=>s.endsWith("_pump_group"))
    .map(s=>s.slice(0,-"_pump_group".length)).sort();
}
function resolveDevice(hass,config) {
  const device=config.device_id;
  const entries=deviceEntities(hass,device);
  const candidates={}, ids={}, automatic={};
  for (const [id,entry] of entries) {
    const [domain,object]=id.split(".");
    const match=value=>bySuffix.find(({key,suffix})=>domainOf(key)===domain &&
      (value===suffix || value.endsWith("_"+suffix)))?.key;
    // Prefer the original role when a user has renamed the entity. Longest
    // suffix wins, so self_test_status cannot also claim the Status slot.
    const key=match(slug(entry.original_name)) || match(object) || match(slug(entry.name));
    if(key) (candidates[key]??=[]).push(id);
  }
  const members=new Set(entries.map(([id])=>id));
  for (const key of Object.keys(roles)) {
    automatic[key]=unique(candidates[key] || []);
    const id=config.entities?.[key] || automatic[key];
    ids[key]=members.has(id) && id.startsWith(domainOf(key)+".") ? id : "";
  }
  // An ambiguous or duplicate mapping must never send a different command.
  const mapped=Object.values(ids);
  for (const key of Object.keys(ids)) {
    if(ids[key] && mapped.indexOf(ids[key])!==mapped.lastIndexOf(ids[key])) ids[key]="";
  }
  // Never offer the actions of a different identified board for an
  // unrecognized device, even when both sets of actions are registered.
  const elsewhere=new Set(Object.entries(hass.devices || {}).filter(([id])=>id!==device)
    .map(([,other])=>slug(other.name)));
  const nodes=actionNodes(hass).filter(n=>!elsewhere.has(n));
  const original=slug(hass.devices?.[device]?.name);
  const suggested=nodes.includes(original) ? original : "";
  const requested=config.node || suggested;
  const node=entries.length && nodes.includes(requested) && (!suggested || requested===suggested) ? requested : "";
  return {entries,ids,automatic,nodes,suggested,node};
}
function defaultConfig(hass) {
  if(!hass) return {};
  const nodes=actionNodes(hass);
  const matches=deviceOptions(hass).filter(([device_id])=>{
    if(!nodes.includes(slug(hass.devices?.[device_id]?.name))) return false;
    const {ids,node}=resolveDevice(hass,{device_id});
    return node && ids.link && ids.enable && ids.stop && ids.scan;
  });
  return matches.length===1 ? {device_id:matches[0][0]} : {};
}

class MastertronicPiEditor extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({mode:"open"}).innerHTML=`<style>${css}
      :host{padding:4px 0;overflow-wrap:anywhere}
      select,input{font-size:14px;max-width:100%}
      label{grid-template-columns:minmax(0,1fr)}
      .stack{grid-template-columns:minmax(0,1fr)}
      #mapping{gap:10px}
      #summary[data-error=true]{color:var(--error-color,#ce4755)}
    </style>
    <div class="stack">
      <label>ESPHome device<select id="device_id"></select></label>
      <label>ESPHome actions<select id="node"></select></label>
      <div class="pair">
        <label>Card title<input id="title" type="text" maxlength="64"></label>
        <label>Start tab<select id="initial_tab"></select></label>
      </div>
      <div class="readout" id="summary" role="status"></div>
      <details><summary>Entity mapping</summary><div class="stack" id="mapping"></div></details>
    </div>`;
    this.shadowRoot.addEventListener("change",e=>this.change(e.target));
  }
  el(id){return this.shadowRoot.getElementById(id);}
  setConfig(config) {this.config=config; this.render();}
  set hass(hass) {
    this.ha=hass;
    if(registryChanged(this,hass)) this.render();
  }
  change(input) {
    const c={...this.config};
    const value=input.value.trim();
    if(input.dataset.role) {
      const entities={...c.entities};
      if(value) entities[input.dataset.role]=value;
      else delete entities[input.dataset.role];
      if(Object.keys(entities).length) c.entities=entities;
      else delete c.entities;
    } else {
      if(input.id==="device_id") {
        delete c.entities; delete c.node; delete c.prefix;
      }
      if(value) c[input.id]=value;
      else delete c[input.id];
    }
    this.setConfig(c);
    this.dispatchEvent(new CustomEvent("config-changed",{bubbles:true,composed:true,detail:{config:c}}));
  }
  populate(select,options,value="") {
    if(value && !options.some(([id])=>id===value)) options.push([value,"Missing · "+value]);
    select.replaceChildren(...options.map(([id,label])=>new Option(label,id)));
    select.value=value;
  }
  render() {
    if(!this.ha || !this.config) return;
    const h=this.ha,c=this.config;
    const {entries,ids,automatic,nodes,suggested,node}=resolveDevice(h,c);
    const device=c.device_id;
    this.populate(this.el("device_id"),[["","Select a device"],...deviceOptions(h)],device);
    this.populate(this.el("node"),[["",suggested ? "Automatic · "+suggested : "Select the matching node"],
      ...nodes.filter(n=>!suggested || suggested===n).map(n=>[n,n])],c.node);
    this.el("node").disabled=!entries.length;
    this.el("title").placeholder=device ? deviceName(h,device) : "Device name";
    this.el("title").value=c.title || "";
    this.populate(this.el("initial_tab"),tabs.map(t=>[t.toLowerCase(),t]),c.initial_tab || "pumps");
    const keys=Object.keys(roles), missing=keys.filter(k=>!ids[k]);
    const summary=this.el("summary");
    summary.dataset.error=!!device && (!node || !!missing.length);
    summary.textContent=!device ? "Choose an ESPHome device to map its controls." :
      !entries.length ? "No entities found for this device." :
      !node ? "Select the ESPHome actions for this board. Check that the node is online." :
      missing.length ? "Check entity mapping for "+missing.map(k=>roles[k]).join(", ")+"."
      : keys.length+" entities matched. Save to use the controls.";
    this.el("mapping").replaceChildren(...(entries.length ? keys : []).map(key=>{
      const label=document.createElement("label"), pick=document.createElement("select");
      label.textContent=roles[key]; pick.dataset.role=key;
      const options=entries.filter(([id])=>id.startsWith(domainOf(key)+".")).map(([id])=>[id,id]);
      this.populate(pick,[["","Automatic · "+(automatic[key] || "Choose an entity")],...options],c.entities?.[key]);
      label.append(pick);
      return label;
    }));
  }
}

class MastertronicPiCard extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({mode:"open"}).innerHTML = template;
    this.unit = "ml";
    this.shadowRoot.addEventListener("click", e => {
      const b = e.target.closest("button");
      if (!b || b.disabled) return;
      if(b.dataset.vial!==undefined) {
        this.selectVial(Number(b.dataset.vial));
        this.update();
        return;
      }
      if(b.dataset.reagent) {
        this.el("reagent").value=b.dataset.reagent;
        this.el("stock").value="";
        this.el("stock").focus();
        return;
      }
      this.clickButton(b.dataset).catch(error=>this.error(error.message));
    });
    this.shadowRoot.addEventListener("change", e => {
      if (e.target.id==="recipe-name") this.pickRecipe();
      if (e.target.id==="files") {
        this.el("verified").checked=false;
        this.libraryMessage("");
      }
      if (e.target.id==="axis") this.showDirections();
      if (e.target.id==="pump") this.pumpChosen=true;
      if (e.target.id==="setup") this.all("[data-setup]").forEach((el,i)=>el.hidden=i!==e.target.selectedIndex);
      this.update();
    });
    this.shadowRoot.addEventListener("input", e => {
      if (["intake","tail","post-dose","ml"].includes(e.target.id)) this.update();
      if (e.target.matches(".pump input")) this.countPumps();
    });
  }
  setConfig(config) {
    for(const key of ["node","prefix"]) {
      if(config[key] && !/^[a-z0-9_]+$/.test(config[key])) throw Error("Use a lowercase node and entity prefix");
    }
    const binding=JSON.stringify([config.device_id,config.node,config.prefix,config.entities]);
    if(this.binding && this.binding!==binding) {
      // Never carry pump quantities, movement settings, or a calibration
      // entry across devices. The event handlers live on the shadow root.
      this.shadowRoot.innerHTML=template;
      this.unit="ml";
      this.runState=this.mapState=undefined;
      this.pumpChosen=false;
    }
    if(this.binding!==binding) {
      this.selected=0;
      this.vials=[];
      this.primeKey=null;
      this.libraryKey=null;
      this.libraryEpoch=0;
      this.libraryBusy=false;
      this.loadRecipes([]);
    }
    this.binding=binding;
    this.config=config;
    this.mapping=null;
    this.tab(Math.max(0,tabs.findIndex(t=>t.toLowerCase()===config.initial_tab)));
    this.update();
  }
  tab(index) {
    if(index===4 && this.tabIndex!==4) this.libraryKey=null;
    this.tabIndex=index;
    this.all("section").forEach((el,i)=>el.hidden=i!==index);
    this.all("[data-tab]").forEach((el,i)=>el.setAttribute("aria-pressed",i===index));
  }
  getCardSize() { return 10; }
  static getConfigElement() { return document.createElement("mastertronic-pi-editor"); }
  static getStubConfig(hass) { return defaultConfig(hass); }
  set hass(hass) {
    if(registryChanged(this,hass)) this.mapping=null;
    this.ha=hass;
    this.update();
  }
  el(id) { return this.shadowRoot.getElementById(id); }
  all(selector) { return [...this.shadowRoot.querySelectorAll(selector)]; }
  cmd(name) { return this.shadowRoot.querySelector(`[data-cmd="${name}"]`); }
  put(id,value) {
    if (this.el(id).textContent !== value) this.el(id).textContent = value;
  }
  error(value) { this.put("error",value); this.el("error").hidden = !value; }
  entity(key) {
    if(this.config.device_id) return this.mapping?.ids[key] || "";
    // Support existing cards with an explicit node and prefix or entity IDs.
    const domain=domainOf(key);
    const override=this.config.entities?.[key];
    if (override) return override;
    const suffix=aliases[key], short=shortNames[key] || suffix;
    const prefix=this.config.prefix;
    if(!prefix) return "";
    const ids=[prefix+"_"+suffix, this.node+"_"+prefix+"_"+suffix,
      this.node+"_"+short, prefix+"_"+short].map(id=>domain+"."+id);
    const available=ids.filter(id=>this.ha.states[id] && this.ha.states[id].state!=="unavailable");
    if (new Set(available).size>1) return ""; // An ambiguous control needs an explicit override.
    return available[0] || ids[0];
  }
  state(key) {
    const raw = this.ha.states[this.entity(key)]?.state;
    return unavailable.has(raw) ? "" : raw;
  }
  number(id, optional=false) {
    const input = this.el(id);
    if (!input.reportValidity()) throw Error("Check the highlighted field.");
    if (!input.value && optional) return 0;
    if (!Number.isFinite(input.valueAsNumber)) throw Error("Enter a value first.");
    return input.valueAsNumber;
  }
  reset() {
    this.all(".pump input").forEach(i=>i.value="");
    this.el("pulses").value="0";
    this.el("d0").selectedIndex=this.el("d1").selectedIndex=0;
    this.countPumps();
  }
  countPumps() {
    const count=this.all(".pump input").filter(i=>i.valueAsNumber>0).length;
    this.cmd("run").textContent=count>1 ? "Run "+count+" pumps" : "Run pump";
  }
  changeUnit(unit) {
    if (this.unit===unit) return;
    this.unit=unit;
    this.reset();
    const timed=unit==="ms";
    this.all("[data-unit]").forEach(b=>b.setAttribute("aria-pressed",b.dataset.unit===unit));
    this.all(".amount input").forEach(i=>{
      i.max=timed ? 60000 : 7; i.step=timed ? 1 : .01;
      i.inputMode=timed ? "numeric" : "decimal";
    });
    this.all(".amount small").forEach(el=>el.textContent=timed ? "ms" : "mL");
    this.el("pulse-row").hidden=!timed;
    this.el("pulse-row").open=false;
    this.put("help", timed ? "Up to 60,000 ms. Sample needs at least 3 ms." : "0.1–7 mL per pump. Leave unused pumps blank.");
  }
  showDirections() {
    if (!this.config || !this.ha) return;
    const i=this.el("axis").selectedIndex;
    const goal=this.el("goal");
    if(goal.dataset.axis!==axes[i]) {
      goal.dataset.axis=axes[i];
      goal.innerHTML=options(positions[i]);
      goal.closest("label").hidden=i===3;
      this.el("volume-field").hidden=i!==3;
    }
    const choices=directions[i];
    const raw=this.state("mapping");
    const direction = raw.includes(" / ") ? raw.split(" / ")[i] :
      raw.split(", ").find(s=>s.startsWith(["X ","Y ","Tray ","Syringe "][i]))?.split(" ")[1];
    const idx=choices.indexOf(direction);
    this.el("mapping").innerHTML=options(["Unverified",...choices]);
    this.el("mapping").selectedIndex=idx+1;
    this.cmd("dir1").textContent=choices[idx] || "Direction 1";
    this.cmd("dir2").textContent=choices[1-idx] || "Direction 2";
    this.mapState=raw;
  }
  libraryMessage(message,failed=false) {
    this.put("library-status",message);
    this.el("library-status").dataset.error=failed;
    this.el("library-status").hidden=!message;
  }
  loadRecipes(recipes,id) {
    this.recipes=recipes;
    const select=this.el("recipe-name");
    select.replaceChildren(...recipes.map(r=>new Option(r.title,r.id)));
    if(recipes.some(r=>r.id===id)) select.value=id;
    const keys=new Set(recipes.flatMap(r=>r.slots));
    this.el("known-ids").replaceChildren(...Array.from(keys,key=>new Option(key,key)));
    this.pickRecipe();
  }
  async libraryCommand(cmd) {
    if(!this.ha || this.preview || !this.node || this.libraryBusy) return;
    const node=this.node, field=this.el("files"), current=this.recipe;
    const epoch=++this.libraryEpoch;
    const bound=()=>field===this.el("files") && epoch===this.libraryEpoch && node===this.node;
    const request=async(operation,recipe_id="",revision="",files="")=>{
      if(!bound()) throw Error("Device changed");
      const reply=await this.ha.callWS({type:"call_service",domain:"esphome",
        service:node+"_recipe_library",service_data:{operation,recipe_id,revision,files},
        return_response:true});
      if(!bound()) throw Error("Device changed");
      const result=reply?.response;
      if(!result?.ok) throw Error(result?.error || "No recipe response from ESP32.");
      return result;
    };
    this.libraryBusy=true;
    this.libraryMessage(cmd==="refresh-library" ? "Loading recipes from ESP32…" : "");
    this.update();
    try {
      if(cmd==="refresh-library") {
        const r=await request("list");
        this.loadRecipes(r.recipes,current?.id);
        this.libraryMessage(r.recipes.length ? "" : "Upload a recipe to get started.");
      } else if(cmd==="read-recipe") {
        const r=await request("read",current.id,current.revision);
        this.el("script").value=r.script;
        this.el("script").hidden=false;
      } else if(cmd==="remove-recipe") {
        if(!current?.uploaded) return;
        const message=current.builtin ? "Restore the built-in version of " : "Remove ";
        if(!window.confirm(message+current.id+".mt? The saved upload will be deleted.")) return;
        const r=await request("remove",current.id,current.revision);
        this.loadRecipes(r.recipes,current.id);
        this.libraryMessage(current.builtin ? "Built-in recipe restored." : "Recipe removed.");
      } else if(cmd==="upload-recipe") {
        const files=Array.from(field.files);
        if(!files.length || files.length>9 || files.some(f=>!f.name.endsWith(".mt") || f.size>6144))
          throw Error("Choose one .mt recipe and up to eight libraries, each at most 6144 bytes.");
        const payload=JSON.stringify(await Promise.all(files.map(async file=>
          ({id:file.name.slice(0,-3),source:await file.text()}))));
        const {candidate,previous,script}=await request("inspect","","",payload);
        const update=previous!=="new";
        if(!window.confirm((update?"Replace ":"Save ")+candidate.id+".mt on the ESP32?\n"+candidate.title+
            (candidate.builtin ? "\nYou can restore the built-in recipe later." : ""))) return;
        const r=await request("save",candidate.id,previous,payload);
        this.loadRecipes(r.recipes,candidate.id);
        if(this.recipe?.revision!==candidate.revision) throw Error("Check the saved recipe. Refresh first.");
        field.value="";
        this.el("script").value=script;
        this.el("script").hidden=false;
        this.libraryMessage((update?"Updated ":"Saved ")+candidate.id+".mt on ESP32.");
      }
    } catch(error) {
      if(!bound()) return;
      if(cmd==="refresh-library") this.loadRecipes([]);
      this.libraryMessage(error.message || "Recipe request failed. Refresh and retry.",true);
    } finally {
      if(bound()) { this.libraryBusy=false; this.update(); }
    }
  }
  pickRecipe() {
    this.recipe=this.recipes[this.el("recipe-name").selectedIndex];
    const r=this.recipe;
    this.el("script").hidden=true;
    this.el("script").value="";
    this.put("recipe-origin",r ? (r.uploaded ? "Uploaded" : "Built-in")+" · ESP32" : "");
    this.put("recipe-file",r ? r.id+".mt" : "ESP32 recipes");
    this.put("recipe-startup",r?.startup || "");
    this.el("recipe-startup").hidden=!r?.startup;
    this.cmd("remove-recipe").hidden=!r?.uploaded;
    this.cmd("remove-recipe").textContent=r?.builtin ? "Restore original" : "Remove";
    this.libraryMessage("");
    this.el("reagent-picks").replaceChildren(...(r?.slots || []).map(key=>{
      const b=document.createElement("button");
      b.dataset.reagent=key;
      b.textContent=key;
      return b;
    }));
    this.el("verified").checked=false;
    this.stockKey=null;
  }
  selectVial(i) {
    this.selected=i;
    const v=this.vials[i];
    this.el("reagent").value=v?.id || "";
    this.el("stock").value=v?.id ? v.ml : "";
    this.all("[data-vial]").forEach((b,j)=>b.setAttribute("aria-pressed",i===j));
    this.cmd("save-vial").textContent="Save vial "+(i+1);
    this.cmd("clear-vial").disabled=this.cmd("save-vial").disabled || !v?.id;
  }
  showTests(armed) {
    const timings=this.state("prime");
    const i=this.el("line").selectedIndex;
    const saved=/^\d+,\d+,\d+,\d+$/.test(timings) ? timings.split(",").map(Number) : [];
    const intake=saved[2*i],tail=saved[2*i+1];
    if(this.primeKey!==timings+"-"+i) {
      this.primeKey=timings+"-"+i;
      this.el("intake").value=intake ? intake/1000 : "";
      this.el("tail").value=intake ? tail/1000 : "";
      this.el("post-dose").value="";
      this.el("verified").checked=false;
    }
    this.cmd("save-prime").disabled ||= !saved.length;
    const changed=!intake || this.el("intake").valueAsNumber!==intake/1000 ||
      this.el("tail").valueAsNumber!==tail/1000;
    this.put("timing",intake ? (i ? "A " : "Sample ")+intake/1000+" s · "+(i ? "B " : "C ")+
        (intake+tail)/1000+" s"+(changed ? " · Unsaved changes" : "") :
        saved.length ? "Set intake and extra drain for this line." : "Line settings unavailable");
    this.cmd("prime").disabled ||= changed;
    this.cmd("prime-dose").disabled ||= changed || !this.el("post-dose").value;
    const raw=this.state("vials"), drawing=this.state("status")==="Recipe running";
    const flag=drawing ? "Drawing" : "Check";
    const result=this.state("recipe");
    this.put("recipe-info",result || "Recipe support unavailable");
    if(this.stockKey!==raw+flag) {
      this.stockKey=raw+flag;
      const previous=this.vials?.[this.selected];
      this.vials=inventory(raw);
      this.el("verified").checked=false;
      this.el("vial-grid").replaceChildren(...this.vials.map((v,index)=>{
        const b=document.createElement("button"), name=document.createElement("strong"), amount=document.createElement("small");
        b.dataset.vial=index;
        name.textContent=(index+1)+" · "+(v.id || "—");
        amount.textContent=v.id ? (v.pending ? flag+" · " : "")+v.ml+" mL" : "Empty";
        b.dataset.flag=!!v.pending;
        b.append(name,amount);
        return b;
      }));
      this.el("supplies").replaceChildren(...(this.recipe?.slots || []).map(key=>{
        const entry=document.createElement("div"), name=document.createElement("strong"), value=document.createElement("span");
        const index=this.vials.findIndex(v=>v.id===key), row=this.vials[index];
        name.textContent=key;
        value.textContent=row ? "Vial "+(index+1)+" · "+row.ml+" mL"+(row.pending ? " · "+flag : "") : "Not assigned";
        entry.className="row";
        entry.append(name,value);
        return entry;
      }));
      const index=this.selected ?? 0;
      if(!previous || JSON.stringify(previous)!==JSON.stringify(this.vials[index])) this.selectVial(index);
      else this.all("[data-vial]").forEach((b,j)=>b.setAttribute("aria-pressed",index===j));
    }
    const selected=this.vials[this.selected];
    this.all("[data-reagent]").forEach(b=>b.disabled=armed || !selected || this.vials.some(v=>v.id===b.dataset.reagent));
    this.el("reagent-picks").hidden=this.all("[data-reagent]").every(b=>b.disabled);
    this.put("vial-note",!this.vials.length ? "Vial data unavailable" :
      (armed ? "Disable motion to edit vial " : "Editing vial ")+(this.selected+1)+
      (selected?.pending && !drawing ? " · Check actual volume before saving." : ""));
    this.cmd("save-vial").disabled ||= !selected;
    this.cmd("clear-vial").disabled ||= !selected?.id;
    const locked=this.libraryBusy || this.pending;
    this.el("recipe-name").disabled=locked || !this.recipe;
    this.el("files").disabled=locked || armed || !!this.preview;
    this.cmd("refresh-library").disabled ||= locked;
    this.cmd("read-recipe").disabled ||= locked || !this.recipe;
    this.cmd("remove-recipe").disabled ||= locked || !this.recipe?.uploaded;
    this.cmd("upload-recipe").disabled ||= locked || !this.el("files").files.length;
    this.cmd("check-recipe").disabled ||= locked || !result || !this.recipe;
    this.cmd("run-recipe").disabled ||= locked || !result || !this.recipe || !this.el("verified").checked;
  }
  update() {
    if (!this.config || !this.ha) return;
    const device=this.config.device_id;
    if(device) this.mapping ??= resolveDevice(this.ha,this.config);
    this.node=device ? this.mapping.node : this.config.node;
    this.put("board-title",this.config.title || (device ? deviceName(this.ha,device) : this.node || "Select a device"));
    const state=k=>this.state(k);
    const connected=this.ha.connected!==false && !!state("link");
    const online=connected && state("link")==="on";
    const armed=state("enable")==="on";
    const fault=state("fault"), status=state("status"), test=state("test");
    const dry=state("leak")==="off";
    const stop=this.ha.states[this.entity("stop")];
    const canStop=connected && !!stop && stop.state!=="unavailable";
    const boot=state("boot")==="on";
    const maintenance=boot || /^(MCU - |Entering bootloader|Restarting MCU|Bootloader ready|Firmware verified)/.test(status);
    const missing=["link","enable","stop","status","fault","leak","active"].filter(k=>!this.entity(k));
    const ok=online && canStop && dry && fault==="None" && !maintenance && !missing.length &&
      !!this.node && ["on","off"].includes(state("enable"));
    const active=state("active");
    const free=ok && active==="Off";
    const idle=free && ["Ready","Disarmed"].includes(status);
    const ready=idle && armed && status==="Ready";
    this.put("status",connected ? (status || "Waiting for board") : "Offline");
    this.el("status").dataset.state=maintenance ? "" : !ok ? "alarm" : armed ? "active" : "";
    this.put("boot-status",status || "Offline");
    const programming=/^(Entering bootloader|Restarting MCU|MCU - (checking|uploading|rechecking|prepared|writing|body|vector|verifying))$/.test(status);
    const canReset=connected && state("enable")==="off" && !!state("boot") && !programming && !this.pending &&
                   (maintenance || !online || idle);
    this.cmd("boot").disabled=!canReset;
    this.cmd("boot").textContent=boot ? "Leave bootloader" : "Enter bootloader";
    this.cmd("reset-mcu").disabled=!canReset || !this.ha.states[this.entity("reset")];
    const checking=status==="Checking stop" && fault==="Axis protection";
    const detail=fault==="Axis protection" && state("movement").includes(" - ") ? state("movement") : fault;
    const warning = !device && !this.config.prefix && !this.config.entities ? "Edit this card and select your ESPHome device." :
      missing.length ? "Check entity mapping for "+missing.map(k=>roles[k]).join(", ")+"." :
      !connected ? "Check the ESPHome connection and card entity IDs." :
      !this.node ? "Select the matching ESPHome actions in the card editor." :
      maintenance ? "" :
      !online ? "Board offline. Check outputs before reconnecting." :
      !canStop ? "Check the Emergency Stop entity ID." : !dry ? "Check the leak sensor." :
      fault!=="None" && !checking ? detail || "Waiting for fault status" : "";
    this.put("warning",warning);
    this.el("warning").hidden=!warning;
    this.el("recover").hidden=!connected || online || maintenance;
    this.el("clear").hidden=!online || !dry || armed || checking || !fault || fault==="None";
    this.cmd("stop").disabled=!canStop;
    const testReady=/Run step|select direction/.test(test);
    const canArm=free && (idle || testReady) && state("enable")==="off";
    this.el("enable").disabled=armed ? !connected : !canArm || this.pending;
    this.el("enable").dataset.on=armed;
    this.put("enable",armed ? "Disable motion" : "Enable motion");
    this.el("locked-hint").hidden=!armed || [0,3].includes(this.el("setup").selectedIndex);
    this.put("result",state("result") || "—");
    this.put("sensor",state("sensor") || "No reading");
    const readings = state("rgb").match(/^D (\d+) R (\d+) G (\d+) B (\d+)$/);
    for(let i=0;i<4;i++) this.put("rgb"+i,readings?.[i+1] ?? "—");
    const net=readings ? readings.slice(2).map(n=>Number(n)-Number(readings[1])) : [];
    const referenceOK=!!readings && net.every(n=>n>0) && !readings.slice(1).includes("65535");
    this.put("net",readings ? "R "+net[0]+"   ·   G "+net[1]+"   ·   B "+net[2] : "No complete scan");
    this.el("save-hint").hidden=!referenceOK || !armed;
    const contacts=state("contacts");
    this.el("jog-ms").max=/500 ms/.test(contacts) ? 500 : 100;
    const depth=needleState(contacts);
    this.put("contacts",depth?.summary || contacts);
    this.put("patterns",depth?.summary || contacts);
    this.put("movement",state("movement"));
    const ml=state("ml"), adc=state("adc");
    const volume=ml && Number.isFinite(Number(ml))
      ? Number(ml).toLocaleString(this.ha.locale?.language || this.ha.language || navigator.language,
          {minimumFractionDigits:2,maximumFractionDigits:3})+" mL"
      : adc && Number.isInteger(Number(adc)) ? "Check zero and reference" : "No ADC reading";
    const position=volume+" · ADC "+(adc && Number.isInteger(Number(adc)) ? Number(adc) : "—");
    this.put("position",position);
    this.put("syringe",position);
    this.put("test",test);
    this.put("rates",state("rates")+" · Sample in pulses/mL, A–C in ms/mL");
    this.put("frequency",state("rates"));
    if(this.mapState!==state("mapping")) this.showDirections();
    // One sensor contains up to four independent deliveries. A v9 device
    // sends just one entry, which uses the same format.
    const deliveries=state("run").split(" | ");
    const runs=pumps.map((name,i)=>deliveries.find(s=>
      (i===0 ? /^Sample pump [1-9]\d* pulses$/ : /^Pump [ABC] [1-9]\d* ms$/).test(s) &&
      s.startsWith(name+" ")));
    const picker=this.el("pump"), first=runs.findIndex(Boolean);
    if(!this.pumpChosen && first>=0) {
      picker.selectedIndex=first;
      this.pumpChosen=true;
    }
    const pump=picker.selectedIndex, run=runs[pump];
    const key=pump+"|"+(run || "");
    if(this.runState!==key) {
      this.runState=key;
      this.el("ml").value="";
    }
    this.put("calibration",run || "No completed delivery for "+pumps[pump]);
    const gates={any:true,online, idle, locked:idle && !armed, motion:ready, channel:online,
      "test-run":free && armed && test.includes("Run step"),
      "test-axis":free && armed && test.includes("select direction"),
      "test-check":free && test.includes("Confirm movement"),
      "test-skip":free && (testReady || test.includes("Confirm movement"))};
    this.all("[data-gate]").forEach(b=>{
      const gate=b.dataset.gate;
      b.disabled=!gates[gate] || (this.pending && !["channel","online","any"].includes(gate));
    });
    if (!this.node) this.all("[data-gate]").forEach(b=>b.disabled=true);
    this.cmd("move").disabled ||= !this.ha.services?.esphome?.[this.node+"_move_to"];
    const axis=axes[this.el("axis").selectedIndex];
    const down=contacts.match(/ \/ Down: ([^/]+)/)?.[1].trim();
    const raised=/\bY0\b/.test(contacts) && down!=="Move Y home first" && down!=="Reached";
    const point=this.el("point").selectedIndex;
    const label=depth?.index>=0 ? "Save Y down · "+depth.station : "Save Y depth";
    const help=!depth ? "Saving Y depth requires the updated ESP32 and mainboard." :
      active!=="Off" ? "Wait for the move to finish." :
      !raised && (!Number.isFinite(depth.value) || depth.index<0) ? "Move Y to Home, then select an X station." :
      depth.station==="Unindexed" ? "Select a carousel vial before lowering Y." :
      depth.index<0 ? "Move X to Vial, Rinse or Chamber first." :
      !depth.valid ? "Use Manual jog to lower Y. Make fine adjustments with short taps." :
      armed ? "Disable motion to save this depth for "+depth.station+"." :
      "Only the "+depth.station+" depth will change.";
    for (const id of ["jog-depth","setup-depth"]) {
      this.el(id).hidden=!depth || (id==="jog-depth" ? axis!=="y" : point!==6);
      if (!depth) continue;
      this.put(id+"-live",(depth.index>=0 ? depth.station+" · " : "")+
        (Number.isFinite(depth.value) ? depth.value : "—"));
      depth.saved.forEach((value,i)=>{
        this.put(id+"-"+i,value ? String(value) : "Factory");
        this.el(id+"-"+i).parentElement.dataset.current=depth.index===i;
      });
    }
    this.el("depth-help").hidden=axis!=="y" || !depth;
    this.put("depth-help",help);
    this.cmd("depth").hidden=axis!=="y" || !depth?.valid;
    this.cmd("depth").disabled ||= !depth?.valid;
    this.cmd("depth").textContent=label;
    this.cmd("point").textContent=point===6 ? label : "Save position";
    this.cmd("point").disabled ||= (point===6 && !depth?.valid) || (point===1 && !raised);
    this.put("point-note",point===6 ? help : "Save a contact pattern for diagnostics. Choose Y down to save the depth at this station.");
    if(!raised && / (X|Carousel) - .*select direction/.test(test)) {
      this.cmd("test1").disabled=this.cmd("test2").disabled=true;
      this.put("test",test.split(" - ")[0]+" - Skip or abort and move Y to Home.");
    }
    const lateral=axis==="x" || axis==="tray";
    let hint={
      x:"X finds home before moving to a station.",
      y:"Raise the needle to its home sensor.",
      tray:"Home aligns with vial 1.",
      syringe:"Enter the final volume. Use 0 to empty the syringe."
    }[axis];
    if(lateral && !raised) {
      for(const key of ["move","dir1","dir2"]) this.cmd(key).disabled=true;
      hint="Move Y to Home before moving X or the carousel.";
    }
    if(axis==="y" && this.el("goal").selectedIndex===1) {
      const station=raised && ["Vial","Rinse","Chamber"].includes(down);
      this.cmd("move").disabled ||= !station;
      const saved=depth?.saved[stations.indexOf(down)];
      hint=station ? "Lower at "+down+(saved ? " to "+saved+" pulses" : " to factory depth")+". X and the carousel stay locked until Y is raised."
        : !raised ? "Move Y to Home before lowering again."
        : down || "Down requires updated ESP32 and mainboard firmware.";
    }
    this.put("goal-note",hint);
    this.cmd("rgb").disabled ||= !this.entity("scan");
    this.cmd("calibrate").disabled ||= !run || !this.el("ml").validity.valid;
    this.cmd("baseline").disabled ||= !referenceOK;
    if(this.el("color").selectedIndex) this.cmd("sample").disabled ||= !ready;
    else this.cmd("led").disabled=true;
    const running=pumps.map(p=>active.toLowerCase().includes(p.toLowerCase()+(p==="Sample"?" pump":"")));
    this.el("channels").hidden=!online || !running.some(Boolean);
    this.put("running",active);
    running.forEach((v,i)=>this.cmd("stop-"+i).hidden=!v);
    this.showTests(armed);
    if(!connected || !online || (this.libraryKey && this.node!==this.libraryKey)) {
      this.libraryKey=null;
      if(this.libraryBusy || this.recipe) {
        ++this.libraryEpoch;
        this.libraryBusy=false;
        this.loadRecipes([]);
      }
    }
    if(this.tabIndex===4 && online && this.node && !this.preview && !this.libraryBusy &&
       this.libraryKey!==this.node) {
      this.libraryKey=this.node;
      this.libraryCommand("refresh-library");
    }
    if(this.preview) this.all("[data-cmd]").forEach(b=>b.disabled=true);
  }
  async clickButton(data) {
    this.error("");
    if(data.tab!==undefined) {
      this.tab(Number(data.tab));
      this.update();
      return;
    }
    if(data.unit) return this.changeUnit(data.unit);
    const cmd=data.cmd;
    if(cmd==="reset") return this.reset();
    if(!this.ha || !this.config || this.preview || this.ha.connected===false) return;
    if(["refresh-library","read-recipe","remove-recipe","upload-recipe"].includes(cmd))
      return this.libraryCommand(cmd);
    const send=(domain,action,args)=>{
      if(domain!=="esphome" && !this.ha.states[args.entity_id]) throw Error("Check card entity IDs.");
      return this.ha.callService(domain,action,args);
    };
    const press=key=>send("button","press",{entity_id:this.entity(key)});
    const action=(key,args)=>{
      const service=this.node+"_"+key;
      if(!this.node || (this.config.device_id && !this.ha.services?.esphome?.[service]))
        throw Error("Check ESPHome actions in the card editor.");
      return send("esphome",service,args);
    };
    // Stop requests never wait for the UI busy flag.
    if(cmd==="stop") return press("stop");
    if(cmd.startsWith("stop-")) return action("stop_channel",{channel:names[Number(cmd.slice(-1))]});
    if(cmd==="abort") return action("self_test",{operation:"abort",duration_ms:0});
    const disarm=cmd==="arm" && this.state("enable")==="on";
    if(this.pending && !disarm) return;
    this.pending=true;
    this.update();
    const idx=id=>this.el(id).selectedIndex;
    const number=id=>this.number(id);
    try {
      if(cmd==="arm") await send("switch",disarm ? "turn_off":"turn_on",{entity_id:this.entity("enable")});
      else if(cmd==="save-prime" || cmd==="prime" || cmd==="prime-dose") {
        const line=idx("line") ? "ro" : "tank";
        if(cmd==="save-prime") {
          const intake_ms=Math.round(number("intake")*1000),tail_ms=Math.round(number("tail")*1000);
          if(intake_ms+tail_ms>60000) throw Error("Intake plus extra drain must be at most 60 s.");
          await action("save_prime",{line,intake_ms,tail_ms});
        } else await action("prime_line",{line,dose_ml:cmd==="prime-dose" ? number("post-dose") : 0});
      } else if(cmd==="save-vial" || cmd==="clear-vial") {
        const slot=this.selected+1, clear=cmd==="clear-vial", prev=this.vials[this.selected];
        const reagent=clear ? "" : this.el("reagent").value.trim();
        if(!clear && !/^[a-z][a-z0-9_]{0,11}$/.test(reagent)) throw Error("Enter a lowercase reagent ID.");
        if(reagent && this.vials.some((v,i)=>i!==this.selected && v.id===reagent))
          throw Error("Reagent already assigned to another vial.");
        const remaining_ml=clear ? 0 : number("stock");
        if(prev.id && (prev.pending || prev.id!==reagent) && !window.confirm("Replace inventory for vial "+slot+"?")) return;
        await action("set_vial",{slot,reagent,remaining_ml});
      } else if(cmd==="check-recipe" || cmd==="run-recipe") {
        const run=cmd==="run-recipe";
        if(run && (!this.el("verified").checked ||
            !window.confirm("Start "+this.recipe.title+" now? This moves the needle and runs the script."))) return;
        if(run) this.el("verified").checked=false;
        await action("water_test",{mode:run?"run":"check",recipe_id:this.recipe.id,
          revision:this.recipe.revision,pumps_verified:run});
      }
      else if(cmd==="boot" || cmd==="reset-mcu") {
        const boot=this.state("boot")==="on";
        const target=(cmd==="boot" ? !boot : boot) ? "bootloader" : "application";
        if(!window.confirm("Reset the mainboard into the "+target+"?")) return;
        if(cmd==="boot") await send("switch",boot ? "turn_off":"turn_on",{entity_id:this.entity("boot")});
        else await press("reset");
      }
      else if(cmd==="recover" || cmd==="clear") await press(cmd);
      else if(cmd==="rgb") await press("scan");
      else if(cmd==="run") {
        const [sample,a,b,c]=pumps.map((_,i)=>this.number("p"+i,true));
        if(!sample && !a && !b && !c) throw Error("Enter an amount for at least one pump.");
        if(this.unit==="ml" && [sample,a,b,c].some(n=>n>0 && n<.1)) throw Error("Minimum volume is 0.1 mL.");
        if(this.unit==="ms" && sample && sample<3) throw Error("Sample needs at least 3 ms.");
        const pulses=this.unit==="ms" ? number("pulses") : 0;
        if(pulses && !sample) throw Error("Set the sample duration or clear the pulse target.");
        await action("pump_group",{unit:this.unit,sample,a,b,c,pulses,
          reverse_sample:!!sample && idx("d0")===1,reverse_a:!!a && idx("d1")===1});
      } else if(cmd==="move") {
        const axis=axes[idx("axis")], goal=idx("goal");
        const target=axis==="syringe" ? "volume" : axis==="y" && goal ? "down" : axis==="tray" && goal ? "vial" :
          ["home","vial","rinse","chamber"][goal];
        const value=axis==="syringe" ? number("goal-ml") : axis==="tray" ? goal : 0;
        await action("move_to",{axis,target,value});
      } else if(cmd==="dir1" || cmd==="dir2") {
        await action("jog",{axis:axes[idx("axis")],direction:cmd==="dir1" ? 1:2,duration_ms:number("jog-ms")});
      } else if(cmd==="mix") await action("mix",{speed:number("speed"),duration_ms:number("mix-ms")});
      else if(cmd==="mapping") await action("configure",{setting:axes[idx("axis")],value:idx("mapping")});
      else if(cmd==="hz") await action("configure",{setting:"hz",value:number("hz")});
      else if(cmd==="led" || cmd==="sample")
        await action("light",{color:this.el("color").value.toLowerCase(),duration_ms:cmd==="led" ? 3000:0});
      else if(cmd==="calibrate") await action("calibrate_pump",{pump:names[idx("pump")],collected_ml:number("ml")});
      else if(cmd==="depth" || (cmd==="point" && idx("point")===6)) {
        const depth=needleState(this.state("contacts"));
        if(!depth?.valid || this.state("enable")!=="off") throw Error("Check Y depth and disable motion first.");
        await action("save_reference",{point:"y_down_"+depth.station.toLowerCase(),volume_ml:0});
      } else if(["zero","point","syringe","baseline"].includes(cmd)) {
        const points=["x_home","y_raised","tray_home","vial","rinse","chamber"];
        const point=cmd==="point" ? points[idx("point")] : cmd==="baseline" ? "optical" : cmd;
        await action("save_reference",{point,volume_ml:cmd==="syringe" ? number("known") : 0});
      } else if(cmd==="display" || cmd==="auto") {
        const top=cmd==="display"?this.el("top").value:"", bottom=cmd==="display"?this.el("bottom").value:"";
        if(cmd==="display" && !(top || bottom)) throw Error("Enter at least one line.");
        await action("display",{top,bottom});
      } else {
        const operation=({begin:"begin",step:"run",test1:"dir1",test2:"dir2",confirm:"confirm",skip:"skip"})[cmd];
        if(operation) await action("self_test",{operation,duration_ms:30});
      }
    } finally {
      clearTimeout(this.release);
      this.release=setTimeout(()=>{ this.pending=false; this.update(); },500);
    }
  }
}

if (!customElements.get("mastertronic-pi-editor")) {
  customElements.define("mastertronic-pi-editor", MastertronicPiEditor);
}
if (!customElements.get("mastertronic-pi-card")) {
  customElements.define("mastertronic-pi-card", MastertronicPiCard);
  window.customCards = window.customCards || [];
  window.customCards.push({type:"mastertronic-pi-card",name:"Mastertronic Pi",description:"Water tests, vials, pumps, motion and optics"});
}
