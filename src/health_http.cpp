// SPDX-License-Identifier: GPL-2.0-only
#include "health_http.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace now {

namespace {

// The page: polls /live every 250 ms (rebuilt every kLiveIntervalUs in
// src/now_link.cpp, 50 ms) and graphs the rates over a rolling second.
const char kPage[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#12151b">
<title>Link health</title>
<style>
:root{--bg:#f4f5f8;--fg:#1b2130;--mute:#6b7488;--card:#fff;--line:#e1e5ec;--grid:#eceff4;
--good:#1f8a4c;--warn:#c27c0e;--bad:#d03939;--stale:#8a93a6;
--s1:#2f6fdb;--s2:#12a594;--s3:#d0453a;--s4:#9b51e0}
@media (prefers-color-scheme:dark){:root{--bg:#101318;--fg:#e7eaf0;--mute:#97a0b3;--card:#191d25;
--line:#262c38;--grid:#20252f;--good:#3fbf74;--warn:#e9b23a;--bad:#f26464;--stale:#6b7384;
--s1:#6ea2ff;--s2:#3fd0bd;--s3:#ff7a6e;--s4:#c391ff}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.35 system-ui,-apple-system,sans-serif;
-webkit-tap-highlight-color:transparent}
header{position:sticky;top:0;z-index:2;background:var(--bg);padding:8px 12px 6px;
border-bottom:1px solid var(--line)}
.row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.pill{font-weight:700;font-size:13px;padding:3px 10px;border-radius:999px;color:#fff;
text-transform:uppercase;letter-spacing:.03em;background:var(--stale)}
.good{background:var(--good)}.degraded{background:var(--warn)}.down{background:var(--bad)}
.why{color:var(--mute);font-size:12px;flex:1;min-width:0;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.meta{color:var(--mute);font-size:12px;font-variant-numeric:tabular-nums}
.seg{display:flex;border:1px solid var(--line);border-radius:8px;overflow:hidden}
.seg button,.btn{font:inherit;font-size:12px;border:0;background:var(--card);color:var(--fg);padding:4px 9px;cursor:pointer}
.seg button.on{background:var(--fg);color:var(--bg)}
.btn{border:1px solid var(--line);border-radius:8px}
main{max-width:720px;margin:0 auto;padding:8px 12px 24px}
.kpis{display:grid;grid-template-columns:repeat(5,1fr);gap:6px;margin-bottom:8px}
@media (max-width:420px){.kpis{grid-template-columns:repeat(3,1fr)}}
.tag{font-size:12px;padding:2px 8px;border-radius:999px;border:1px solid var(--line);color:var(--mute)}
.tag.on{color:var(--good);border-color:var(--good)}
.k{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:6px 8px}
.k b{display:block;font-size:19px;font-variant-numeric:tabular-nums;line-height:1.15}
.k span{color:var(--mute);font-size:11px}
.ch{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:6px 8px 4px;margin-bottom:6px}
.ch .hd{display:flex;justify-content:space-between;gap:8px;font-size:12px}
.ch .hd .t{font-weight:600}
.ch .lg{color:var(--mute);font-variant-numeric:tabular-nums;text-align:right}
.ch canvas{display:block;width:100%;height:92px;touch-action:pan-y}
#strip{width:100%;height:10px;display:block;border-radius:4px;margin:2px 0 8px}
.sh{display:flex;justify-content:space-between;font-size:12px}.sh .t{font-weight:600}
.key{color:var(--mute)}.key i{display:inline-block;width:8px;height:8px;border-radius:2px;margin:0 3px 0 6px}
details{margin-top:6px;color:var(--mute);font-size:12px}
table{width:100%;border-collapse:collapse;margin-top:6px;font-size:12px;font-variant-numeric:tabular-nums}
td,th{text-align:left;padding:3px 4px;border-top:1px solid var(--line)}th{color:var(--mute);font-weight:normal}
pre{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:8px;overflow:auto;
font-size:11px;max-height:45vh;color:var(--fg)}
</style></head><body>
<header>
 <div class="row"><span id="pill" class="pill">waiting</span><span id="fec" class="tag">FEC</span><span id="ctl" class="tag">control</span><span id="tun" class="tag">tunnel</span><span id="why" class="why"></span>
  <span id="meta" class="meta"></span></div>
 <div class="row" style="margin-top:6px">
  <div class="seg" id="win"><button data-s="30" class="on">30 s</button><button data-s="120">2 min</button><button data-s="300">5 min</button></div>
  <button class="btn" id="pause">Pause</button><span id="cross" class="meta"></span></div>
</header>
<main>
<div class="kpis">
 <div class="k"><b id="k0">&ndash;</b><span>delivered/s</span></div>
 <div class="k"><b id="k1">&ndash;</b><span>received/s</span></div>
 <div class="k"><b id="k2">&ndash;</b><span>lost/s</span></div>
 <div class="k"><b id="k3">&ndash;</b><span>RSSI dBm</span></div>
 <div class="k"><b id="k4">&ndash;</b><span>parity %</span></div>
</div>
<div id="scan" class="ch" style="display:none"><div class="hd"><span class="t">Cameras</span><span class="lg" id="scst"></span></div>
 <div class="row"><button class="btn" id="scbtn">Scan channels</button><span class="meta">no video while it runs: about 8 s, both widths (20 MHz only: 10 s on an MT7922, 25 s on an MT7612U)</span></div>
 <table id="sctab"></table>
 <div class="row" id="mv" style="display:none;margin-top:6px"><span class="meta">Move the link (both ends) to</span>
  <select id="mvch"></select><button class="btn" id="mvbtn">Move</button><span class="meta" id="mvst"></span></div>
 <div class="row" id="md" style="display:none;margin-top:6px"><span class="meta">Set the camera's video cap to</span>
  <select id="mdk"></select><button class="btn" id="mdbtn">Set</button><span class="meta" id="mdst"></span></div></div>
<div class="sh"><span class="t">Health</span><span class="key"><i class="good"></i>good <i class="degraded"></i>degraded <i class="down"></i>down</span></div>
<canvas id="strip"></canvas>
<div id="charts"></div>
<details id="raw"><summary>Per-second report (/health)</summary><pre id="rawpre"></pre></details>
</main>
<script>
"use strict";
const POLL=250, KEEP=300;           // ms between polls; seconds kept
const css=n=>getComputedStyle(document.documentElement).getPropertyValue(n).trim();
let win=30, paused=false, hoverT=null, S=[], P=[], lastOk=0, axis={t0:0,sp:1}, lim={};
const L=30,R=4;                     // graph margins, px
// Rates over a rolling ~1 s: the sample now against the one about 1 s before.
function point(i){
 const b=S[i]; let j=i; while(j>0&&b.t-S[j-1].t<=1000)j--; const a=S[j];
 const dt=(b.t-a.t)/1000; if(!(dt>0)) return null;
 const r=k=>Math.max(0,(b[k]-a[k])/dt);
 const rxl=(a.rh>0&&b.rh>=a.rh&&b.ru>=a.ru)?Math.max(0,(b.rh-a.rh)-(b.ru-a.ru))/dt:0;
 const tn=b.tn-a.tn, rn=b.rn-a.rn;
 // Parity datagrams per source datagram (rv counts both). venc's 25 % is of
 // bytes, and parity is full-length, so this reads lower.
 const fp=r("fp"), src=r("rv")-fp;
 return {t:b.t,up:b.mute?b.v!=="down":b.up,v:b.v,d:r("d"),rv:r("rv"),l:r("l"),rl:rxl,cd:r("cd"),hd:r("hd"),
  air:tn>0?(b.ta-a.ta)/tn:null,rssi:rn>0?(b.rs-a.rs)/rn:null,ra:b.ra,b:r("b"),
  fr:r("fr"),ff:r("ff"),fp:fp,ps:fp>0&&src>0?100*fp/src:null,
  uo:r("ut")*8/1000,ui:r("ur")*8/1000,ub:r("ub"),uc:r("uc"),ks:r("ks"),kd:r("kd"),kr:r("kr"),ke:r("ke"),kl:r("kl"),kg:b.kg};
}
const CH=[
 {t:"Video",u:"/s",s:[["d","s1","delivered"],["rv","s2","received"],["b","s4","blind"]],min:0},
 {t:"Loss",u:"/s",s:[["l","s3","sent lost"],["rl","s4","received lost"],["cd","s1","chip drops"],["hd","s2","host drops"]],min:0},
 {t:"FEC",u:"/s",s:[["rl","s4","received lost"],["fr","s2","rebuilt"],["ff","s3","failed blocks"]],min:0},
 {t:"Airings per frame",u:"",s:[["air","s1","airings"]],min:1,thr:"am",f:2},
 {t:"Peer RSSI",u:" dBm",s:[["rssi","s2","rssi"]],f:1,span:6},
 {t:"Receipt age",u:" ms",s:[["ra","s4","age"]],min:0,thr:"gm"},
 {t:"Tunnel",u:" kbit/s",s:[["uo","s1","out"],["ui","s2","in"]],min:0,opt:"un"},
 {t:"Tunnel drops",u:"/s",s:[["ub","s3","cap"],["uc","s4","14550 cap"]],min:0,opt:"un"},
 {t:"RC",u:"/s",s:[["ks","s1","sent"],["kd","s2","received"],["kr","s4","replaced"],["ke","s3","expired"],["kl","s3","lost"]],min:0,opt:"un"},
 {t:"RC gap",u:" ms",s:[["kg","s4","longest gap"]],min:0,opt:"un"}];
const box=document.getElementById("charts");
CH.forEach((c,i)=>{const d=document.createElement("div");d.className="ch";
 d.innerHTML=`<div class="hd"><span class="t">${c.t}</span><span class="lg" id="lg${i}"></span></div><canvas id="cv${i}"></canvas>`;
 box.appendChild(d);});
const fmt=(v,f)=>v==null?"–":(f!=null?v.toFixed(f):(v>=100?Math.round(v):v.toFixed(v<10?1:0)));
function view(){const now=P.length?P[P.length-1].t:0;return P.filter(p=>p.t>=now-win*1000);}
function draw(){
 const V=view(), dpr=window.devicePixelRatio||1;
 const at=hoverT!=null&&V.length?V.reduce((m,p)=>Math.abs(p.t-hoverT)<Math.abs(m.t-hoverT)?p:m,V[0]):null;
 // The time axis spans the window, or the history there is while it is
 // shorter, so the graphs and the health bar always run edge to edge.
 const t1=V.length?V[V.length-1].t:0, t0=Math.max(t1-win*1000,V.length?V[0].t:t1), sp=Math.max(1,t1-t0);
 axis={t0,sp};
 CH.forEach((c,i)=>{
  const cv=document.getElementById("cv"+i), w=cv.clientWidth, h=cv.clientHeight;
  if(cv.width!==w*dpr){cv.width=w*dpr;cv.height=h*dpr;}
  const g=cv.getContext("2d"); g.setTransform(dpr,0,0,dpr,0,0); g.clearRect(0,0,w,h);
  const thr=c.thr?lim[c.thr]:null;
  let lo=Infinity,hi=-Infinity;
  V.forEach(p=>c.s.forEach(s=>{const v=p[s[0]];if(v!=null){lo=Math.min(lo,v);hi=Math.max(hi,v);}}));
  if(!isFinite(lo)){lo=hi=c.min!=null?c.min:0;}
  if(thr!=null)hi=Math.max(hi,thr);
  // A graph with a floor keeps it and grows upward; one without (RSSI) is
  // centred on its data. Either way it spans at least c.span, so a nearly
  // flat line sits mid-graph instead of on an edge.
  const span=c.span||1;
  if(c.min!=null){lo=Math.min(c.min,lo);hi=Math.max(hi,lo+span);hi+=(hi-lo)*.1;}
  else{const m=(lo+hi)/2,half=Math.max(hi-lo,span)/2*1.15;lo=m-half;hi=m+half;}
  const T=4,B=4, X=t=>L+(t-t0)/sp*(w-L-R), Y=v=>T+(1-(v-lo)/(hi-lo))*(h-T-B);
  g.font="10px system-ui";g.fillStyle=css("--mute");g.strokeStyle=css("--grid");g.lineWidth=1;
  [lo,(lo+hi)/2,hi].forEach(v=>{const y=Math.round(Y(v))+.5;g.beginPath();g.moveTo(L,y);g.lineTo(w-R,y);g.stroke();
   g.fillText(fmt(v,c.f),2,Math.min(h-2,Math.max(9,y+3)));});
  if(thr!=null){g.setLineDash([3,3]);g.strokeStyle=css("--warn");const y=Y(thr);
   g.beginPath();g.moveTo(L,y);g.lineTo(w-R,y);g.stroke();g.setLineDash([]);}
  V.forEach((p,k)=>{if(!p.up&&k){g.fillStyle=css("--bad")+"22";g.fillRect(X(V[k-1].t),T,X(p.t)-X(V[k-1].t),h-T-B);}});
  c.s.forEach(s=>{g.strokeStyle=css("--"+s[1]);g.lineWidth=1.6;g.beginPath();let on=false;
   V.forEach(p=>{const v=p[s[0]];if(v==null){on=false;return;}const x=X(p.t),y=Y(v);on?g.lineTo(x,y):g.moveTo(x,y);on=true;});g.stroke();});
  const q=at||V[V.length-1];
  if(at){const x=X(at.t);g.strokeStyle=css("--fg");g.lineWidth=1;g.beginPath();g.moveTo(x,T);g.lineTo(x,h-B);g.stroke();}
  document.getElementById("lg"+i).innerHTML=q?c.s.map(s=>`<span style="color:${css("--"+s[1])}">${s[2]} ${fmt(q[s[0]],c.f)}${c.u}</span>`).join(" · "):"";
 });
 const st=document.getElementById("strip"), w=st.clientWidth;
 if(st.width!==w*dpr){st.width=w*dpr;st.height=10*dpr;}
 const g=st.getContext("2d");g.setTransform(dpr,0,0,dpr,0,0);g.fillStyle=css("--grid");g.fillRect(0,0,w,10);
 V.forEach((p,k)=>{if(!k)return;const a=(V[k-1].t-t0)/sp*w,b=(p.t-t0)/sp*w;
  g.fillStyle=css(p.v==="good"?"--good":p.v==="degraded"?"--warn":"--bad");g.fillRect(a,0,b-a+.5,10);});
 document.getElementById("cross").textContent=at?`at −${((t1-at.t)/1000).toFixed(1)} s (tap to release)`:"";
}
function kpis(p){
 const set=(id,v)=>document.getElementById(id).textContent=v;
 set("k0",fmt(p.d));set("k1",fmt(p.rv));set("k2",fmt(p.l+p.rl));set("k3",fmt(p.rssi,1));set("k4",fmt(p.ps,1));
 const f=document.getElementById("fec");f.textContent=p.fp>0?"FEC on":"FEC off";f.className="tag"+(p.fp>0?" on":"");
}
function head(s){
 const pill=document.getElementById("pill");
 const stale=Date.now()-lastOk>2000;
 pill.textContent=stale?"no report":s.v;pill.className="pill "+(stale?"":s.v);
 const c=document.getElementById("ctl");c.textContent="control: "+(s.mute?"view only":s.cs||"?");c.className="tag"+(s.cs==="ok"?" on":"");
 const u=document.getElementById("tun");u.textContent=s.un?"tunnel on":"tunnel off";u.className="tag"+(s.un?" on":"");
 CH.forEach((ch,i)=>{if(ch.opt)document.getElementById("cv"+i).parentElement.style.display=s[ch.opt]?"":"none";});
 document.getElementById("why").textContent=stale?"":(s.r.length?s.r.join(", "):(s.mute?"view only":s.up?"link up":"link down"));
 document.getElementById("meta").textContent=`ch ${s.ch} · id ${s.id} · up ${Math.floor(s.t/1000)} s · rcpt ${s.ra} ms · q ${s.q} ms${s.auto?(s.auto60?" · auto 60":" · auto 50"):""}${s.cap?` · cap ${s.cap/1000} Mbit/s`:""}`;
 if(s.sc){pill.textContent="scanning";pill.className="pill";if(!scanLoop)scanShow();}
 if(s.jp!=="idle"){pill.textContent=`moving to ${s.jc}`;pill.className="pill";}
 if(s.ro===1){document.getElementById("mv").style.display="";
  document.getElementById("mvbtn").disabled=!s.cj;
  document.getElementById("mvst").textContent=s.jp==="armed"?`announced: ${s.jc}`:s.jp==="trial"?`on ${s.jc}, keeping it once the link holds 2 s`:s.cj?"":"needs the link up with the key on both ends";
  document.getElementById("md").style.display="";document.getElementById("mdbtn").disabled=!s.cj;   // D39
  document.getElementById("mdst").textContent=Date.now()<mdUntil?mdMsg:s.auto?`camera in ${s.auto60?"Auto 60":"Auto 50"}${s.cap?`, at ${s.cap/1000} Mbit/s`:""}`:s.cap?`camera at ${s.cap/1000} Mbit/s`:"the camera does not say";}
 const sp=document.getElementById("scan");if(s.ro===1&&sp.style.display){sp.style.display="";scanShow();}
 cur={ch:s.ch,id:s.id,width:s.width};
}
async function poll(){
 const started=Date.now();
 if(!document.hidden){                 // a background tab does not poll
  try{const s=await (await fetch("/live",{cache:"no-store",signal:AbortSignal.timeout(1000)})).json();
   if(s.t!=null){lastOk=Date.now();lim={am:s.am,gm:s.gm};
    if(S.length&&s.t<S[S.length-1].t){S=[];P=[];}          // the link restarted
    S.push(s);while(S.length&&s.t-S[0].t>KEEP*1000+1500)S.shift();
    const p=point(S.length-1); if(p){P.push(p);while(P.length&&p.t-P[0].t>KEEP*1000)P.shift();}
    if(p&&!paused)kpis(p);
   }
  }catch(e){}
  if(S.length)head(S[S.length-1]);
  if(!paused)draw();
 }
 setTimeout(poll,Math.max(20,POLL-(Date.now()-started)));
}
document.getElementById("win").onclick=e=>{const b=e.target.closest("button");if(!b)return;
 win=+b.dataset.s;[...e.currentTarget.children].forEach(x=>x.classList.toggle("on",x===b));draw();};
document.getElementById("pause").onclick=e=>{paused=!paused;e.target.textContent=paused?"Resume":"Pause";draw();};
function pick(ev){const cv=ev.currentTarget, r=cv.getBoundingClientRect();if(!P.length)return;
 const x=ev.clientX-r.left;
 hoverT=axis.t0+Math.min(1,Math.max(0,(x-L)/(r.width-L-R)))*axis.sp;draw();}
CH.forEach((c,i)=>{const cv=document.getElementById("cv"+i);
 cv.addEventListener("pointermove",pick);
 cv.addEventListener("pointerleave",ev=>{if(ev.pointerType==="mouse"){hoverT=null;draw();}});
 cv.addEventListener("click",ev=>{if(hoverT!=null&&ev.pointerType!=="mouse"){hoverT=null;draw();}else pick(ev);});});
document.getElementById("raw").addEventListener("toggle",async e=>{if(!e.target.open)return;
 try{document.getElementById("rawpre").textContent=JSON.stringify(await (await fetch("/health",{cache:"no-store"})).json(),null,1);}catch(x){}});
// D31: the scan and pick (ground only). A pick restarts now_link on it.
let cur={}, scanLoop=false;           // scanLoop: scanShow is polling /scan
const esc=v=>String(v).replace(/[^0-9a-zA-Z .-]/g,"");
async function scanShow(){
 let r;try{r=await (await fetch("/scan",{cache:"no-store"})).json();}catch(e){setTimeout(scanShow,1000);return;}
 const st=document.getElementById("scst"), b=document.getElementById("scbtn");
 b.disabled=r.state==="scanning";scanLoop=r.state==="scanning";
 st.textContent=r.state==="scanning"?`listening on ${r.ch} (${r.i+1}/${r.n})`:r.state==="done"?`${r.hits.length} heard`+(r.fail.length?`, ${r.fail.length} channels refused`:""):"";
 const g=h=>h.ago===255?"none":h.ago*25<1000?"linked":`${Math.round(h.ago*25/1000)} s ago`;
 document.getElementById("sctab").innerHTML=r.hits.length?"<tr><th>Channel</th><th>Width</th><th>Link id</th><th>RSSI</th><th>Ground</th><th>Key</th><th>Also heard on</th><th></th></tr>"+
  r.hits.map(h=>`<tr><td>${esc(h.ch)}</td><td>${esc(h.width)} MHz</td><td>${esc(h.id)}</td><td>${esc(h.rssi)}</td><td>${g(h)}</td><td>${h.key?"yes":"no"}</td><td>${(h.also||[]).map(esc).join(", ")}</td><td>`+
   (h.ch===cur.ch&&h.width===cur.width&&h.id===cur.id?"current":`<button class="btn" data-ch="${esc(h.ch)}" data-id="${esc(h.id)}" data-w="${esc(h.width)}">Pick</button>`)+"</td></tr>").join(""):"";
 if(r.state==="scanning")setTimeout(scanShow,300);
}
document.getElementById("scbtn").onclick=async()=>{try{await fetch("/scan",{method:"POST"});}catch(e){}setTimeout(scanShow,200);};
document.getElementById("sctab").onclick=async e=>{const b=e.target.closest("button");if(!b)return;
 if(b.textContent==="Pick"){b.textContent="Restart on it?";return;}   // a second tap confirms
 b.disabled=true;
 try{const r=await fetch(`/pick?channel=${b.dataset.ch}&link_id=${b.dataset.id}&width=${b.dataset.w}`,{method:"POST"});
  b.textContent=r.ok?"restarting…":await r.text();}catch(x){b.textContent="no reply";}};
document.getElementById("mvbtn").onclick=async e=>{const b=e.target,ch=document.getElementById("mvch").value;
 if(b.textContent==="Move"){b.textContent=`Move to ${ch}?`;return;}   // a second tap confirms
 b.textContent="Move";
 try{const r=await fetch(`/jump?channel=${encodeURIComponent(ch)}`,{method:"POST"});
  document.getElementById("mvst").textContent=await r.text();}catch(x){}};
let mdMsg="",mdUntil=0;   // the last /mode answer, shown for 2 s; then what the camera's frames say
document.getElementById("mdbtn").onclick=async()=>{
 try{const r=await fetch(`/mode?kbps=${document.getElementById("mdk").value}`,{method:"POST"});mdMsg=await r.text();}catch(x){mdMsg="no reply";}
 mdUntil=Date.now()+2000;};
fetch("/scan",{cache:"no-store"}).then(r=>r.json()).then(r=>{   // the channels and the modes' caps, from the link (kChannels, kModes)
 document.getElementById("mvch").innerHTML=(r.chs||[]).map(c=>`<option>${+c}</option>`).join("");
 document.getElementById("mdk").innerHTML=(r.caps||[]).map(c=>c==="auto"?`<option value="auto">Auto 50</option>`:c==="auto60"?`<option value="auto60">Auto 60</option>`:`<option value="${+c}">${c/1000} Mbit/s</option>`).join("");}).catch(()=>{});
window.addEventListener("resize",draw);
poll();
</script></body></html>
)HTML";

void reply(int c, const char* status, const char* type, const std::string& body) {
  std::string h = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type +
                  "\r\nContent-Length: " + std::to_string(body.size()) +
                  "\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n";
  h += body;
  size_t off = 0;
  while (off < h.size()) {
    const ssize_t n = ::send(c, h.data() + off, h.size() - off, MSG_NOSIGNAL);
    if (n <= 0) return;  // the client went away or timed out: drop it
    off += size_t(n);
  }
}

}  // namespace

bool HealthHttp::start(uint16_t port, bool local, std::string* err) {
  stop(), stop_ = false;  // again, after one that could not bind
  const bool ok = !port || listen(port, local, err);
  th_ = std::thread([this] { serve(); });  // without a listener poll() below only waits
  return ok;
}

bool HealthHttp::listen(uint16_t port, bool local, std::string* err) {
  fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd_ < 0) {
    if (err) *err = std::string("socket: ") + std::strerror(errno);
    return false;
  }
  const int one = 1;
  ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(local ? INADDR_LOOPBACK : INADDR_ANY);
  if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd_, 4) != 0) {
    if (err) *err = "port " + std::to_string(port) + ": " + std::strerror(errno);
    ::close(fd_);
    fd_ = -1;
    return false;
  }
  return true;
}

void HealthHttp::publish(std::string json) {
  std::lock_guard<std::mutex> lk(mu_);
  json_ = std::move(json);
}

void HealthHttp::publish_live(std::string json) {
  std::lock_guard<std::mutex> lk(mu_);
  live_ = std::move(json);
}

void HealthHttp::publish_scan(std::string json) {
  std::lock_guard<std::mutex> lk(mu_);
  scan_ = std::move(json);
}

void HealthHttp::stop() {
  stop_ = true;
  if (th_.joinable()) th_.join();
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

// The header X-Waybeam: 1, and a Host no web page can have as its own name (an
// IPv4 address, localhost or *.local: DNS rebinding, as the settings CGI). In
// the header block only, all of it here: a page can put any text in a body.
static bool marked(const char* req) {
  const char* end = std::strstr(req, "\r\n\r\n");
  if (!end) return false;
  const std::string h(req, end + 2);
  const char* p = strcasestr(h.c_str(), "\r\nHost:");
  if (!p || !strcasestr(h.c_str(), "\r\nX-Waybeam: 1\r\n")) return false;
  p += 7 + std::strspn(p + 7, " \t");
  const std::string host(p, std::strcspn(p, ": \t\r"));
  in_addr a;
  return inet_pton(AF_INET, host.c_str(), &a) == 1 || strcasecmp(host.c_str(), "localhost") == 0 ||
         (host.size() > 6 && strcasecmp(host.c_str() + host.size() - 6, ".local") == 0);
}

void HealthHttp::serve() {
  while (!stop_) {
    if (tick_) tick_();
    pollfd p{fd_, POLLIN, 0};
    if (::poll(&p, 1, 200) <= 0) continue;  // also how stop() is noticed
    sockaddr_in peer{};
    socklen_t pl = sizeof peer;
    const int c = ::accept4(fd_, reinterpret_cast<sockaddr*>(&peer), &pl, SOCK_CLOEXEC);
    if (c < 0) continue;
    const bool loopback = peer.sin_family == AF_INET && peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
    const timeval tv{0, 200000};  // 200 ms each way: a slow client is dropped
    ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char req[1024];
    const ssize_t n = ::recv(c, req, sizeof req - 1, 0);
    if (n > 0) {
      req[n] = 0;
      const bool health = std::strncmp(req, "GET /health", 11) == 0, scan = std::strncmp(req, "GET /scan", 9) == 0;
      if (health || scan || std::strncmp(req, "GET /live", 9) == 0) {
        std::string body;
        {
          std::lock_guard<std::mutex> lk(mu_);
          body = health ? json_ : scan ? scan_ : live_;
        }
        reply(c, "200 OK", "application/json", body);
      } else if (std::strncmp(req, "POST /", 6) == 0) {
        const char* t = req + 5;
        const HttpReply r = post_ ? post_(std::string(t, std::strcspn(t, " \r\n")), loopback, marked(req)) : HttpReply{};
        reply(c, r.status, "text/plain", r.body);
      } else if (std::strncmp(req, "GET / ", 6) == 0) {
        reply(c, "200 OK", "text/html; charset=utf-8", kPage);
      } else {
        reply(c, "404 Not Found", "text/plain", "not found\n");
      }
    }
    ::close(c);
  }
}

}  // namespace now
