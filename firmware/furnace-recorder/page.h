#pragma once

static const char PAGE_HTML[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Furnace recorder</title>
<style>
:root{color-scheme:light dark}
body{font:16px system-ui,sans-serif;max-width:680px;margin:0 auto;padding:16px}
h1{font-size:1.3rem}h2{font-size:1.05rem;margin-top:1.6rem}
img{width:100%;aspect-ratio:4/3;background:#000;border-radius:6px}
label{display:block;margin:.7rem 0}input[type=range]{width:100%}
button{font:inherit;padding:.5rem 1rem}
#state{font-weight:600}table{border-collapse:collapse}td{padding:.15rem .8rem .15rem 0}
</style></head><body>
<h1>Furnace recorder</h1>
<p><span id="state" role="status">Connecting…</span> <button id="rec" disabled>…</button></p>
<img id="view" alt="Live camera view">
<h2>Camera</h2>
<label><input type="checkbox" id="auto"> Auto exposure (for aiming only; turn off to record)</label>
<label>Exposure <output id="exposureV"></output><input type="range" id="exposure" min="0" max="1200"></label>
<label>Gain <output id="gainV"></output><input type="range" id="gain" min="0" max="30"></label>
<label><input type="checkbox" id="flip"> Flip upside down</label>
<label><input type="checkbox" id="mirror"> Mirror</label>
<h2>Status</h2><table id="stats"></table>
<h2>Recordings</h2>
<p>Live view pauses during a download; recording continues.</p>
<button id="list">Show recordings</button><ul id="files"></ul>
<script>
const $=id=>document.getElementById(id);let on=false,first=true;
const post=(u,b)=>fetch(u,{method:'POST',body:new URLSearchParams(b)});
async function status(){
  try{
    const s=await(await fetch('/status')).json();on=s.wanted;
    $('state').textContent=s.recording?'Recording '+s.file:!s.sd?'No usable SD card':s.wanted?'Starting…':'Stopped. Safe to remove the card.';
    $('rec').textContent=on?'Stop recording':'Start recording';$('rec').disabled=false;
    if(first){for(const k of['auto','flip','mirror'])$(k).checked=!!s[k];
      for(const k of['exposure','gain']){$(k).value=s[k];$(k+'V').textContent=s[k]}lock();first=false}
    const rows={Clock:s.time,Furnace:s.stage,'Last event':s.event,'Ignitor glow':s.glowing?'Yes':'No','Orange pixels':s.orange,'Sound level':s.rms,'Card free':(s.free_mb/1024).toFixed(1)+' GB','Finished files':s.segments,
      'Missing frames':s.frames_missing,'Lost 0.2 s blocks':s.blocks_dropped,'Card errors':s.sd_errors,
      'Wi-Fi signal':s.rssi+' dBm','Chip temperature':s.chip_c+' °C'};
    $('stats').replaceChildren(...Object.entries(rows).map(([k,v])=>{const r=document.createElement('tr');
      for(const t of[k,v]){const d=document.createElement('td');d.textContent=t;r.append(d)}return r}));
  }catch(e){$('state').textContent='Not responding'}
  setTimeout(status,2000)}
const lock=()=>{$('exposure').disabled=$('gain').disabled=$('auto').checked};
for(const k of['auto','flip','mirror'])$(k).onchange=()=>{lock();post('/set',{[k]:$(k).checked?1:0})};
for(const k of['exposure','gain']){$(k).oninput=()=>$(k+'V').textContent=$(k).value;$(k).onchange=()=>post('/set',{[k]:$(k).value})}
$('rec').onclick=async()=>{$('rec').disabled=true;await post('/record',{on:on?0:1})};
$('list').onclick=async()=>{const f=(await(await fetch('/files')).json()).sort().reverse();
  $('files').replaceChildren(...f.map(n=>{const l=document.createElement('li'),a=document.createElement('a');
    a.href='/dl?f='+encodeURIComponent(n);a.textContent=n;l.append(a);return l}))};
const next=ms=>setTimeout(()=>{$('view').src='/jpg?'+Date.now()},ms);
$('view').onload=()=>next(300);$('view').onerror=()=>next(3000);
status();next(0);
</script></body></html>)HTML";
