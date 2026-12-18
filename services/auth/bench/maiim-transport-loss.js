'use strict';

// Exercise the same product client, UDP ingress and service as the baseline.
// Seed the two directions independently. Periodic drops can accidentally
// discard only requests or only ACKs at high loss.
const assert=require('node:assert/strict');
function lossProfile(percent,seed,mode) {
  assert.ok(Number.isInteger(percent) && percent>=0 && percent<=100);
  assert.ok(Number.isInteger(seed) && seed>0 && seed<=0xffffffff);
  assert.ok(['cold','chat','stop'].includes(mode));
  const stats={percent,seed,mode,up:[0,0],down:[0,0],times:[],sent:0};
  const generator=initial=>{
    let value=initial;
    return ()=>{
      value=(value+0x6d2b79f5)|0;
      let t=Math.imul(value^(value>>>15),1|value);
      t^=t+Math.imul(t^(t>>>7),61|t);
      return ((t^(t>>>14))>>>0)/4294967296;
    };
  };
  const random={up:generator(seed),down:generator(seed^0xa5a5a5a5)};
  function drop(direction) {
    const pair=stats[direction];
    ++pair[1];
    if (random[direction]()*100>=percent) return false;
    ++pair[0];
    return true;
  }

  async function measure({phone,owner,route,text,db,upgrades}) {
    const control=mode==='stop';
    const historyBody={owner_slot:'windows',session_id:'room',limit:8,before:''};
    const kind=control?'session.control':'session.input';
    const state=control?'applied':'received';
    const started=performance.now();
    let ended=false, current;
    const elapsed=()=>Math.round(performance.now()-started);
    const closed=phone.next('disconnected',undefined,300000).then(()=>{ended=true;return 'fallback';});
    const history=async channel=>{
      const page=await phone.request('history',historyBody);
      assert.equal(page.messages[0].parts[0].text,text);
      if (!ended || channel==='wss') stats.history=channel;
    };
    async function exercise() {
      for (let i=0;i<(control?1:20) && !ended;++i) {
        const start=performance.now(),request_id='intent'+i;
        current=request_id;
        const body=control?{...route,action:'stop',target_id:'turn',request_id}:
          {...route,text:'message '+i,request_id};
        ++stats.sent;
        // The owner is independent of the viewer. Commit on delivery even
        // when the admission response to the viewer was lost on the way.
        phone.send(control?kind:'session.submit',body);
        const matches=m=>m.kind===kind && m.payload.request_id===request_id;
        const item=(await owner.next('delivery',x=>x.type==='inbox' && x.messages.some(matches))).messages.find(matches);
        if (control) assert.equal(item.payload.turnId,'turn');
        else assert.equal(item.payload.text,body.text);
        const result=control?{ok:true,action:'stop',target_id:'turn'}:{ok:true,user_message_id:'user_'+i};
        await owner.request('session.commit',{session_epoch:route.session_epoch,input_id:item.id,
          from_slot:'ios_phone',from_login_session_id:'phone',session_id:'room',request_id,result});
        await phone.next('receipt',x=>x.type==='inbox' && x.messages.some(m=>
          m.kind==='session.receipt' && m.payload.request_id===request_id && m.payload.state===state &&
          (control?m.payload.result.target_id==='turn':m.payload.result.user_message_id===result.user_message_id)));
        if (ended) return;
        stats.times.push(Math.round(performance.now()-start));
        current=undefined;
      }
    }
    try {
      const outcome=await Promise.race([closed,Promise.all([control?history('quic'):null,exercise()])]);
      if (outcome==='fallback') {
        stats.disconnectMs=elapsed();
        await phone.next('connected');
        assert.equal(upgrades(),1);
        await phone.presence();
        stats.reconnectMs=elapsed();
        if (current) {
          // Read only: never submit a replacement operation on the new link.
          const lookup=await phone.request('session.query',{...route,request_ids:[current]});
          stats.lookup=lookup.receipts[0]?.state || 'absent';
        }
        if (control && !stats.history) await history('wss');
      } else assert.equal(upgrades(),0);
    } catch (err) {
      if (!err.message.includes(' timeout ')) throw err;
      ended=true;
      stats.timeout=err.message.split(' frames=')[0];
    }
    stats.elapsed=elapsed();
    stats.upgrades=upgrades();
    stats.rows=db.prepare('SELECT COUNT(*) n FROM sync_envelopes WHERE kind=?').get(kind).n;
    stats.committed=db.prepare('SELECT COUNT(*) n FROM maiim_session_receipts WHERE state=?').get(state).n;
    stats.distinct=db.prepare("SELECT COUNT(DISTINCT json_extract(payload,'$.request_id')) n FROM sync_envelopes WHERE kind=?").get(kind).n;
    assert.equal(stats.rows,stats.distinct);
    assert.ok(stats.rows<=stats.sent);
    console.log(JSON.stringify(stats));
  }
  return {drop,measure,stats};
}
module.exports={lossProfile};

// Summarize JSON lines from separate, fresh processes. Include unanswered
// attempts in sent, but never substitute their deadlines for receipt times.
if (require.main===module) {
  const results=require('node:fs').readFileSync(0,'utf8').trim().split('\n').map(line=>JSON.parse(line));
  for (const percent of new Set(results.map(row=>row.percent))) {
    for (const mode of ['cold','chat','stop']) {
      const group=results.filter(row=>row.percent===percent && row.mode===mode);
      if (!group.length) continue;
      assert.equal(new Set(group.map(row=>row.seed)).size,group.length,'duplicate seed');
      const sum=fn=>group.reduce((total,row)=>total+Number(fn(row)||0),0);
      const times=group.flatMap(row=>mode==='cold'?[row.elapsed]:row.times).sort((a,b)=>a-b);
      const quantile=q=>times[Math.ceil(q*times.length)-1]??null;
      const packets=key=>[sum(row=>row[key][0]),sum(row=>row[key][1])];
      console.log(JSON.stringify({percent,mode,runs:group.length,up:packets('up'),down:packets('down'),
        wss:sum(row=>row.upgrades),timeouts:sum(row=>!!row.timeout),attempts:sum(row=>row.sent),
        committed:sum(row=>row.committed),quicReceipts:sum(row=>row.times.length),
        recovered:sum(row=>['received','applied'].includes(row.lookup)),
        within3s:times.filter(t=>t<=3000).length,p50:quantile(0.5),p95:quantile(0.95),
        historyQuic:sum(row=>row.history==='quic'),historyWss:sum(row=>row.history==='wss')}));
    }
  }
}
