// The gateway owns framing and TLS. This endpoint borrows the authenticated
// workstation mailbox only. Never install an account presence or owner route.
'use strict';

const {createHash}=require('node:crypto');
const binding=account=>createHash('sha256').update('studio-roster-v1\0'+account).digest('hex');
const operations=new Set(['roster','poll','ack','defer','send','upload','download','detail-reply']);
const budget=op=>op==='detail-reply'?32768:['send','upload','enqueue'].includes(op)?12288:4096;

function studioStream({authorize,now,db}) {
  // One timer per authenticated installation, reconstructed from the same
  // durable deferral marks after reconnect. No background HTTP polling.
  const retry=db.prepare(`SELECT MIN(m.retry_at) FROM maiim_pending p
    JOIN maiim_delivery_marks m ON p.receipt=m.receipt AND m.receiver=p.viewer
    WHERE p.account_id=? AND p.viewer=? AND p.expires>m.retry_at AND m.retry_at>?`).pluck();
  const active=new Map();
  const key=(account,grant)=>JSON.stringify([account,grant]);
  async function identify(headers) {
    if (!/^Bearer mi1_[A-Za-z0-9_-]{43}$/.test(headers?.authorization)) return null;
    const who=await authorize(headers);
    if (!who || !who.grant_id || who.device==='owner' || who.expires<=now() ||
        !who.devices.some(d=>d.device_id===who.device && d.transport==='maiim' && d.expires>now() &&
          d.grant_id===who.grant_id && d.im_user_id===who.sender)) return null;
    return {accountId:who.account,slot:'studio',loginSessionId:who.grant_id,device:who.device,
      expires:who.expires,workstation:true};
  }

  // Called after committing a delivery or scheduling a detail read. Signals
  // are hints only. Poll and settle always recheck the original grant.
  function wake(account,grant) {
    active.get(key(account,grant))?.changed();
  }

  function rosterChanged(scope,exclude) {
    for (const listener of active.values())
      if (listener.scope===scope && listener!==exclude) listener.changed(true);
  }

  function connect(socket,headers,principal,send,handle,closed,observe) {
    const {accountId,loginSessionId}=principal;
    const route=key(accountId,loginSessionId);
    let alive=true,notifying=false,again=false,refresh=false;
    let since=now(),frames=0,queued=0;
    let lane=Promise.resolve(),timer,drain;
    let denied=false;
    function schedule() {
      clearTimeout(timer);
      if (!authorized()) return;
      const at=now(),deadline=retry.get(accountId,'studio:'+loginSessionId,at);
      if (deadline) timer=setTimeout(()=>{ changed(); schedule(); },deadline-at+1);
    }
    const current=()=>socket.readyState===1 && active.get(route)===entry;
    const authorized=()=>current() && !denied;
    const terminate=()=>socket.terminate();
    const denial={statusCode:401,body:{error:'Studio authorization required'}};
    // A disconnect has no authentication semantics on QUIC. Wake an idle
    // client once so it can receive a correlated 401. Only denial responses
    // are allowed during this fixed drain, including for in-flight requests.
    function deny(wakeClient) {
      if (!authorized()) return;
      denied=true;
      clearTimeout(timer);
      clearTimeout(expiry);
      clearInterval(heartbeat);
      drain=setTimeout(terminate,5000);
      if (wakeClient && !send(socket,{type:'studio.changed'})) terminate();
    }
    async function changed(roster=false) {
      if (!authorized()) return;
      refresh ||= roster;
      if (notifying) { again=true;return; }
      notifying=true;
      try {
        do {
          again=false;
          const renewed=await identify(headers);
          if (!authorized()) return;
          if (!renewed || renewed.accountId!==accountId || renewed.loginSessionId!==loginSessionId ||
              renewed.device!==principal.device) return deny(true);
          const hint=refresh?{type:'studio.changed',roster:true}:{type:'studio.changed'};
          refresh=false;
          if (!send(socket,hint)) return terminate();
        } while (again);
      } catch { terminate(); }
      finally { notifying=false; }
    }
    const entry={changed,terminate,scope:binding(accountId)};
    const previous=active.get(route);
    active.set(route,entry);
    previous?.terminate();
    const expiry=setTimeout(()=>deny(true),Math.max(1,principal.expires-now()));
    const heartbeat=setInterval(()=>{
      if (!current() || !alive) return terminate();
      alive=false;
      socket.ping();
    },25000);
    socket.on('pong',()=>{alive=true;});
    socket.on('error',terminate);
    socket.once('close',()=>{
      clearTimeout(drain);
      clearTimeout(expiry);
      clearTimeout(timer);
      clearInterval(heartbeat);
      if (active.get(route)===entry) {
        active.delete(route);
        rosterChanged(entry.scope);
      }
      closed();
    });
    socket.on('message',(bytes,binary)=>{
      if (!current()) return;
      if (now()-since>=60000) { since=now();frames=0; }
      if (binary || ++frames>600 || queued>=64 || bytes.length>34*1024) return terminate();
      let request;
      try { request=JSON.parse(bytes.toString('utf8')); } catch { return terminate(); }
      const {id,op,body}=request||{};
      if (typeof id!=='string' || !/^[A-Za-z0-9_-]{1,64}$/.test(id) ||
          typeof op!=='string' || !op.startsWith('studio.') || !operations.has(op.slice(7)) ||
          !body || typeof body!=='object' || Array.isArray(body)) return terminate();
      observe?.(op);
      const action=op.slice(7);
      ++queued;
      lane=lane.then(async()=>{
        if (!current()) return;
        let response;
        if (denied) response=denial;
        else if (Buffer.byteLength(JSON.stringify(body))>budget(action))
          response={statusCode:413,body:{error:'Request is too large'}};
        else {
          try { response=await handle(action,body,headers,{principal,current:authorized}); }
          catch (error) {
            response={statusCode:error?.code==='AUTH_UNAVAILABLE'?503:500,body:{error:'Studio service unavailable'}};
          }
        }
        if (!current()) return;
        if (response.statusCode===401) deny(false);
        if (denied) response=denial;
        if (!send(socket,{type:'response',id,status:response.statusCode,body:response.body})) return terminate();
        if (response.statusCode===200 && ['ack','defer'].includes(action)) schedule();
      }).catch(terminate).finally(()=>{--queued;});
    });
    schedule();
    rosterChanged(entry.scope,entry);
    // Include messages committed while the handshake was in flight.
    changed();
  }
  return {identify,connect,wake,rosterChanged};
}
module.exports={studioStream,budget,binding};
