#include <Arduino.h>
#include "WebPage.h"

// Everything required by this view is served from the board, including
// styles and polling code. The browser only reads /api/status.
static const char DASHBOARD_HTML[] = R"HTML(<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>UWBG Power Converter</title>
<style>
:root{color-scheme:light;--ink:#17243c;--muted:#4e5d73;--line:#d9dfe9;--blue:#244c90;--green:#16654b;--amber:#805015;--red:#a02d38}
*{box-sizing:border-box}
body{margin:0;background:#f4f5f8;color:var(--ink);font:14px system-ui,sans-serif}
main{max-width:1140px;margin:auto;padding:24px 24px 30px}
header{display:grid;grid-template-columns:1fr auto 1fr;gap:12px;align-items:center;margin-bottom:19px}
h1,h2{font-family:"Times New Roman",Times,serif;font-weight:400}
h1{grid-column:2;margin:0;text-align:center;font-size:clamp(28px,4vw,42px);letter-spacing:-.025em}
.meta{color:var(--muted);font-size:12px}
.pill{justify-self:end;border:1px solid var(--line);border-radius:4px;padding:6px 9px;background:#fff;color:var(--muted);font-size:12px;font-weight:700}
.pill:before{content:"";display:inline-block;width:7px;height:7px;margin-right:7px;border-radius:50%;background:currentColor}
.ok{color:var(--green)}.wait{color:var(--amber)}.fault{color:var(--red)}
.pill.ok{background:#ecf6f0;border-color:#bfddcc}
.pill.wait{background:#fbf3e6;border-color:#e9d5b3}
.pill.fault{background:#fbefef;border-color:#edcbd0}
#faultBanner{padding:8px 12px;margin:0 0 12px;background:#fbefef;border-left:3px solid var(--red);color:var(--red);overflow-wrap:anywhere}
.grid{display:grid;grid-template-columns:minmax(0,1.35fr) minmax(0,1fr);
grid-template-areas:"boost stats" "loads relays";gap:14px;align-items:start}
.boost-panel{grid-area:boost}.load-panel{grid-area:loads}
.stats-panel{grid-area:stats}.relay-panel{grid-area:relays}
.panel{min-width:0;background:#fff;border:1px solid var(--line);border-top:2px solid var(--blue);border-radius:5px;overflow:hidden}
h2{font-size:23px;line-height:1.05;margin:0;padding:9px 12px;border-bottom:1px solid var(--line)}
table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}
.power-table{table-layout:fixed}
.power-table thead th[data-measurement]{width:18%}
th,td{border-bottom:1px solid var(--line);padding:6px 12px;text-align:left}
thead th{background:#f7f9fc;color:var(--muted);font-size:11px}
tbody th{font-weight:500}tbody tr:last-child>*{border-bottom:0}tbody tr:nth-child(even){background:#fafbfd}
td,thead th:not(:first-child){text-align:right;white-space:nowrap}
td{font-weight:650}
.trend-legend{display:flex;justify-content:center;align-items:center;flex-wrap:wrap;
gap:5px 8px;margin:0 0 14px;color:var(--muted);font-size:12px}
.trend-legend [data-trend]{padding:3px 7px;border-radius:4px}
[data-trend="rising"]{background:#e5eefc;color:#214688}
[data-trend="falling"]{background:#f0e8f7;color:#653e83}
[data-trend="steady"]{background:#e4f2ea;color:#14573f}
[data-trend="settling"]{background:#edf0f4;color:var(--muted)}
.trend-mark{margin-left:2px;text-align:center}
[data-measurement="voltage"]{color:#1e4e9a}
[data-measurement="current"]{color:#096561}
[data-measurement="power"]{color:#653b85}
[data-measurement="duty"]{color:#374d75}
[data-measurement="efficiency"]{color:#1d663e}
[data-measurement="temperature"]{color:#3d5064}
.relay-list{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:1px;
margin:0;background:var(--line)}
.relay-item{min-width:0;background:#fff;padding:6px 10px;display:grid;
grid-template-columns:minmax(0,1fr) auto;align-items:center;gap:8px}
.relay-item dt{font-weight:550;overflow-wrap:anywhere}
.relay-item dd{max-width:92px;margin:0;padding:2px 7px;border-radius:4px;
background:#edf1f6;color:var(--muted);font-size:12px;font-weight:700;text-align:center}
.relay-item dd.ok{background:#ecf6f0;color:var(--green)}
.relay-item dd.wait{background:#fbf3e6;color:var(--amber)}
@media(max-width:960px){
.relay-list{grid-template-columns:minmax(0,1fr)}
.relay-item dd{max-width:none}
}
@media(max-width:720px){
main{padding:18px 12px 24px}
.grid{grid-template-columns:minmax(0,1fr);grid-template-areas:"boost" "loads" "stats" "relays"}
.power-table{table-layout:auto}
header{grid-template-columns:1fr auto;gap:8px}h1{grid-column:1/-1;grid-row:1}
.meta,.pill{grid-row:2}th,td{padding-inline:9px}
}
@media(max-width:380px){body{font-size:12px}th,td{padding-inline:6px}}
</style>
<main>
<header>
  <span class="meta">GIGA R1 WiFi &middot; Read-only</span>
  <h1>UWBG Power Converter</h1>
  <span class="pill" id="statusPill" role="status">Connecting</span>
</header>
<p id="faultBanner" role="alert" hidden></p>
<div class="trend-legend">
  <span>5-second trend</span>
  <span data-trend="rising">&uarr; Rising</span>
  <span data-trend="falling">&darr; Falling</span>
  <span data-trend="steady">&mdash; Steady</span>
  <span data-trend="settling">&middot; Settling</span>
</div>
<div class="grid">
  <section class="panel boost-panel" aria-labelledby="boostTitle">
    <h2 id="boostTitle">Boost Side</h2>
    <table class="power-table" aria-labelledby="boostTitle">
      <thead><tr><th scope="col">Point</th><th scope="col" data-measurement="voltage">V</th><th scope="col" data-measurement="current">A</th><th scope="col" data-measurement="power">W</th></tr></thead>
      <tbody id="boostRows"></tbody>
    </table>
  </section>
  <section class="panel load-panel" aria-labelledby="loadTitle">
    <h2 id="loadTitle">Load Side</h2>
    <table class="power-table" aria-labelledby="loadTitle">
      <thead><tr><th scope="col">Point</th><th scope="col" data-measurement="voltage">V</th><th scope="col" data-measurement="current">A</th><th scope="col" data-measurement="power">W</th></tr></thead>
      <tbody id="loadRows"></tbody>
    </table>
  </section>
  <section class="panel stats-panel" aria-labelledby="statsTitle">
    <h2 id="statsTitle">Converter Performance</h2>
    <table aria-labelledby="statsTitle"><tbody id="statRows"></tbody></table>
  </section>
  <section class="panel relay-panel" aria-labelledby="relayTitle">
    <h2 id="relayTitle">Relays</h2>
    <dl class="relay-list" id="relayRows"></dl>
  </section>
</div>
</main>
<script>
const boostLabels=[
  ['solar','Solar'],['wind','Wind'],['extBattery','External battery'],
  ['battery','Battery / boost output']
];
const loadLabels=[
  ['load','Total load'],['load1','Data center'],
  ['load2','EV charging'],['load3','LED lamp'],['load4','Other load']
];
const relayLabels=[
  ['SOLAR','Solar'],['WIND','Wind'],['EXT_BATT_SRC','External battery (source)'],
  ['EXT_BATT_WIND','External battery (wind motor)'],['LOAD_DC','Data center load'],
  ['LOAD_EV','EV charging load'],['LOAD_LED','LED lamp load'],['LOAD_OTHER','Other load']
];
const powerFields=[['v','V','voltage'],['i','A','current'],['w','W','power']];
const statLabels=[
  ['dutyPercent','Boost duty cycle','%','duty'],['buckDutyPercent','Buck duty cycle','%','duty'],
  ['efficiencyPercent','Efficiency','%','efficiency'],
  ['boostC','Boost GaN temperature','\u00b0C','temperature'],
  ['buckC','Buck GaN temperature','\u00b0C','temperature']
];
const trendWindow=5, steadyTime=3, maxGap=4.5;
const trendBuffers={V:0.20,A:0.05,W:0.25,'%':1,'\u00b0C':0.5};
const trendMarks={
  rising:['\u2191','Rising'],falling:['\u2193','Falling'],
  steady:['\u2014','Steady'],settling:['\u00b7','Settling']
};
const samples=[];

function makeRows(id,labels,powerColumns=false){
  const table=document.getElementById(id);
  return labels.map(([key,label,unit,measurement])=>{
    const row=table.insertRow(), title=document.createElement('th');
    title.scope='row';
    title.textContent=label;
    row.appendChild(title);
    const measurements=powerColumns?powerFields.map(field=>field[2]):[measurement];
    const cells=measurements.map(kind=>{
      const cell=row.insertCell();
      const value=document.createElement('span');
      const mark=document.createElement('span');
      value.textContent='\u2014';
      value.dataset.measurement=kind;
      mark.className='trend-mark';
      mark.setAttribute('role','img');
      mark.hidden=true;
      cell.append(value,mark);
      return {cell,value,mark};
    });
    return {key,unit,cells};
  });
}
const power=[
  ...makeRows('boostRows',boostLabels,true),
  ...makeRows('loadRows',loadLabels,true)
];
const stats=makeRows('statRows',statLabels);
const relayList=document.getElementById('relayRows');
const relays=relayLabels.map(([key,label])=>{
  const item=document.createElement('div');
  const name=document.createElement('dt');
  const state=document.createElement('dd');
  item.className='relay-item';
  name.textContent=label;
  state.textContent='\u2014';
  item.append(name,state);
  relayList.appendChild(item);
  return {key,state};
});
const pill=document.getElementById('statusPill');
const banner=document.getElementById('faultBanner');

function show(node,text,style=''){
  if(node.textContent!==text) node.textContent=text;
  if(node.className!==style) node.className=style;
}
function number(value,digits,unit=''){
  return Number.isFinite(value) ? value.toFixed(digits)+unit : '\u2014';
}

function trendAt(index,read,buffer){
  const latest=read(samples[index].data);
  if(!Number.isFinite(latest)) return '';
  const target=samples[index].time-trendWindow;
  for(let i=index-1;i>=0;i--){
    if(samples[i+1].time-samples[i].time>maxGap) return '';
    const earlier=read(samples[i].data);
    if(!Number.isFinite(earlier)) return '';
    if(samples[i].time>target) continue;
    const delta=latest-earlier;
    return Math.abs(delta)<=buffer+1e-9?'steady':delta>0?'rising':'falling';
  }
  return '';
}

function readingTrend(read,unit){
  const end=samples.length-1;
  if(end<1) return '';
  const buffer=trendBuffers[unit];
  const direction=trendAt(end,read,buffer);
  if(direction!=='steady') return direction;
  for(let i=end-1;i>=0;i--){
    if(trendAt(i,read,buffer)!=='steady') break;
    if(samples[end].time-samples[i].time>=steadyTime) return 'steady';
  }
  return 'settling';
}

function updateReading({cell,value,mark},data,read,unit,digits,suffix=''){
  show(value,number(read(data),digits,suffix));
  const trend=data?readingTrend(read,unit):'';
  if((cell.dataset.trend||'')===trend) return;
  if(trend){
    const [symbol,label]=trendMarks[trend];
    cell.dataset.trend=trend;
    mark.textContent=symbol;
    mark.title=label;
    mark.setAttribute('aria-label',label);
    mark.hidden=false;
  }else{
    delete cell.dataset.trend;
    mark.hidden=true;
  }
}

function render(data,time=performance.now()/1000){
  if(data){
    samples.push({time,data});
    while(samples[0].time<time-15) samples.shift();
  }else{
    samples.length=0;
  }
  const state=!data?'GIGA unreachable':data.faulted?'Fault':data.remoteStopped?'Charging stopped':'Online';
  const style=!data?'':data.faulted?' fault':data.remoteStopped?' wait':' ok';
  show(pill,state,'pill'+style);
  document.title=(data?.faulted?'[FAULT] ':'')+'UWBG Power Converter';
  show(banner,data?.faulted?'Fault: '+(data.faultReason||'Unknown cause'):'');
  banner.hidden=!data?.faulted;

  for(const {key,cells} of power){
    powerFields.forEach(([field,unit],i)=>{
      updateReading(cells[i],data,d=>d?.power?.[key]?.[field],unit,2);
    });
  }
  for(const {key,unit,cells} of stats){
    const read=unit==='%'?d=>d?.[key]:d=>d?.temps?.valid?d.temps[key]:null;
    updateReading(cells[0],data,read,unit,1,' '+unit);
  }
  for(const {key,state} of relays){
    const relay=data?.relays?.[key];
    if(!relay) show(state,'\u2014');
    else if(relay.actual!==relay.desired){
      show(state,relay.actual?'On \u00b7 Off requested':'Off \u00b7 On requested','wait');
    }else{
      show(state,relay.actual?'On':'Off',relay.actual?'ok':'');
    }
  }
}

async function refresh(){
  const request=new AbortController();
  const timeout=setTimeout(()=>request.abort(),4000);
  try{
    const response=await fetch('/api/status',{cache:'no-store',signal:request.signal});
    if(!response.ok) throw Error('Status unavailable');
    const data=await response.json();
    render(data.error?null:data);
  }catch{
    render(null);
  }finally{
    clearTimeout(timeout);
    setTimeout(refresh,2000);
  }
}
refresh();
</script>
</html>)HTML";

static bool sendBytes(WiFiClient& client, const char* bytes, size_t length,
                      unsigned long started) {
  constexpr unsigned long SEND_BUDGET_MS = 50;
  while (length != 0) {
    const unsigned long elapsed = millis() - started;
    if (elapsed >= SEND_BUDGET_MS) return false;
    client.setSocketTimeout(SEND_BUDGET_MS - elapsed);
    const size_t sent = client.write(reinterpret_cast<const uint8_t*>(bytes), length);
    if (sent == 0) return false;
    bytes += sent;
    length -= sent;
  }
  return true;
}

void webPage_send(WiFiClient& client) {
  char header[160];
  const size_t pageLength = sizeof(DASHBOARD_HTML) - 1;
  const int headerLength = snprintf(header, sizeof(header),
      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
      "Connection: close\r\nContent-Length: %lu\r\n\r\n",
      (unsigned long)pageLength);
  const unsigned long started = millis();
  if (headerLength > 0 && headerLength < (int)sizeof(header) &&
      sendBytes(client, header, headerLength, started)) {
    sendBytes(client, DASHBOARD_HTML, pageLength, started);
  }
  client.stop();
}
