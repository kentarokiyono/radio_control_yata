#pragma once
const char PAGE[] = R"HTML(<!DOCTYPE html>
<html lang="ja"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,user-scalable=no,viewport-fit=cover">
<title>YATA</title><style>
*{box-sizing:border-box}
html,body{margin:0;height:100%;background:#0b0d10;color:#eef;overflow:hidden;font:16px system-ui,sans-serif;
touch-action:none;user-select:none;-webkit-user-select:none;-webkit-touch-callout:none}
#v{position:fixed;inset:0;width:100%;height:100%;object-fit:contain}
#s{position:fixed;top:max(10px,env(safe-area-inset-top));left:50%;transform:translateX(-50%);
padding:6px 14px;border-radius:8px;background:#000a;white-space:nowrap}
.p{position:fixed;bottom:max(24px,env(safe-area-inset-bottom));border:2px solid #fff8;border-radius:16px;background:#0006}
#a{left:max(24px,env(safe-area-inset-left));width:min(42vw,280px);height:110px}
#b{right:max(24px,env(safe-area-inset-right));width:110px;height:min(60vh,240px)}
.k{position:absolute;left:50%;top:50%;width:64px;height:64px;margin:-32px;border-radius:50%;background:#f2820c}
</style></head><body>
<img id="v" alt="">
<div id="s" role="status">接続中</div>
<div class="p" id="a" aria-label="操舵"><div class="k"></div></div>
<div class="p" id="b" aria-label="前進と後退"><div class="k"></div></div>
<script>
const $=i=>document.getElementById(i),val={a:0,b:0};let ws,seen=0;
function pad(id,vert){const e=$(id),k=e.firstElementChild;let pid=null;
 const set=x=>{val[id]=x;const m=(vert?e.clientHeight:e.clientWidth)/2-34;k.style.transform=vert?`translateY(${-x*m}px)`:`translateX(${x*m}px)`};
 const move=q=>{const r=e.getBoundingClientRect(),h=(vert?r.height:r.width)/2-34;
  const d=vert?r.top+r.height/2-q.clientY:q.clientX-r.left-r.width/2;set(Math.max(-1,Math.min(1,d/h)))};
 e.onpointerdown=q=>{if(pid!==null)return;pid=q.pointerId;e.setPointerCapture(pid);move(q)};
 e.onpointermove=q=>{if(q.pointerId===pid)move(q)};
 e.onpointerup=e.onpointercancel=e.onlostpointercapture=q=>{if(q.pointerId===pid){pid=null;set(0)}};
 return()=>{pid=null;set(0)}}
const ra=pad('a',false),rb=pad('b',true),stop=()=>{ra();rb();send()};
const curve=x=>x*(.5+.5*x*x);
function send(){if(ws&&ws.readyState===1&&ws.bufferedAmount<64)ws.send(curve(val.a).toFixed(3)+','+curve(val.b).toFixed(3))}
function connect(){ws=new WebSocket('ws://'+location.host+'/ws');
 ws.onmessage=m=>{seen=Date.now();$('s').textContent=m.data==='1'?'操縦できます':'他の端末が操縦中'};
 ws.onclose=()=>{$('s').textContent='切断。再接続中';setTimeout(connect,700)}}
function video(){$('v').src='http://'+location.hostname+':81/stream?'+Date.now()}
$('v').onerror=()=>setTimeout(video,1500);
document.addEventListener('visibilitychange',()=>{if(document.hidden)stop();else video()});
addEventListener('blur',stop);addEventListener('contextmenu',e=>e.preventDefault());
setInterval(()=>{if(!document.hidden)send();if(seen&&Date.now()-seen>1000&&ws.readyState===1)$('s').textContent='応答なし'},50);
connect();video();
</script></body></html>)HTML";
