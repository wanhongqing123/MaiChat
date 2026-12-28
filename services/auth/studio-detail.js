// Details belong only to previously accepted command summaries. A cached
// response still requires the same live grant as a workstation request.
'use strict';
const {randomUUID}=require('node:crypto');

function studioDetails({authorize,json,now,history,wake}) {
  const pending=new Map();
  // Only newly accepted chat command summaries can request an archive copy.
  // Do not backfill old tasks. This is the same bounded, read-only lookup
  // used by the phone. It never enters the execution queue.
  const captures=new Map();
  const identity=(account,q)=>JSON.stringify([account,q.device,q.grant,q.session,q.turn,q.item]);
  function capture(account,query) {
    if (captures.size>=512) captures.delete(captures.keys().next().value);
    captures.set(identity(account,query),{account,query,until:now()+60000});
    queueMicrotask(()=>wake?.(account,query.grant));
  }
  const valid=value=>typeof value==='string' && /^[A-Za-z0-9_:@.-]{1,96}$/.test(value);
  const match=(owner,q)=>owner?.device==='owner' && owner.expires>now() &&
    owner.devices.some(d=>d.transport==='maiim' && d.device_id===q.device &&
      d.grant_id===q.grant && d.expires>now());
  const same=(machine,row)=>machine?.device===row.query.device && machine.account===row.account &&
    machine.grant_id===row.query.grant && machine.expires>now();
  const fail=status=>json(status,{error:'Studio detail unavailable'});

  async function read(owner,body,headers) {
    const {device,grant,session,turn,item}=body;
    const query={device,grant,session,turn,item};
    if (![device,grant,session,turn,item].every(valid) || !/^[0-9a-f]{64}$/.test(item)) return fail(400);
    // Workstation-originated public text never had a user input or tool grant.
    if (turn.startsWith('desktop-') || !match(owner,query)) return fail(403);
    const saved=history?.command(owner.account,query);
    if (saved) return json(200,{ok:true,...query,...saved});
    if (pending.size>=128 || [...pending.values()].filter(p=>p.account===owner.account).length>=6) return fail(429);
    const key=identity(owner.account,query);
    captures.delete(key);
    const requestId=randomUUID();
    const result=await new Promise(resolve=>{
      const timer=setTimeout(()=>{pending.delete(requestId);resolve(undefined);},8000);
      pending.set(requestId,{account:owner.account,query,finish(value){
        clearTimeout(timer);pending.delete(requestId);resolve(value);
      }});
      wake?.(owner.account,grant);
    });
    if (result===undefined) return fail(504);
    if (result===null) return fail(404);
    // A login or scan may change while the HTTP response is waiting.
    const current=await authorize(headers);
    if (!match(current,query) || current.account!==owner.account || current.receiver!==owner.receiver) return fail(409);
    const reply={ok:true,...query,...result};
    if (Buffer.byteLength(JSON.stringify(reply))>32768) return fail(413);
    history?.command(owner.account,query,result);
    return json(200,reply);
  }
  function next(machine) {
    for (const [requestId,row] of pending) {
      if (!same(machine,row) || row.sent) continue;
      row.sent=true;
      return {requestId,...row.query};
    }
    if (pending.size>=128 || [...pending.values()].some(r=>r.archive && same(machine,r))) return;
    for (const [key,row] of captures) {
      if (row.until<=now()) { captures.delete(key); continue; }
      if (!same(machine,row)) continue;
      captures.delete(key);
      const requestId=randomUUID();
      const timeout=setTimeout(()=>pending.delete(requestId),8000);
      timeout.unref();
      pending.set(requestId,{...row,archive:true,sent:true,finish(value) {
        clearTimeout(timeout);
        pending.delete(requestId);
        if (value && Buffer.byteLength(JSON.stringify({ok:true,...row.query,...value}))<=32768)
          history.command(row.account,row.query,value);
      }});
      return {requestId,...row.query};
    }
  }
  function reply(machine,body) {
    const row=pending.get(body.requestId);
    if (!row || !row.sent || !same(machine,row)) return fail(403);
    if (body.detail===null) row.finish(null);
    else {
      const {command,output,truncated}=body.detail || {};
      if (typeof command!=='string' || !command.trim() || typeof output!=='string' ||
          typeof truncated!=='boolean') return fail(400);
      row.finish({command,output,truncated});
    }
    // The last poll may have coalesced several requests. Unblock the
    // next one without requiring a permanent HTTP timer.
    if ([...pending.values()].some(p=>!p.sent && same(machine,p)) ||
        [...captures.values()].some(p=>same(machine,p))) wake?.(machine.account,machine.grant_id);
    return json(200,{ok:true});
  }
  return {read,next,reply,capture};
}
module.exports={studioDetails};
