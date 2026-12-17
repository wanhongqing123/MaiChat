'use strict';

// Deterministic sensitivity experiment, not a TCP/QUIC implementation or a
// network measurement. Reuse identical per-hop loss sequences across policies.
// Queue at 256 kbit/s. Four legs plus a fixed 1 ms owner commit.
const trials=10000;
function random(seed) {
  // Mix adjacent hop seeds so their initial loss states are uncorrelated.
  let x=seed>>>0;
  return () => {
    x=(x+0x9e3779b9)>>>0;
    let v=Math.imul(x^(x>>>16),0x85ebca6b);
    v=Math.imul(v^(v>>>13),0xc2b2ae35);
    return ((v^(v>>>16))>>>0)/4294967296;
  };
}
function trace(seed,loss,model) {
  const rand=random(seed);
  let bad=rand()<loss;
  const values=[];
  return index=>{
    while (values.length<=index) {
      values.push(bad);
      bad = model==='iid' ? rand()<loss : (bad ? rand()>=.25 : rand()<.25*loss/(1-loss));
    }
    return values[index];
  };
}
const profiles=[
  ['shared-block',3072,200,1],['separate',0,200,1],
  ['small-retry',0,70,1],['independent',0,70,2]
];
function run(paths,weak,model,size,[name,queued,interval,links]) {
  let time=0,bytes=0,sends=0,drops=0;
  for (let hop=0;hop<4;hop++) {
    const impaired=weak==='both' || hop===0 || hop===3;
    const length=hop<2?size+180:200;
    if (hop===2) time++;
    if (!impaired) {time++;continue;}
    if (hop===3) time+=queued/32;
    let delivered=false;
    for(let attempt=0;time<3000 && !delivered;attempt++) {
      for(let link=0;link<links;link++) {
        bytes+=length;
        sends++;
        if (!paths[hop][link](model==='time'?Math.floor(time/100):attempt)) delivered=true;
        else drops++;
      }
      if (!delivered) time+=interval===200?Math.min(1600,interval*2**attempt):interval;
    }
    if (!delivered) return {time:Infinity,bytes,sends,drops};
    time+=60+length/32;
  }
  return {time,bytes,sends,drops};
}
for (const model of ['iid','burst','time']) for(const weak of ['one','both'])
  for(const loss of [.5,.6]) for(const size of [64,256,512,1024]) {
    const rows=profiles.map(()=>({times:[],bytes:0,sends:0,drops:0}));
    for(let i=0;i<trials;i++) {
      const paths=Array.from({length:4},(_,hop)=>[0,1].map(link=>
        trace(Math.imul(i*8+hop*2+link+1,2654435761),loss,model)));
      for(let n=0;n<profiles.length;n++) {
        const result=run(paths,weak,model,size,profiles[n]);
        const row=rows[n];
        row.times.push(result.time);
        for(const key of ['bytes','sends','drops']) row[key]+=result[key];
      }
    }
    rows.forEach((row,i)=>{
      row.times.sort((a,b)=>a-b);
      const latency=p=>row.times[Math.ceil(trials*p)-1]<=3000?row.times[Math.ceil(trials*p)-1]:'>3000';
      const inTime=row.times.filter(v=>v<=3000).length;
      console.log(JSON.stringify({model,weak,loss,size,policy:profiles[i][0],trials,inTime,
        timelyPercent:inTime/100,p95:latency(.95),p99:latency(.99),
        lossObserved:row.drops/row.sends,meanBytes:row.bytes/trials}));
    });
  }
