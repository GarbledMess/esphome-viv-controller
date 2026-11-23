#pragma once
// Self-contained schedule editor + graphs page served at /schedule.
// No external resources: works with no internet.

namespace esphome {
namespace reptile_schedule {

static const char SCHEDULE_HTML[] = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Reptile thermostat – schedules</title>
<style>
:root{--bg:#f6f5f2;--card:#fff;--ink:#22231f;--mute:#6d6e66;--line:#dcdad3;--acc:#3f6b4f;--warn:#b5532f;--cool:#3d6b9e}
@media(prefers-color-scheme:dark){:root{--bg:#171816;--card:#21231f;--ink:#e9e8e2;--mute:#9a9b92;--line:#373833;--acc:#7fb08f;--warn:#e0855f;--cool:#7ea6d6}}
*{box-sizing:border-box}body{margin:0;font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif;background:var(--bg);color:var(--ink)}
header{display:flex;align-items:center;gap:16px;padding:14px 20px;border-bottom:1px solid var(--line);flex-wrap:wrap}
header h1{font-size:18px;margin:0;font-weight:600}header .sp{flex:1}a{color:var(--acc)}
.st{color:var(--mute);font-size:13px}.bad{color:var(--warn);font-weight:600}
main{max-width:1100px;margin:0 auto;padding:16px}
.tabs{display:flex;gap:6px;margin-bottom:14px;flex-wrap:wrap}
.tabs button{border:1px solid var(--line);background:var(--card);color:var(--ink);padding:7px 14px;border-radius:8px;cursor:pointer;font:inherit}
.tabs button.on{background:var(--acc);color:#fff;border-color:var(--acc)}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;margin-bottom:16px}
.card h2{font-size:15px;margin:0 0 10px;font-weight:600}
.kpis{display:flex;gap:28px;flex-wrap:wrap;margin-bottom:6px}.kpi b{display:block;font-size:24px;font-weight:600}.kpi span{color:var(--mute);font-size:12px}
canvas{width:100%;height:260px;display:block}
table{border-collapse:collapse;width:100%}th,td{text-align:left;padding:6px 6px;border-bottom:1px solid var(--line)}th{font-size:12px;color:var(--mute);font-weight:500}
input,select{font:inherit;padding:5px 6px;border:1px solid var(--line);border-radius:6px;background:var(--bg);color:var(--ink)}
input[type=number]{width:82px}
.btns{display:flex;gap:8px;margin-top:12px;flex-wrap:wrap;align-items:center}
.btn{border:1px solid var(--line);background:var(--card);color:var(--ink);padding:7px 14px;border-radius:8px;cursor:pointer;font:inherit}
.btn.pri{background:var(--acc);border-color:var(--acc);color:#fff}.btn.x{padding:4px 9px;color:var(--warn)}
.legend{display:flex;gap:16px;flex-wrap:wrap;font-size:12px;color:var(--mute);margin-top:6px}
.legend i{display:inline-block;width:18px;height:3px;vertical-align:middle;margin-right:5px}
.msg{font-size:13px}.help{font-size:12px;color:var(--mute);margin-top:8px}
.jg{display:grid;grid-template-columns:repeat(auto-fill,minmax(300px,1fr));gap:10px 18px}
.jg label,label.wide{display:flex;flex-direction:column;gap:4px;font-size:12px;color:var(--mute)}.jg label>span{display:flex;gap:6px;align-items:center;flex-wrap:wrap}
.jg label.wide{grid-column:1/-1}.jg small{font-size:11px}textarea{font:inherit;padding:5px 6px;border:1px solid var(--line);border-radius:6px;background:var(--bg);color:var(--ink)}
.on{color:var(--acc);font-weight:600}.err{color:var(--warn)}
</style></head><body>
<header><h1>Reptile thermostat</h1><span class="st" id="clock"></span><span class="sp"></span>
<a href="/">All settings &amp; controls →</a></header>
<main>
<div class="tabs" id="tabs"></div>
<div class="card"><div class="kpis" id="kpis"></div></div>
<div class="card"><h2>Today: schedule, target and actual</h2><canvas id="cday"></canvas>
<div class="legend"><span><i style="background:var(--acc)"></i>Schedule (edited)</span>
<span><i style="background:var(--warn)"></i>Actual temperature</span>
<span><i style="background:var(--mute)"></i>Recorded target</span>
<span><i style="background:var(--cool);height:1px"></i>Min / max</span></div></div>
<div class="card"><h2>Schedule</h2>
<table><thead><tr><th>From</th><th>Move to (°C)</th><th>Ramp style</th><th>Ramp (min)</th><th></th></tr></thead><tbody id="rows"></tbody></table>
<div class="btns"><button class="btn" id="add">Add point</button><button class="btn" id="copy">Copy to all zones</button>
<span class="sp" style="flex:1"></span><button class="btn" id="revert">Revert</button><button class="btn pri" id="save">Save schedule</button></div>
<div class="msg" id="msg"></div>
<div class="help">Each point means: at this time, start moving to this temperature over the ramp duration, using the ramp style.
Step jumps immediately; smooth is an S-curve; ease-in starts slowly (sunrise-like); ease-out settles gently.
Targets are always kept between the zone's min and max.</div></div>
<div class="card"><h2>Jobs <span class="st">(lights, foggers, rain, watering, fans, alerts…)</span></h2>
<table><thead><tr><th>#</th><th>Job</th><th>Status</th><th>On</th><th></th></tr></thead><tbody id="jobs"></tbody></table>
<div id="jed" style="display:none;margin-top:12px;border-top:1px solid var(--line);padding-top:12px">
<h2 id="jtitle">Job</h2>
<div class="jg">
<label>Name<input id="jn" maxlength="40" placeholder="e.g. Fogger"></label>
<label>Runs<select id="jrun"><option value="window">During a time window</option><option value="times">At set times</option>
<option value="every">Repeatedly, every few minutes</option><option value="when">When a reading crosses a threshold</option><option value="always">All the time</option></select></label>
<label id="lwin">Between<span><input type="time" id="jfrom"> and <input type="time" id="jto"></span><small id="winhint">Leave blank for all day</small></label>
<label id="lat">At (HH:MM, comma separated)<input id="jat" placeholder="08:00, 13:00, 18:30"></label>
<label id="levery">Every (minutes)<input type="number" id="jevery" min="1" max="1440"></label>
<label id="lif">When<span><select id="jsrc"></select> <input id="jha" style="width:230px" placeholder="sensor.room_temperature"> <select id="jop"></select> <input id="jthr" style="width:170px" placeholder="60 or 08:00=70, 20:00=85"></span>
<small id="ifhint">A threshold can change through the day: 08:00=70, 20:00=85 means 70 from 08:00, 85 from 20:00.</small></label>
<label id="lhys">Hysteresis<input type="number" id="jhys" step="0.5" min="0" placeholder="default"></label>
<label id="lfor">Each run lasts<span><input type="number" id="jfor" min="1" step="1"> <select id="jforu"><option value="s">seconds</option><option value="m">minutes</option></select></span>
<small id="forhint"></small></label>
<label>Longest run (min)<input type="number" id="jmax" min="0" step="1" placeholder="no limit"></label>
<label>Rest between runs (min)<input type="number" id="jrest" min="0" step="0.5" placeholder="none"></label>
<label>Switches<select id="jdo"><option value="aux1">Aux relay 1</option><option value="aux2">Aux relay 2</option><option value="aux3">Aux relay 3</option>
<option value="aux4">Aux relay 4</option><option value="ha">Something in Home Assistant</option><option value="sound">Only the buzzer</option></select></label>
<label>Buzzer sound when it starts<input id="jsound" placeholder="none, or chirp, chime, alert, scram, or an RTTTL tune"></label>
<label class="ha">Home Assistant entity<input id="jent" placeholder="switch.viv1_fogger (blank for a notification)"></label>
<label class="ha">Action at start<input id="jstart" placeholder="automatic: homeassistant.turn_on"></label>
<label class="ha">Action at end<input id="jstop" placeholder="automatic: the matching turn_off; none for no action"></label>
<label class="ha">Send a level<select id="jlsrc"><option value="">No: fixed data</option><option value="time">Following the time of day</option></select>
<small>Worked out continuously and sent as {level} whenever it moves by the step, e.g. brightness_pct={level}</small></label>
<label class="ha jl" id="ljlha">Level from entity<input id="jlha" placeholder="sensor.outdoor_temperature"></label>
<label class="ha jl">Level points (input=level, comma separated)<input id="jlpts" placeholder="07:00=0, 08:00=100, 19:00=100, 20:00=0"></label>
<label class="ha jl">Send again when it moves by<input type="number" id="jlstep" min="0.1" step="0.5" placeholder="1"></label>
<label class="ha wide">Data (one key=value per line; {value}, {level}, {name}, {job} and {alarms} are filled in)<textarea id="jdata" rows="3" placeholder="message=Reptiles: {alarms}"></textarea></label>
</div>
<label class="wide" style="display:block;margin-top:10px">As text (what Home Assistant's "Job N" entity holds; edit here if you prefer)
<textarea id="jraw" rows="2" style="width:100%;font-family:ui-monospace,monospace;font-size:12px" maxlength="255"></textarea></label>
<div class="btns"><button class="btn" id="jcancel">Cancel</button><button class="btn" id="jclear">Clear this job</button>
<span class="sp" style="flex:1"></span><span class="msg" id="jmsg"></span><button class="btn pri" id="jsave">Save job</button></div>
<div class="help">Jobs on an aux relay run on the controller itself, with or without Home Assistant: use them for anything that
mustn't be left running (water, foggers). Home Assistant jobs need "Allow the device to perform Home Assistant actions" ticked
for this device in Home Assistant. A job stops if its reading is lost.</div>
</div></div>
<div class="card"><h2>Last 24 hours</h2><canvas id="chist"></canvas>
<div class="legend"><span><i style="background:var(--warn)"></i>Temperature</span><span><i style="background:var(--mute)"></i>Target</span></div>
<canvas id="cout" style="height:150px;margin-top:10px"></canvas><div class="legend" id="outleg"></div></div>
<div class="card"><h2>Long-term history <span class="st">(SD card)</span></h2>
<div class="btns" style="margin:0 0 8px"><select id="lr"><option value="7">Last 7 days</option><option value="30">Last 30 days</option>
<option value="90">Last 90 days (daily min / max)</option><option value="366">Last year (daily min / max)</option></select>
<span class="st" id="longmsg"></span></div>
<canvas id="clong"></canvas><div class="legend" id="longleg"></div>
<h2 style="margin-top:16px">Search the last year</h2>
<div class="btns" style="margin-top:0"><select id="qn"></select><select id="qop"><option value="&gt;">above</option><option value="&lt;">below</option></select>
<input type="number" id="qv" step="0.5" value="40"><button class="btn" id="qgo">Search</button></div>
<div id="qres" class="msg" style="margin-top:8px"></div>
<div class="help">Search reads only each day's summary (one sector per day), then the matching day in full when you open it.</div></div>
<div class="card"><h2>Logging, relays &amp; events</h2>
<div class="kpis" id="sdk"></div>
<table><thead><tr><th>Relay</th><th>State</th><th>Switch-ons</th><th>On-time (h)</th></tr></thead><tbody id="relays"></tbody></table>
<h2 style="margin-top:16px">Log files on the SD card</h2><div id="files" class="msg">–</div>
<h2 style="margin-top:16px">Recent events</h2><div id="events" class="msg" style="font-family:ui-monospace,monospace;font-size:12px;white-space:pre-wrap"></div>
</div>
</main>
<script>
const $=s=>document.querySelector(s);
const COLORS=['#3f6b4f','#b5532f','#3d6b9e','#8a6d1f','#7a4f8f','#2f7f80'];
let S=null,H=null,zone=0,edit=null,dirty=false;
const css=v=>getComputedStyle(document.documentElement).getPropertyValue(v).trim();
const pad=n=>String(n).padStart(2,'0');
const hm=m=>pad(Math.floor(m/60))+':'+pad(m%60);
function ease(s,f){if(f<=0)return 0;if(f>=1)return 1;switch(s){case'step':return 1;case'smooth':return f*f*(3-2*f);
 case'ease-in':return f*f;case'ease-out':return 1-(1-f)*(1-f);default:return f}}
function startVal(P,i,d){const n=P.length,pv=(i-1+n)%n,pp=P[pv];if(d>=n)return pp.t;
 const el=((P[i].m-pp.m)%1440+1440)%1440;if(pp.s=='step'||!pp.r||el>=pp.r)return pp.t;
 const f=startVal(P,pv,d+1);return f+(pp.t-f)*ease(pp.s,el/pp.r)}
function sched(P,m){const n=P.length;if(!n)return NaN;if(n==1)return P[0].t;let k=n-1;
 for(let i=0;i<n;i++)if(P[i].m<=m)k=i;const p=P[k],el=((m-p.m)%1440+1440)%1440;
 if(p.s=='step'||!p.r||el>=p.r)return p.t;const f=startVal(P,k,0);return f+(p.t-f)*ease(p.s,el/p.r)}
function clampT(z,t){if(z.min!=null)t=Math.max(t,z.min);if(z.max!=null)t=Math.min(t,z.max-1);return t}
function sorted(P){return P.slice().sort((a,b)=>a.m-b.m)}
function toStr(P){return sorted(P).map(p=>hm(p.m)+'='+(+p.t).toFixed(1).replace(/\.0$/,'')+'/'+p.s+'/'+(p.r|0)).join(';')}

function chart(cv,o){const dpr=devicePixelRatio||1,W=cv.clientWidth,Hh=cv.clientHeight;cv.width=W*dpr;cv.height=Hh*dpr;
 const g=cv.getContext('2d');g.scale(dpr,dpr);g.clearRect(0,0,W,Hh);const L=44,R=12,T=10,B=24,w=W-L-R,h=Hh-T-B;
 let lo=o.ymin,hi=o.ymax;if(!(hi>lo)){lo=0;hi=1}const X=x=>L+(x-o.xmin)/(o.xmax-o.xmin)*w,Y=y=>T+(1-(y-lo)/(hi-lo))*h;
 g.font='11px system-ui';g.fillStyle=css('--mute');g.strokeStyle=css('--line');g.lineWidth=1;
 const step=o.ystep||niceStep(hi-lo);for(let y=Math.ceil(lo/step)*step;y<=hi+1e-9;y+=step){g.beginPath();g.moveTo(L,Y(y));g.lineTo(L+w,Y(y));g.stroke();
  g.fillText((Math.round(y*10)/10)+(o.unit||''),4,Y(y)+4)}
 for(const t of o.xticks){const tw=g.measureText(t[1]).width;g.fillText(t[1],Math.min(Math.max(X(t[0])-tw/2,L-8),W-tw-2),Hh-6);g.beginPath();g.moveTo(X(t[0]),T+h);g.lineTo(X(t[0]),T+h+4);g.stroke()}
 for(const hl of(o.hlines||[])){if(hl.y==null)continue;g.strokeStyle=hl.c;g.setLineDash([5,4]);g.beginPath();g.moveTo(L,Y(hl.y));g.lineTo(L+w,Y(hl.y));g.stroke();g.setLineDash([])}
 for(const s of o.series){g.strokeStyle=s.c;g.lineWidth=s.w||2;g.setLineDash(s.dash||[]);g.beginPath();let on=false;
  for(const p of s.pts){if(p[1]==null||isNaN(p[1])){on=false;continue}const x=X(p[0]),y=Y(p[1]);on?g.lineTo(x,y):g.moveTo(x,y);on=true}g.stroke();g.setLineDash([])}
 if(o.vline!=null){g.strokeStyle=css('--ink');g.lineWidth=1;g.setLineDash([2,3]);g.beginPath();g.moveTo(X(o.vline),T);g.lineTo(X(o.vline),T+h);g.stroke();g.setLineDash([])}}
function niceStep(r){const s=[0.5,1,2,5,10,20,25,50];for(const v of s)if(r/v<=7)return v;return 100}
function bounds(vals,padv){const v=vals.filter(x=>x!=null&&!isNaN(x));if(!v.length)return[15,35];return[Math.floor(Math.min(...v)-padv),Math.ceil(Math.max(...v)+padv)]}

function renderTabs(){$('#tabs').innerHTML='';S.zones.forEach((z,i)=>{const b=document.createElement('button');b.textContent=z.name;
 if(i==zone)b.className='on';b.onclick=()=>{if(dirty&&!confirm('Discard unsaved changes?'))return;zone=i;edit=null;dirty=false;dayView=false;render()};$('#tabs').appendChild(b)})}
function renderKpis(){const z=S.zones[zone],f=v=>v==null?'–':v.toFixed(1)+' °C';
 $('#kpis').innerHTML=`<div class="kpi"><b>${f(z.temp)}</b><span>Temperature</span></div><div class="kpi"><b>${f(z.target)}</b><span>Current target</span></div>
 <div class="kpi"><b>${f(z.min)}</b><span>Min</span></div><div class="kpi"><b>${f(z.max)}</b><span>Max</span></div>`+
 S.heaters.map(h=>`<div class="kpi"><b>${h.output==null?'–':h.output.toFixed(0)+' %'}</b><span>${h.name}</span></div>`).join('')}
function renderRows(){const tb=$('#rows');tb.innerHTML='';edit.forEach((p,i)=>{const tr=document.createElement('tr');
 tr.innerHTML=`<td><input type="time" value="${hm(p.m)}"></td><td><input type="number" step="0.5" min="5" max="65" value="${p.t}"></td>
 <td><select>${S.styles.map(s=>`<option${s==p.s?' selected':''}>${s}</option>`).join('')}</select></td>
 <td><input type="number" step="5" min="0" max="720" value="${p.r}"></td><td><button class="btn x" title="Remove">✕</button></td>`;
 const [ti,te,st,ra]=tr.querySelectorAll('input,select');
 ti.onchange=()=>{const[a,b]=ti.value.split(':');p.m=(+a)*60+(+b);changed()};te.oninput=()=>{p.t=parseFloat(te.value);changed()};
 st.onchange=()=>{p.s=st.value;changed()};ra.oninput=()=>{p.r=parseInt(ra.value)||0;changed()};
 tr.querySelector('.x').onclick=()=>{if(edit.length<=1)return;edit.splice(i,1);changed();renderRows()};tb.appendChild(tr)})}
function changed(){dirty=true;$('#msg').textContent='Unsaved changes';drawDay()}
function drawDay(){const z=S.zones[zone],P=sorted(edit.filter(p=>!isNaN(p.t))),pts=[];for(let m=0;m<=1440;m+=5)pts.push([m,clampT(z,sched(P,m%1440))]);
 const today=[],rec=[];if(H){const d0=new Date();d0.setHours(0,0,0,0);const t0=d0/1000,ti=zone*2;
  for(const r of H.rows){if(!r[0]||r[0]<t0)continue;const m=(r[0]-t0)/60;today.push([m,r[1+ti]]);rec.push([m,r[2+ti]])}}
 const [lo,hi]=bounds(pts.map(p=>p[1]).concat(today.map(p=>p[1]),[z.min,z.max]),1);
 chart($('#cday'),{xmin:0,xmax:1440,ymin:lo,ymax:hi,unit:'°',xticks:[0,180,360,540,720,900,1080,1260,1440].map(m=>[m,hm(m%1440)]),
  hlines:[{y:z.min,c:css('--cool')},{y:z.max,c:css('--cool')}],
  series:[{pts:rec,c:css('--mute'),w:1.5,dash:[4,3]},{pts:today,c:css('--warn'),w:2},{pts,c:css('--acc'),w:2.5}],vline:S.valid?S.now:null})}
function drawHist(){if(!H||!H.rows.length){chart($('#chist'),{xmin:0,xmax:1,ymin:15,ymax:35,xticks:[],series:[]});return}
 const rows=H.rows.filter(r=>r[0]),ti=zone*2;if(!rows.length)return;const x0=rows[0][0],x1=rows[rows.length-1][0]||x0+1;
 const tick=[];for(let t=Math.ceil(x0/10800)*10800;t<=x1;t+=10800){const d=new Date(t*1000);tick.push([t,pad(d.getHours())+':00'])}
 const tp=rows.map(r=>[r[0],r[1+ti]]),tg=rows.map(r=>[r[0],r[2+ti]]);const[lo,hi]=bounds(tp.map(p=>p[1]).concat(tg.map(p=>p[1])),1);
 chart($('#chist'),{xmin:x0,xmax:Math.max(x1,x0+1),ymin:lo,ymax:hi,unit:'°',xticks:tick,series:[{pts:tg,c:css('--mute'),w:1.5,dash:[4,3]},{pts:tp,c:css('--warn'),w:2}]});
 const nz=S.zones.length*2,outs=S.heaters.map((h,i)=>({pts:rows.map(r=>[r[0],r[1+nz+i]]),c:COLORS[i%COLORS.length],w:1.6}));
 chart($('#cout'),{xmin:x0,xmax:Math.max(x1,x0+1),ymin:0,ymax:100,ystep:25,unit:'%',xticks:tick,series:outs});
 $('#outleg').innerHTML=S.heaters.map((h,i)=>`<span><i style="background:${COLORS[i%COLORS.length]}"></i>${h.name} output</span>`).join('')}
function renderLog(){if(!S.sd)return;const sd=S.sd;
 $('#sdk').innerHTML=`<div class="kpi"><b class="${sd.present?'':'bad'}">${sd.present?'Inserted':'No card'}</b><span>SD card</span></div>`+
 (sd.present?`<div class="kpi"><b>${sd.free_mb==null?'–':(sd.free_mb/1024).toFixed(1)+' GB'}</b><span>Free of ${sd.total_mb==null?'–':(sd.total_mb/1024).toFixed(1)+' GB'}</span></div>`:'')+
 `<div class="kpi"><b>${sd.dropped}</b><span>Records dropped</span></div>`;
 $('#relays').innerHTML=(S.relays||[]).map(r=>`<tr><td>${r.name}</td><td>${r.on?'On':'Off'}</td><td>${r.count}</td><td>${r.hours==null?'–':r.hours.toFixed(1)}</td></tr>`).join('');
 $('#events').textContent=(S.events||[]).join('\n')||'–'}
async function loadFiles(){try{const j=await(await fetch('/api/logs')).json();const f=j.files.sort((a,b)=>b.name.localeCompare(a.name));
 $('#files').innerHTML=f.length?f.map(x=>{const u='/logs?f='+encodeURIComponent(x.name),kb=`<span class="st">${(x.size/1024).toFixed(0)} kB</span>`;
 return x.name.endsWith('.rlg')?`${x.name} – <a href="${u}&fmt=csv">CSV</a> · <a href="${u}">raw</a> ${kb}`:`<a href="${u}">${x.name}</a> ${kb}`}).join('<br>'):
 (S&&S.sd&&S.sd.present?'No files yet':'Insert a microSD card to keep long-term logs')}catch(e){}}
function render(){setTimeout(loadLong,0);renderLog();renderTabs();renderKpis();if(!edit){edit=S.zones[zone].points.map(p=>({...p}));renderRows()}drawDay();drawHist();
 $('#clock').innerHTML=S.valid?'Device time '+hm(Math.floor(S.now)):'<span class="bad">Clock not set – night (coolest) targets in use</span>'}
async function loadState(){try{S=await(await fetch('/api/state')).json();render()}catch(e){$('#clock').innerHTML='<span class="bad">Offline</span>'}}
async function loadHist(){try{H=await(await fetch('/api/history?step=5')).json();if(S){drawDay();drawHist()}}catch(e){}}
$('#add').onclick=()=>{if(edit.length>=12){$('#msg').textContent='Maximum 12 points';return}const last=sorted(edit).pop();
 edit.push({m:last?(last.m+60)%1440:720,t:last?last.t:28,s:'smooth',r:60});changed();renderRows()};
$('#revert').onclick=()=>{edit=null;dirty=false;$('#msg').textContent='';render()};
async function post(z,s){const r=await fetch('/api/schedule',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},
 body:'zone='+(z+1)+'&s='+encodeURIComponent(s)});return r.ok}
$('#save').onclick=async()=>{const s=toStr(edit);if(new Set(edit.map(p=>p.m)).size!=edit.length){$('#msg').textContent='Two points share the same time';return}
 $('#msg').textContent='Saving…';if(await post(zone,s)){dirty=false;$('#msg').textContent='Saved';edit=null;setTimeout(loadState,800)}
 else $('#msg').textContent='Rejected: check times, temperatures (5–65 °C) and ramps (0–720 min)'};
$('#copy').onclick=async()=>{if(!confirm('Copy this schedule to every zone?'))return;const s=toStr(edit);let ok=true;
 for(let i=0;i<S.zones.length;i++)ok=await post(i,s)&&ok;$('#msg').textContent=ok?'Copied to all zones':'Some zones rejected the schedule';dirty=false;edit=null;setTimeout(loadState,800)};

// ---- Long-term history and search (SD card) ----
const MON=['Jan','Feb','Mar','Apr','May','Jun','Jul','Aug','Sep','Oct','Nov','Dec'];
let LN=null,longKey='',dayView=false;
const ymd=s=>new Date(+s.slice(0,4),+s.slice(4,6)-1,+s.slice(6,8));
const dlabel=d=>d.getDate()+' '+MON[d.getMonth()];
function gaps(pts,lim){const o=[];for(let i=0;i<pts.length;i++){if(i&&pts[i][0]-pts[i-1][0]>lim)o.push([pts[i][0]-1,null]);o.push(pts[i])}return o}
function dayTicks(x0,x1){const span=(x1-x0)/86400,every=span<=8?1:span<=31?5:span<=92?15:61,t=[];const d=new Date(x0*1000);d.setHours(0,0,0,0);
 while(d/1000<=x1){if(d/1000>=x0&&(span<=8||d.getDate()%every==1||every==61&&d.getDate()==1))t.push([d/1000,dlabel(d)]);d.setDate(d.getDate()+1)}return t}
function hourTicks(x0,x1){const t=[];for(let v=Math.ceil(x0/10800)*10800;v<=x1;v+=10800){const d=new Date(v*1000);t.push([v,pad(d.getHours())+':00'])}return t}
function setNames(names,nv){if(!names||LN)return;LN=names.slice(0,nv);const q=$('#qn');q.innerHTML=LN.map(n=>`<option>${n}</option>`).join('');
 const i=LN.indexOf(S.zones[zone].name+' temperature');if(i>=0)q.selectedIndex=i}
function rowsOf(j,want){const out=want.map(()=>[]);let names=[];for(const d of j.days){if(d.names){names=d.names;setNames(d.names,d.nv)}
 const ix=want.map(w=>names.indexOf(w));for(const r of d.rows)ix.forEach((k,i)=>out[i].push([r[0],k<0?null:r[1+k]]))}return out}
async function loadLong(force){if(!S)return;const lr=+$('#lr').value,key=lr+'/'+zone;if(!force&&(dayView||key==longKey))return;longKey=key;dayView=false;
 const cv=$('#clong'),empty=m=>{$('#longmsg').textContent=m;$('#longleg').innerHTML='';chart(cv,{xmin:0,xmax:1,ymin:15,ymax:35,xticks:[],series:[]})};
 if(!S.sd||!S.sd.present)return empty('Insert a microSD card to keep long-term history');
 const z=S.zones[zone],tn=z.name+' temperature',gn=z.name+' target';$('#longmsg').textContent='Loading…';
 try{let ser,leg,x0,x1;
  if(lr<=30){const j=await(await fetch('/api/logdata?days='+lr+'&step='+(lr<=7?5:15))).json();const[tp,tg]=rowsOf(j,[tn,gn]);
   if(!tp.length)return empty('No logged data in this period yet');const lim=j.step*60*3;
   ser=[{pts:gaps(tg,lim),c:css('--mute'),w:1.5,dash:[4,3]},{pts:gaps(tp,lim),c:css('--warn'),w:1.6}];
   leg=[['--warn','Temperature'],['--mute','Target']];x0=tp[0][0];x1=tp[tp.length-1][0];$('#longmsg').textContent=`${tp.length} points, every ${j.step} min`}
  else{const j=await(await fetch('/api/logsummary?days='+lr)).json();let names=[];const mx=[],mn=[],gx=[];
   for(const d of j.days){if(d.names){names=d.names;setNames(d.names,d.nv)}const a=names.indexOf(tn),b=names.indexOf(gn),t=ymd(d.date)/1000+43200;
    if(a>=0){mx.push([t,d.max[a]]);mn.push([t,d.min[a]])}if(b>=0)gx.push([t,d.max[b]])}
   if(!mx.length)return empty('No logged data in this period yet');
   ser=[{pts:gaps(gx,129600),c:css('--mute'),w:1.5,dash:[4,3]},{pts:gaps(mx,129600),c:css('--warn'),w:1.8},{pts:gaps(mn,129600),c:css('--cool'),w:1.8}];
   leg=[['--warn','Daily max'],['--cool','Daily min'],['--mute','Highest target']];x0=mx[0][0]-43200;x1=mx[mx.length-1][0]+43200;
   $('#longmsg').textContent=`${mx.length} days`}
  const all=ser.flatMap(s=>s.pts.map(p=>p[1])).concat([z.min,z.max]);const[lo,hi]=bounds(all,1);
  chart(cv,{xmin:x0,xmax:Math.max(x1,x0+1),ymin:lo,ymax:hi,unit:'°',xticks:dayTicks(x0,x1),hlines:[{y:z.min,c:css('--cool')},{y:z.max,c:css('--cool')}],series:ser});
  $('#longleg').innerHTML=leg.map(l=>`<span><i style="background:${css(l[0])}"></i>${l[1]}</span>`).join('')}
 catch(e){empty('Could not read the SD card')}}
$('#lr').onchange=()=>loadLong(true);
async function search(){const n=$('#qn').value,op=$('#qop').value,v=parseFloat($('#qv').value),res=$('#qres');
 if(!n||isNaN(v)){res.textContent='Choose a value and a threshold';return}res.textContent='Searching…';
 try{const j=await(await fetch('/api/logsummary?days=366')).json();let names=[];const hits=[];
  for(const d of j.days){if(d.names)names=d.names;const i=names.indexOf(n);if(i<0)continue;const e=op=='>'?d.max[i]:d.min[i];
   if(e!=null&&(op=='>'?e>v:e<v))hits.push([d.date,e])}
  res.innerHTML=hits.length?`${hits.length} day${hits.length>1?'s':''} (newest first): `+hits.reverse().map(h=>
   `<a href="#" data-d="${h[0]}">${dlabel(ymd(h[0]))} ${h[0].slice(0,4)}</a> <span class="st">(${op=='>'?'max':'min'} ${h[1].toFixed(1)})</span>`).join(', '):'No days match';
  res.querySelectorAll('a').forEach(a=>a.onclick=ev=>{ev.preventDefault();showDay(a.dataset.d,n,op,v)})}catch(e){res.textContent='Could not read the SD card'}}
async function showDay(day,n,op,v){const j=await(await fetch('/api/logdata?from='+day+'&days=1&step=1')).json();const[p]=rowsOf(j,[n]);if(!p.length)return;
 const spans=[];let cur=null;for(const q of p){const hit=q[1]!=null&&(op=='>'?q[1]>v:q[1]<v);
  if(hit){if(cur&&q[0]-cur.e<=180){cur.e=q[0];cur.x=op=='>'?Math.max(cur.x,q[1]):Math.min(cur.x,q[1])}else{cur={s:q[0],e:q[0],x:q[1]};spans.push(cur)}}}
 const tm=t=>{const d=new Date(t*1000);return pad(d.getHours())+':'+pad(d.getMinutes())};
 const x0=p[0][0],x1=p[p.length-1][0],[lo,hi]=bounds(p.map(q=>q[1]).concat([v]),1);
 chart($('#clong'),{xmin:x0,xmax:Math.max(x1,x0+1),ymin:lo,ymax:hi,xticks:hourTicks(x0,x1),hlines:[{y:v,c:css('--ink')}],series:[{pts:gaps(p,180),c:css('--warn'),w:1.6}]});
 $('#longleg').innerHTML=`<span><i style="background:${css('--warn')}"></i>${n}, ${dlabel(ymd(day))}</span><span><i style="background:${css('--ink')}"></i>Threshold</span>`;
 $('#longmsg').innerHTML='Minute-by-minute view of '+dlabel(ymd(day))+' · <a href="#" id="lback">back to the range</a>';dayView=true;
 $('#lback').onclick=ev=>{ev.preventDefault();loadLong(true)};const old=$('#qspan');if(old)old.remove();
 $('#qres').insertAdjacentHTML('beforeend','<div id="qspan" style="margin-top:6px">'+(spans.map(s=>`${tm(s.s)}–${tm(s.e)} (${op=='>'?'peak':'low'} ${s.x.toFixed(1)})`).join(', ')||'')+'</div>')}
$('#qgo').onclick=search;
// ---- Jobs ----
let J=null,jedit=-1;
const SRC=[['z1t','Zone 1 temperature'],['z2t','Zone 2 temperature'],['z3t','Zone 3 temperature'],['z1h','Zone 1 humidity'],['z2h','Zone 2 humidity'],
 ['z3h','Zone 3 humidity'],['z1d','Zone 1 above its target by'],['z2d','Zone 2 above its target by'],['z3d','Zone 3 above its target by'],
 ['h1','Heater 1 output %'],['h2','Heater 2 output %'],['h3','Heater 3 output %'],['h4','Heater 4 output %'],
 ['alarm','Any alarm'],['scram','SCRAM tripped'],['ha','A Home Assistant entity']];
const isFlag=s=>s=='alarm'||s=='scram'||/^job\d+$/.test(s);
function jparse(t){const f={};t=(t||'').trim();if(!t)return f;let i=0;
 while(i<t.length){let k=t.indexOf(';',i);const fld=k<0?t.slice(i):t.slice(i,k),e=fld.indexOf('='),key=(e<0?fld:fld.slice(0,e)).trim().toLowerCase();
  if(key=='data'){f.data=t.slice(t.indexOf('=',i)+1).split('&').map(x=>x.trim()).filter(x=>x);break}
  if(e>=0)f[key]=fld.slice(e+1).trim();if(k<0)break;i=k+1}return f}
function srcOf(v){return v.startsWith('ha:')?['ha',v.slice(3)]:[v,'']}
function jbuild(){const v=id=>$(id).value.trim(),run=v('#jrun'),p=[];const nm=v('#jn').replace(/[;&]/g,' ');if(nm)p.push('name='+nm);p.push('run='+run);
 if(v('#jfrom')&&v('#jto'))p.push('from='+v('#jfrom'),'to='+v('#jto'));
 if(run=='times')p.push('at='+v('#jat').replace(/\s+/g,''));if(run=='every')p.push('every='+v('#jevery'));
 if(v('#jfor')&&run!='window')p.push('for='+v('#jfor')+$('#jforu').value);
 if(run=='when'){let s=v('#jsrc');const o=v('#jop');if(s=='ha')s='ha:'+v('#jha');
  p.push('if='+(o=='on'||o=='off'?(o=='off'?'!':'')+s:s+o+(o=='='||o=='!='?v('#jthr'):v('#jthr').replace(/\s+/g,''))));
  if(v('#jhys')!==''&&o!='on'&&o!='off'&&o!='='&&o!='!=')p.push('hys='+v('#jhys'))}
 if(v('#jmax'))p.push('max='+v('#jmax'));if(v('#jrest'))p.push('rest='+v('#jrest'));p.push('do='+v('#jdo'));
 if(v('#jsound'))p.push('sound='+v('#jsound').replace(/;/g,''));
 if(v('#jdo')=='ha'){if(v('#jent'))p.push('entity='+v('#jent'));if(v('#jstart'))p.push('start='+v('#jstart'));if(v('#jstop'))p.push('stop='+v('#jstop'));
  if(v('#jlsrc')){let ls=v('#jlsrc');if(ls=='ha')ls='ha:'+(v('#jsrc')=='ha'&&run=='when'?v('#jha'):v('#jlha'));p.push('level='+ls+':'+v('#jlpts').replace(/\s+/g,''));if(v('#jlstep'))p.push('step='+v('#jlstep'))}
  const d=v('#jdata').split('\n').map(x=>x.trim()).filter(x=>x);if(d.length)p.push('data='+d.join('&'))}return p.join(';')}
function jshow(){const run=$('#jrun').value,s=$('#jsrc').value,ha=$('#jdo').value=='ha';
 $('#lat').style.display=run=='times'?'':'none';$('#levery').style.display=run=='every'?'':'none';
 $('#lif').style.display=run=='when'?'':'none';$('#lfor').style.display=run=='window'?'none':'';
 $('#winhint').textContent=run=='window'?'On from the first time until the second':'Optional: only between these times (blank = all day)';
 $('#forhint').textContent=run=='times'||run=='every'?'Required':'Optional: pulses this long, repeated after the rest while it still holds';
 const fl=isFlag(s),op=$('#jop'),cur=op.value;$('#jha').style.display=s=='ha'?'':'none';
 op.innerHTML=fl?'<option value="on">is on</option><option value="off">is off</option>':s=='ha'?
  '<option value="<">is below</option><option value=">">is above</option><option value="=">is</option><option value="!=">is not</option><option value="on">is on</option><option value="off">is off</option>':
  '<option value="<">is below</option><option value=">">is above</option>';
 if([...op.options].some(o=>o.value==cur))op.value=cur;const o=op.value,txt=o=='='||o=='!=',flag=o=='on'||o=='off';
 $('#jthr').style.display=flag?'none':'';$('#jthr').placeholder=txt?'a state, e.g. heat':'60 or 08:00=70, 20:00=85';
 $('#lhys').style.display=run=='when'&&!flag&&!txt?'':'none';
 $('#ifhint').textContent=s=='ha'?'Entity id, with an attribute after a second dot if needed: climate.viv.current_temperature. On means on, open, home, detected or playing.':
  'A threshold can change through the day: 08:00=70, 20:00=85 means 70 from 08:00, 85 from 20:00.';
 const ls=$('#jlsrc'),lcur=ls.value;ls.innerHTML='<option value="">No: fixed data</option><option value="time">Following the time of day</option>'+
  SRC.filter(x=>!isFlag(x[0])).map(x=>`<option value="${x[0]}">From ${x[1].replace('A Home','a Home')}</option>`).join('');ls.value=lcur;
 document.querySelectorAll('.ha').forEach(e=>e.style.display=ha?'':'none');document.querySelectorAll('.jl').forEach(e=>e.style.display=ha&&ls.value?'':'none');
 $('#ljlha').style.display=ha&&ls.value=='ha'&&!(s=='ha'&&run=='when')?'':'none';
 $('#jlpts').placeholder=ls.value=='time'?'07:00=0, 08:00=100, 19:00=100, 20:00=0':'0=30, 3=100';$('#jraw').value=jbuild()}
function jfill(t){const f=jparse(t),set=(id,x)=>$(id).value=x==null?'':x;set('#jn',f.name);$('#jrun').value=f.run||'window';set('#jfrom',f.from);set('#jto',f.to);
 set('#jat',(f.at||'').split(',').join(', '));set('#jevery',f.every);const fm=(f.for||'').match(/^([\d.]+)([smh]?)$/);
 set('#jfor',fm?(fm[2]=='h'?fm[1]*60:fm[1]):'');$('#jforu').value=fm&&(fm[2]=='m'||fm[2]=='h')?'m':'s';
 let c=f.if||'',neg=false;if(c[0]=='!'&&!/[<>=]/.test(c)){neg=true;c=c.slice(1)}const m=c.match(/^(ha:[a-z0-9_.]+|[a-z0-9]+)\s*(!=|<|>|=)?(.*)$/);
 let ha='';if(m){const[s,e]=srcOf(m[1]);$('#jsrc').value=s;ha=e}else $('#jsrc').value='z1h';
 const lv=f.level||'',li=lv.indexOf(':',lv.startsWith('ha:')?3:0);let lsrc='',lpts='',lha='';if(li>0){const[s,e]=srcOf(lv.slice(0,li));lsrc=s;lha=e;lpts=lv.slice(li+1).split(',').join(', ')}
 set('#jha',ha||lha);set('#jlha',lha);jshow();$('#jop').value=m&&m[2]?m[2]:(neg?'off':'on');jshow();set('#jthr',m&&m[2]?m[3].split(',').join(', '):'');
 set('#jhys',f.hys);set('#jmax',f.max);set('#jrest',f.rest);$('#jdo').value=f.do||'aux1';set('#jent',f.entity);set('#jstart',f.start);set('#jstop',f.stop);set('#jsound',f.sound);
 jshow();$('#jlsrc').value=lsrc;set('#jlpts',lpts);set('#jlstep',f.step);$('#jdata').value=(f.data||[]).join('\n');jshow()}
function renderJobs(){if(!J)return;$('#jobs').innerHTML=J.jobs.map((j,i)=>{const f=jparse(j.def),err=j.status.startsWith('Error');
 return `<tr><td>${i+1}</td><td>${j.def?(f.name||'<span class="st">(no name)</span>'):'<span class="st">Unused</span>'}</td>
 <td class="${err?'err':j.on?'on':''}">${j.status}</td><td>${j.def?`<input type="checkbox" data-en="${i}"${j.en?' checked':''}>`:''}</td>
 <td style="white-space:nowrap">${j.def&&!err?`<button class="btn x" style="color:var(--acc)" data-run="${i}" title="Run once now">▶</button> `:''}<button class="btn x" style="color:var(--ink)" data-ed="${i}">Edit</button></td></tr>`}).join('');
 document.querySelectorAll('[data-en]').forEach(b=>b.onchange=()=>jpost(+b.dataset.en,'en='+(b.checked?1:0)));
 document.querySelectorAll('[data-run]').forEach(b=>b.onclick=()=>jpost(+b.dataset.run,'run=1'));
 document.querySelectorAll('[data-ed]').forEach(b=>b.onclick=()=>{jedit=+b.dataset.ed;$('#jtitle').textContent='Job '+(jedit+1);$('#jmsg').textContent='';
  jfill(J.jobs[jedit].def);$('#jed').style.display='';$('#jed').scrollIntoView({behavior:'smooth',block:'nearest'})})}
async function jpost(i,body){const r=await fetch('/api/jobs',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'i='+(i+1)+'&'+body});
 let j={};try{j=await r.json()}catch(e){}setTimeout(loadJobs,600);return r.ok?'':(j.error||'Rejected')}
async function loadJobs(){try{J=await(await fetch('/api/jobs')).json();renderJobs()}catch(e){}}
$('#jsrc').innerHTML=SRC.concat([1,2,3,4,5,6,7,8].map(n=>['job'+n,'Job '+n+' running'])).map(s=>`<option value="${s[0]}">${s[1]}</option>`).join('');
document.querySelectorAll('#jed input,#jed select,#jed textarea:not(#jraw)').forEach(e=>e.addEventListener('input',jshow));
$('#jraw').oninput=()=>{const t=$('#jraw').value,c=document.activeElement;jfill(t);$('#jraw').value=t;c.focus()};
$('#jcancel').onclick=()=>{$('#jed').style.display='none';jedit=-1};
$('#jclear').onclick=async()=>{if(!confirm('Clear job '+(jedit+1)+'?'))return;await jpost(jedit,'def=&en=0');$('#jed').style.display='none';jedit=-1};
$('#jsave').onclick=async()=>{const t=$('#jraw').value.trim();if(t.length>255){$('#jmsg').textContent='Too long (255 characters at most)';return}
 $('#jmsg').textContent='Saving…';const e=await jpost(jedit,'def='+encodeURIComponent(t));$('#jmsg').innerHTML=e?'<span class="err">'+e+'</span>':'Saved';
 if(!e)setTimeout(()=>{$('#jed').style.display='none';jedit=-1},700)};
loadJobs();setInterval(()=>{if(jedit<0)loadJobs()},5000);

addEventListener('resize',()=>S&&(drawDay(),drawHist(),dayView||(longKey='',loadLong())));
setInterval(()=>{if(!dayView){longKey='';loadLong()}},300000);
loadState();loadHist();loadFiles();setInterval(loadState,10000);setInterval(loadHist,60000);setInterval(loadFiles,120000);
</script></body></html>)HTML";

}  // namespace reptile_schedule
}  // namespace esphome
