// A detail read is a short-lived rendezvous, not a delivery, command or history
// record. The owner and the workstation each use their own current authorization.
'use strict';
const {randomUUID}=require('node:crypto');

function studioDetails({authorize,json,now}) {
  const pending=new Map();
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
    if (pending.size>=128 || [...pending.values()].filter(p=>p.account===owner.account).length>=6) return fail(429);
    const requestId=randomUUID();
    const result=await new Promise(resolve=>{
      const timer=setTimeout(()=>{pending.delete(requestId);resolve(undefined);},8000);
      pending.set(requestId,{account:owner.account,query,finish(value){
        clearTimeout(timer);pending.delete(requestId);resolve(value);
      }});
    });
    if (result===undefined) return fail(504);
    if (result===null) return fail(404);
    // A login or scan may change while the HTTP response is waiting.
    const current=await authorize(headers);
    if (!match(current,query) || current.account!==owner.account || current.receiver!==owner.receiver) return fail(409);
    const reply={ok:true,...query,...result};
    if (Buffer.byteLength(JSON.stringify(reply))>32768) return fail(413);
    return json(200,reply);
  }
  function next(machine) {
    for (const [requestId,row] of pending) {
      if (!same(machine,row) || row.sent) continue;
      row.sent=true;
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
    return json(200,{ok:true});
  }
  return {read,next,reply};
}
module.exports={studioDetails};
