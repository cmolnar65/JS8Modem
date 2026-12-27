#pragma once
namespace js8modem {
inline constexpr char monitor_page[] = R"JS8HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>JS8Modem Monitor</title>
<style>body{font:15px system-ui;background:#101922;color:#dbe7ef;margin:1rem auto;max-width:1350px;padding:0 1rem}h1{font-size:1.5rem}section{background:#182632;border:1px solid #344858;border-radius:6px;margin:.8rem 0;padding:.8rem}canvas{width:100%;display:block;background:#050a10}#spectrum{height:90px}#waterfall{height:220px}pre{white-space:pre-wrap;overflow:auto;height:18rem;background:#09131c;padding:.5rem;margin:.4rem 0}button{background:#304b5c;color:white;border:1px solid #658596;border-radius:4px;padding:.4rem .8rem;margin-right:.5rem}.muted{color:#a8bdcb}#status{float:right}</style></head>
<body><h1>JS8Modem Monitor <span id="status" class="muted">Connecting</span></h1>
<section><strong>Audio spectrum and waterfall</strong> <div id="rigHealth"></div> <span id="radio" class="muted"></span> <span id="level" class="muted"></span><canvas id="spectrum" width="1000" height="90"></canvas><canvas id="waterfall" width="1000" height="220"></canvas><div class="muted">0 Hz &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; 1 kHz &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; 2 kHz &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; 3 kHz &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; 4 kHz — audio spectrum</div></section>
<section><strong>Traffic and transmission events</strong> <button id="trafficPause">Pause</button><button id="trafficClear">Clear</button><pre id="traffic"></pre></section>
<section><strong>Journal-style output</strong> <button id="logPause">Pause</button><button id="logClear">Clear</button><pre id="log"></pre></section>
<script>
'use strict';let trafficLast=0,logLast=0,trafficPaused=false,logPaused=false,lastSpectrum=0;
const $=id=>document.getElementById(id);const ctx=$('spectrum').getContext('2d'),wf=$('waterfall').getContext('2d');
function add(el,line){el.textContent+=line+'\n';if(el.textContent.length>150000)el.textContent=el.textContent.slice(-100000);el.scrollTop=el.scrollHeight}
for(const name of ['traffic','log']){ $(name+'Pause').onclick=()=>{if(name==='traffic')trafficPaused=!trafficPaused;else logPaused=!logPaused;$(name+'Pause').textContent=(name==='traffic'?trafficPaused:logPaused)?'Resume':'Pause'};$(name+'Clear').onclick=()=>{$(name).textContent=''}; }
// JS8Net-style adaptive noise floor and blue-to-red waterfall palette.
let floorDb=null, smoothBins=[];
function waterfallColor(t) {
  t=Math.max(0,Math.min(1,t));
  let r=0,g=0,b=0;
  if(t<0.25) b=Math.round(40+t/0.25*200);
  else if(t<0.5){const u=(t-0.25)/0.25;g=Math.round(u*230);b=Math.round(240-u*80)}
  else if(t<0.78){const u=(t-0.5)/0.28;r=Math.round(u*255);g=230+Math.round(u*25);b=Math.round(160*(1-u))}
  else {const u=(t-0.78)/0.22;r=255;g=Math.round(255*(1-u*0.85));b=Math.round(u*80)}
  return `rgb(${r},${g},${b})`;
}
function spectrum(s){
  if(!s||!Array.isArray(s.bins)||!s.bins.length||!s.bin_hz||s.sequence===lastSpectrum)return;
  lastSpectrum=s.sequence;
  const w=1000,h=90,range=40;
  // JS8Core reports linear power; convert to dB before adapting the scale.
  const raw=Array.from({length:w},(_,x)=>{
    const i=Math.min(s.bins.length-1,Math.floor(x*4000/w/s.bin_hz));
    return 10*Math.log10(Math.max(Number(s.bins[i])||0,1e-12));
  });
  const filtered=raw.map((v,i)=>0.25*(raw[i-1]??v)+0.5*v+0.25*(raw[i+1]??v));
  if(smoothBins.length!==w)smoothBins=filtered.slice();
  else for(let i=0;i<w;i++)smoothBins[i]=smoothBins[i]*0.72+filtered[i]*0.28;
  const sorted=smoothBins.slice().sort((a,b)=>a-b);
  const measured=sorted[Math.floor(sorted.length*0.2)];
  floorDb=floorDb===null?measured:floorDb*0.85+measured*0.15;
  const minDb=floorDb-2;
  ctx.fillStyle='#080c12';ctx.fillRect(0,0,w,h);
  ctx.strokeStyle='#38bdf8';ctx.beginPath();
  const values=smoothBins.map(db=>Math.max(0,Math.min(1,(db-minDb)/range)));
  for(let x=0;x<w;x++){const y=h-2-values[x]*(h-5);if(x===0)ctx.moveTo(x,y);else ctx.lineTo(x,y)}
  ctx.stroke();
  if(window.txOffset>=0&&window.txOffset<=4000){ctx.fillStyle='#ff5555';ctx.fillRect(window.txOffset*w/4000,0,2,h)}
  wf.drawImage($('waterfall'),0,0,w,219,0,1,w,219);
  for(let x=0;x<w;x++){wf.fillStyle=waterfallColor(values[x]);wf.fillRect(x,0,1,1)}
}
function displayRig(h) {
  const text = ['Rig '+h.connection_state, h.successful_connections+'/'+h.connection_attempts+' connected',
    h.consecutive_failures+' failures', 'PTT '+(h.ptt_confirmed?(h.ptt?'on':'off'):'unknown')];
  if(h.release_pending) text.push('WARNING: PTT release unconfirmed');
  if(h.next_retry_ms!==null) text.push('retry in '+Math.ceil(h.next_retry_ms/1000)+'s');
  if(h.last_successful_poll_age_ms!==null) text.push('last poll '+Math.floor(h.last_successful_poll_age_ms/1000)+'s ago');
  if(h.last_error) text.push('last error '+h.last_error+' ('+h.last_error_code+')');
  $('rigHealth').textContent=h.connection_state==='disabled'?'':text.join(' | ');
}
async function refresh(){try{const r=await fetch('/snapshot',{cache:'no-store'});if(!r.ok)throw Error(r.status);const d=await r.json();$('status').textContent='Connected';displayRig(d.rig_health);window.txOffset=d.tx_offset_hz;$('level').textContent=d.spectrum&&d.spectrum.bin_hz?'Audio level '+Number(d.spectrum.power_db).toFixed(1)+' dB (uncalibrated)':'';$('radio').textContent=d.tx_ptt_mode==='vox'?(d.configured_frequency_hz?'Configured dial '+d.configured_frequency_hz+' Hz (not radio-confirmed)':'Radio frequency unavailable')+'; TX offset '+d.tx_offset_hz+' Hz; VOX PTT unconfirmed':d.rig_frequency_hz?'Dial '+d.rig_frequency_hz+' Hz; TX offset '+d.tx_offset_hz+' Hz; USB RF '+(d.rig_frequency_hz+d.tx_offset_hz)+' Hz':'Rig frequency unavailable; TX offset '+d.tx_offset_hz+' Hz';spectrum(d.spectrum);if(!trafficPaused)for(const x of d.traffic){if(x.id<=trafficLast)continue;trafficLast=x.id;add($('traffic'),x.line)}if(!logPaused)for(const x of d.logs){if(x.id<=logLast)continue;logLast=x.id;add($('log'),x.line)}}catch(e){$('status').textContent='Disconnected';$('rigHealth').textContent='Rig status unknown';$('radio').textContent=''}finally{setTimeout(refresh,500)}}refresh();
</script></body></html>)JS8HTML";
}
