// A file snapshot needs its accepted FC1 summary. Do not infer the schema
// from client-supplied fields. Both kinds of detail require a live grant.
'use strict';
const {randomUUID}=require('node:crypto');

function studioDetails({authorize,json,now,history,wake}) {
  const pending=new Map();
  // Only newly accepted command summaries and FC1 cards request an archive copy.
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
    if (!match(owner,query)) return fail(403);
    const saved=history.snapshot(owner.account,query);
    const change=saved?.change===true;
    // Desktop text and generic tools never authorize a detail request.
    // Older live chat command lookups can still lack a history row.
    if (saved?.denied || (turn.startsWith('desktop-') && !change)) return fail(403);
    if (saved?.detail) return json(200,{ok:true,...query,...saved.detail});
    if (pending.size>=128 || [...pending.values()].filter(p=>p.account===owner.account).length>=6) return fail(429);
    const key=identity(owner.account,query);
    captures.delete(key);
    const requestId=randomUUID();
    const result=await new Promise(resolve=>{
      const timer=setTimeout(()=>{pending.delete(requestId);resolve(undefined);},8000);
      pending.set(requestId,{account:owner.account,query,change,finish(value){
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
    const stored=history.snapshot(owner.account,query,result);
    if (change) {
      if (!stored?.change || !stored.detail) return fail(409);
      return json(200,{ok:true,...query,...stored.detail});
    }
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
      const saved=history.snapshot(row.account,row.query);
      if (!saved || saved.denied || saved.detail) continue;
      const requestId=randomUUID();
      const timeout=setTimeout(()=>{
        pending.delete(requestId);
        wakeNext(machine);
      },8000);
      timeout.unref();
      pending.set(requestId,{...row,change:saved.change,archive:true,sent:true,finish(value) {
        clearTimeout(timeout);
        pending.delete(requestId);
        if (value && Buffer.byteLength(JSON.stringify({ok:true,...row.query,...value}))<=32768)
          history.snapshot(row.account,row.query,value);
      }});
      return {requestId,...row.query};
    }
  }
  function reply(machine,body) {
    const row=pending.get(body.requestId);
    if (!row || !row.sent || !same(machine,row)) return fail(403);
    if (body.detail===null) row.finish(null);
    else if (row.change) {
      const {content,truncated}=body.detail || {};
      // Leave space for routing keys inside the 32 KiB detail envelope.
      // Store the original UTF-8 text, never a command or a filesystem path.
      if (typeof content!=='string' || !content.isWellFormed() || typeof truncated!=='boolean' ||
          Object.keys(body.detail).length!==2) return fail(400);
      if (Buffer.byteLength(JSON.stringify(body.detail))>30000) return fail(413);
      row.finish({content,truncated});
    } else {
      const {command,output,truncated}=body.detail || {};
      if (body.detail?.content!==undefined || typeof command!=='string' || !command.trim() || typeof output!=='string' ||
          typeof truncated!=='boolean') return fail(400);
      row.finish({command,output,truncated});
    }
    wakeNext(machine);
    return json(200,{ok:true});
  }
  function wakeNext(machine) {
    // One poll can coalesce multiple file hints. Release the next read
    // even if the previous archive attempt timed out without a reply.
    if ([...pending.values()].some(p=>!p.sent && same(machine,p)) ||
        [...captures.values()].some(p=>same(machine,p))) wake?.(machine.account,machine.grant_id);
  }
  return {read,next,reply,capture};
}
module.exports={studioDetails};
