'use strict';

// One elected Session worker at a time. Every public response, direct
// delivery and live notification must follow the durable fencing check.
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
const {restore,schema}=require('./maiim-ledger');

const unavailable=()=>({statusCode:503,body:{error:'Session writer unavailable'}});
const reject=()=>{throw Error('Inactive Session term');};

function gatedService({db,authorize,friendAccess,commit,valid,retire,drain}) {
  let tail=Promise.resolve(), effects=null, queued=0;
  const validated=new WeakMap();
  const raw=createSessionSyncService({db,shortPoll:true,friendAccess,authorize:headers=>validated.get(headers)});
  // Serialize the in-memory write set, including a command's first checkout.
  // Only the holder of the current grant can commit it. An ambiguous response
  // invalidates the entire copy; never send the batch twice.
  function submit(action) {
    if (!valid() || queued>=2048) return Promise.resolve(unavailable());
    ++queued;
    const task=tail.then(async ()=>{
      if (!valid()) return unavailable();
      effects=[];
      try {
        db.exec('BEGIN IMMEDIATE');
        const result=await action();
        const changes=drain();
        if (!valid()) reject();
        await commit(changes);
        if (!valid()) reject();
        db.exec('COMMIT');
        const listeners=effects;
        effects=null;
        for (const invoke of listeners) {
          if (!valid()) return unavailable();
          invoke();
        }
        return result;
      } catch {
        if (db.open && db.inTransaction) db.exec('ROLLBACK');
        effects=null;
        retire();
        return unavailable();
      }
    }).finally(()=>{--queued;});
    tail=task.catch(()=>{retire();});
    return task;
  }
  const deferred=handler=>(...args)=>{
    if (effects) effects.push(()=>handler(...args));
  };
  return {
    async handle(request) {
      if (!valid()) return unavailable();
      const headers={...request.headers};
      const principal=await authorize(headers);
      if (!principal) return {statusCode:401,body:{error:'Authentication required'}};
      validated.set(headers,principal);
      return submit(()=>raw.handle({...request,headers}));
    },
    subscribe(principal,mailbox,catalog) {
      return raw.subscribe(principal,deferred(mailbox),deferred(catalog));
    },
    observe(principal,forward) {
      return raw.observe(principal,forward && deferred(forward));
    },
    markDisconnected(principal) {return submit(()=>raw.markDisconnected(principal));},
    cleanup() {return submit(()=>raw.cleanup());},
    idle:()=>tail
  };
}

// call() is authenticated by the transport. The ledger's clock decides
// ownership. A conservative local timer stops even a partitioned process.
function createCandidate({id,call,authorize,friendAccess,activate,route=()=>{},pollMs=750,
                          now=()=>performance.now(),onError=()=>{}}) {
  const empty=openSessionSyncStore(':memory:');
  const signature=schema(empty).signature;
  empty.close();
  let term=null, stopped=false, polling=false, pollTimer, lastRoute='';
  function publish(view) {
    const key=JSON.stringify([view?.primary,view?.epoch]);
    if (key===lastRoute) return;
    lastRoute=key;
    route(view?.primary||null,view?.epoch||null);
  }
  const valid=t=>!stopped && term===t && now()<t.deadline;
  function revoke(t) {
    if (term!==t) return;
    term=null;
    clearTimeout(t.timer);
    clearInterval(t.renew);
    clearInterval(t.maintenance);
    publish(null);
    t.close?.();
    Promise.resolve(t.service?.idle()).finally(()=>{if (t.db.open) t.db.close();});
  }
  function arm(t,start) {
    if (term!==t || now()>=start+t.ttl || now()>=t.deadline) reject();
    t.deadline=start+t.ttl;
    clearTimeout(t.timer);
    t.timer=setTimeout(()=>revoke(t),Math.max(1,t.deadline-now()));
  }
  async function promote(grant,start) {
    const t={db:openSessionSyncStore(':memory:'),deadline:Infinity,ttl:grant.ttl,seq:0};
    term=t;
    // Relinquishing is safe only after local admissions have stopped.
    t.release=()=>call('release',{token:grant.token});
    async function request(op,body={}) {
      if (!valid(t)) reject();
      const result=await call(op,{...body,token:grant.token});
      if (result.fenced || !valid(t)) reject();
      return result;
    }
    try {
      arm(t,start);
      let renewing=false;
      t.renew=setInterval(async ()=>{
        if (renewing || !valid(t)) return;
        renewing=true;
        const sent=now();
        try {
          if (t.healthy && !t.healthy()) reject();
          const response=await request('renew');
          if (response.epoch!==grant.epoch) reject();
          arm(t,sent);
        } catch {revoke(t);}
        finally {renewing=false;}
      },Math.max(25,Math.floor(t.ttl/4)));
      const drain=await restore(t.db,request,grant);
      if (!valid(t)) reject();
      const commit=async changes=>{
        const seq=++t.seq;
        const result=await request('commit',{seq,changes});
        if (result.seq!==seq || result.epoch!==grant.epoch) reject();
      };
      const usable=()=>valid(t) && t.ready;
      t.service=gatedService({db:t.db,authorize,friendAccess,commit,valid:usable,retire:()=>revoke(t),drain});
      const listener=await activate(t.service,usable,()=>revoke(t));
      if (!valid(t)) {listener.close();reject();}
      t.close=listener.close;
      t.healthy=listener.healthy;
      const ready=await request('ready');
      if (ready.primary!==id || ready.epoch!==grant.epoch) reject();
      t.ready=true;
      publish(ready);
      t.maintenance=setInterval(()=>t.service.cleanup(),60000);
    } catch {revoke(t);onError('activation');}
  }
  async function tick() {
    if (stopped || polling || term) return;
    polling=true;
    const start=now();
    try {
      const result=await call('claim',{signature});
      if (stopped) return;
      if (result.token) await promote(result,start);
      else publish(result);
    } catch {publish(null);onError('coordination');}
    finally {polling=false;}
  }
  return {
    start() {
      if (stopped || pollTimer) return;
      pollTimer=setInterval(tick,pollMs);
      return tick();
    },
    tick,
    active:()=>!!(term && term.ready && valid(term)),
    async stop() {
      stopped=true;
      clearInterval(pollTimer);
      const t=term;
      if (t) {
        revoke(t);
        await t.service?.idle();
        try {await t.release();} catch { /* An expired lease needs no cleanup. */ }
      }
      publish(null);
    }
  };
}
module.exports={createCandidate};
