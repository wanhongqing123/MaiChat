'use strict';

// Opt-in isolated native Session transport. Each host's own node handles
// admission, durable checkout and receipts. The directory never sees frames.
const {X509Certificate}=require('node:crypto');
const {createInternalServer,createClient}=require('./maiim-coordination');
const {tlsOptions,nodeOptions}=require('./maiim-cluster');
const {once}=require('node:events');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService,ONLINE_TIMEOUT_MS}=require('./session-sync-service');
const {createServer}=require('./session-sync-server');
const {createHandoff}=require('./maiim-handoff');

const outbound=['session.submit','session.control','session.query','session.invoke','session.lookup','room.follow'];
const local=['presence','heartbeat','sessions','poll','ack','room.live','room-delete','session.commit','session.resolve'];
const unavailable=()=>({statusCode:503,body:{error:'Session route unavailable'}});
const stale=()=>({statusCode:409,body:{error:'Device route changed',errorCode:'SESSION_REPLACED'}});
const key=(account,slot)=>JSON.stringify([account,slot]);
const principal=(account,route)=>({accountId:account,slot:route.device.device_slot,
  loginSessionId:route.device.login_session_id});
const identityMatches=(left,right)=>left && left.accountId===right.accountId && left.slot===right.slot &&
  left.loginSessionId===right.loginSessionId;

function catalog(routes) {
  const devices=routes.map(({device})=>({...device,online:true}));
  const sessions=routes.flatMap(({device,sessions})=>sessions.map(row=>({
    device_slot:device.device_slot,device_name:device.device_name,device_id:device.device_id,
    login_session_id:device.login_session_id,...row,online:true})));
  sessions.sort((left,right)=>right.updated_at-left.updated_at);
  return {statusCode:200,body:{sessions,devices}};
}

function createPeerNode({id,db,authorize,identity,allowed,workers,directory,transports={}}) {
  const pin=new X509Certificate(identity.cert).fingerprint256.replaceAll(':','').toLowerCase();
  if (allowed.get(pin)!==id || workers.get(id)?.fingerprint!==pin) throw Error('Unknown Session peer');
  const localRoutes=new Map(),subscribers=new Map(),remoteViewers=new Map(),links=new Map();
  const changedRooms=new WeakSet();
  const handoff=createHandoff(db);
  const core=createSessionSyncService({db,authorize:headers=>headers.verified,shortPoll:true,
    onRoomChange:user=>changedRooms.add(user)});
  const run=(verified,op,body)=>core.handle({headers:{verified},body,
    method:['sessions','poll'].includes(op)?'GET':'POST',path:'/v1/session-sync/'+op});
  const directoryCall=(op,account,fields)=>directory.call(op,{account,...fields});
  const read=async(account,op='view',slot)=>(await directoryCall(op,account,{slot})).routes;
  const current=(account,route)=>{
    const entry=localRoutes.get(key(account,route.device.device_slot));
    return route.node===id && entry?.generation===route.generation && entry.connection.current();
  };
  const remoteResult=db.prepare(`SELECT e.client_message_id,e.session_id,e.kind,e.payload,e.expires_at,
      e.to_slot,e.to_login_session_id,r.sender_device FROM maiim_session_receipts r
      JOIN sync_envelopes e ON e.id=r.result_id WHERE r.account_id=? AND r.owner_slot=?
      AND r.owner_login=? AND r.envelope_id=? AND e.acked_at IS NULL AND e.publication=2`);
  const resultById=db.prepare(`SELECT from_slot,from_login_session_id,client_message_id FROM sync_envelopes
    WHERE id=? AND account_id=? AND to_slot=? AND to_login_session_id=? AND publication=2`);
  const originalResult=db.prepare(`SELECT id FROM sync_envelopes WHERE account_id=? AND to_slot=?
    AND to_login_session_id=? AND from_slot=? AND from_login_session_id=? AND client_message_id=? AND publication=2`);
  const reservedSender=db.prepare(`SELECT sender_slot,sender_login AS login_session_id,sender_device AS device_id
    FROM maiim_session_receipts WHERE account_id=? AND owner_slot=? AND owner_login=? AND envelope_id=?
      AND request_id=? AND state<>'retired'`);

  // One lazy, ordered keep-alive channel per destination. Neither endpoint
  // addresses nor sender credentials are taken from a message body.
  function send(account,source,target,op,body) {
    const worker=workers.get(target.node);
    if (!worker || allowed.get(worker.fingerprint)!==target.node || target.node===id) return unavailable();
    let link=links.get(target.node);
    if (!link) {
      link={client:createClient({address:worker.url,identity:tlsOptions(worker,identity),maxSockets:1}),pending:0};
      links.set(target.node,link);
    }
    if (link.pending>=128) return unavailable();
    ++link.pending;
    return link.client.call('deliver',{account,from:source.generation,to:target.generation,op,body})
      .finally(()=>{--link.pending;});
  }

  function forget(viewerKey) {
    remoteViewers.get(viewerKey)?.release();
    remoteViewers.delete(viewerKey);
  }
  function watch(account,viewer,verified) {
    const viewerKey=key(account,verified.slot);
    const previous=remoteViewers.get(viewerKey);
    if (previous?.generation===viewer.generation) return;
    forget(viewerKey);
    const entry={account,generation:viewer.generation};
    // An observer can follow several hosts here. Bind every update to the
    // actual publisher, and discard queued updates after either end moves.
    entry.release=core.observe(verified,event=>{
      const publisher=localRoutes.get(key(account,event.owner_slot));
      if (!publisher || publisher.connection.principal.loginSessionId!==event.owner_login) return;
      Promise.resolve(send(account,publisher,viewer,'live',event)).then(result=>{
        if (result.stale && remoteViewers.get(viewerKey)===entry) forget(viewerKey);
      }).catch(()=>{});
    });
    remoteViewers.set(viewerKey,entry);
  }

  async function receive(node,_,{account,from,to,op,body}) {
    const rows=await read(account);
    const source=rows.find(row=>row.generation===from && row.node===node);
    const target=rows.find(row=>row.generation===to && row.node===id);
    if (!source || !target || node===id || !current(account,target)) return {stale:true};
    const sender=principal(account,source),recipient=principal(account,target);
    if (op==='live') {
      if (body.type!=='room.live' || body.owner_slot!==sender.slot || body.owner_login!==sender.loginSessionId)
        return stale();
      const observer=subscribers.get(key(account,recipient.slot));
      if (observer?.generation!==to || !observer.rooms.has(roomKey(body))) return {stale:true};
      observer.forward(body);
      return {ok:true};
    }
    if (op==='checkout') return {ok:handoff.remember(account,source,target,body)};
    if (op==='result') {
      if (body.checkout && !handoff.remember(account,source,target,body.checkout)) return {ok:false};
      return {ok:core.acceptPeerResult(recipient,sender,body)};
    }
    if (op==='ack') {
      const ids=body.keys.map(message=>originalResult.get(account,sender.slot,sender.loginSessionId,
        recipient.slot,recipient.loginSessionId,message)?.id).filter(Boolean);
      return run({...sender,peerSource:true,peerSenders:new Map([[sender.slot,source.device]])},'ack',{ids});
    }
    if (!outbound.includes(op) || targetSlot(op,body)!==recipient.slot ||
        targetLogin(op,body)!==recipient.loginSessionId) return stale();
    const verified={...sender,peerSource:true,peerSenders:new Map([[sender.slot,source.device]])};
    if (op==='room.follow') watch(account,source,verified);
    return dispatch(verified,op,body);
  }

  async function dispatch(verified,op,body) {
    const recovered=handoff.translate(verified,op,body);
    const result=await run(verified,op,recovered?.body??body);
    if (recovered && op==='session.lookup' && result.body.id) result.body.id=recovered.wireId;
    if (recovered && op==='session.query' && result.statusCode===200) {
      result.body.receipts=result.body.receipts.map(row=>recovered.matched.has(row.request_id)?row:
        {request_id:row.request_id,state:'unknown'});
    }
    return result;
  }

  async function fenceCheckout(account,source,rows,messages) {
    const deliver=[];
    let witnessed=false;
    for (const item of messages) {
      if (!['session.input','session.control','session.invoke'].includes(item.kind)) {
        deliver.push(item);
        continue;
      }
      const target=rows.find(row=>row.device.device_slot===item.from_slot &&
        row.device.login_session_id===item.from_login_session_id);
      if (target && target.node!==id) {
        const record=handoff.checkout(account,item.id);
        // Once the local checkout is durable, an uncertain peer response
        // must not lead to execution or an automatic second checkout.
        let confirmed=false;
        try {confirmed=(await send(account,source,target,'checkout',record)).ok;} catch { /* No proof. */ }
        if (!confirmed) {handoff.abandon(account,item.id);continue;}
        witnessed=true;
      }
      deliver.push(item);
    }
    if (witnessed && !(await read(account)).some(row=>row.generation===source.generation)) return [];
    return deliver;
  }

  async function acknowledge(user,rows,source,ids) {
    const batches=new Map();
    for (const envelopeId of ids) {
      const row=resultById.get(envelopeId,user.accountId,user.slot,user.loginSessionId);
      const target=row && rows.find(item=>item.node!==id && item.device.device_slot===row.from_slot &&
        item.device.login_session_id===row.from_login_session_id);
      if (!target) continue;
      if (!batches.has(target)) batches.set(target,[]);
      batches.get(target).push(row.client_message_id);
    }
    // The wire ACK contains only local ids. Translate through authenticated
    // envelope UUIDs before letting the owner retire a private result.
    await Promise.allSettled([...batches].map(([target,keys])=>send(user.accountId,source,target,'ack',{keys})));
  }
  const roomKey=body=>JSON.stringify([body.owner_slot,body.owner_login,body.session_id,body.session_epoch]);
  const targetSlot=(op,body)=>op==='room.follow'?body.owner_slot:body.to_slot;
  const targetLogin=(op,body)=>op==='room.follow'?body.owner_login:body.to_login_session_id;

  async function publish(verified,connection,existing,observed) {
    const {accountId:account,slot}=verified;
    const snapshot=await run(verified,'sessions');
    if (!connection.current()) return stale();
    const device=snapshot.body.devices.find(row=>row.device_slot===slot);
    const sessions=snapshot.body.sessions.filter(row=>row.device_slot===slot);
    const answer=await directoryCall(existing?'update':'bind',account,{slot,device,sessions,
      previous:observed?.generation??null});
    if (answer.stale) return stale();
    if (!connection.current()) {
      await directoryCall('leave',account,{slot,previous:answer.generation});
      return stale();
    }
    if (!existing && observed && observed.node!==id) handoff.adopt(account,observed,device,sessions);
    if (!existing) forget(key(account,slot));
    localRoutes.set(key(account,slot),{connection,generation:answer.generation});
    return null;
  }

  async function route(request,recheck=true) {
    const {connection,headers,method,path}=request;
    let {body={}}=request;
    if (!connection?.current()) return stale();
    const user=await authorize(headers);
    if (!identityMatches(user,connection.principal)) return {statusCode:401,body:{error:'Login replaced'}};
    const {accountId:account,slot}=user;
    const op=/^\/v1\/session-sync\/([a-z.\-]+)(?:\?.*)?$/.exec(path)?.[1];
    if ((!local.includes(op) && !outbound.includes(op)) ||
        method!==(['poll','sessions'].includes(op)?'GET':'POST')) return {statusCode:404,body:{error:'Unsupported peer operation'}};
    const deviceKey=key(account,slot);
    const entry=localRoutes.get(deviceKey);
    const existing=entry?.connection===connection;
    if (!existing && op!=='presence') return stale();
    const rows=await read(account,!existing?'prior':op==='sessions'?'catalog':'view',slot);
    if (!connection.current()) return stale();
    const source=rows.find(row=>row.device.device_slot===slot);
    if (existing && (!source || !current(account,source))) return stale();
    if (op==='presence' && (body.maiim_version!==1 || body.maiim_local!==1 || body.maiim_sync!==1 ||
        (existing && body.device_id!==source.device.device_id))) return stale();
    if (op==='sessions') return catalog(rows);
    const verified={...user,freshOwner:!existing && source?.node!==id,
      peerSenders:new Map(rows.map(row=>[row.device.device_slot,row.device]))};
    if (op==='session.commit' || op==='session.resolve') {
      const recovered=handoff.translate(verified,op,body);
      if (recovered) {
        verified.originalEpoch=recovered.original;
        body=recovered.body;
      }
    }
    // Disconnecting a viewer cannot veto the owner's terminal commit. Use
    // only the original reservation, never override a replacement login.
    if (['session.commit','session.resolve'].includes(op) && Number.isSafeInteger(body.input_id) &&
        typeof body.request_id==='string') {
      const sender=reservedSender.get(account,slot,user.loginSessionId,body.input_id,body.request_id);
      if (sender && !verified.peerSenders.has(sender.sender_slot)) verified.peerSenders.set(sender.sender_slot,sender);
    }
    if (outbound.includes(op)) {
      const target=rows.find(row=>row.device.device_slot===targetSlot(op,body));
      if (!target || target.device.login_session_id!==targetLogin(op,body)) return stale();
      if (target.node===id) return current(account,target)?dispatch(verified,op,body):stale();
      const observer=subscribers.get(deviceKey);
      if (op==='room.follow' && !observer) return stale();
      const result=await send(account,source,target,op,body);
      // Only a generation mismatch before admission permits one new lookup.
      // Timeouts and ambiguous responses must never replay the operation.
      if (result.stale) return recheck?route(request,false):stale();
      if (op==='room.follow' && result.statusCode===200) {
        observer.rooms.add(roomKey(body));
        if (observer.rooms.size>4096) observer.rooms.delete(observer.rooms.values().next().value);
      }
      return result;
    }
    const result=await run(verified,op,body);
    if (result.statusCode!==200) return result;
    if (op==='poll') {
      result.body.messages=await fenceCheckout(account,source,rows,result.body.messages);
      if (!current(account,source)) return stale();
    } else if (op==='presence' || op==='room-delete' || changedRooms.has(verified)) {
      const error=await publish(verified,connection,existing,source);
      if (error) return error;
    } else if (op==='heartbeat') {
      if ((await directoryCall('renew',account,{slot,previous:entry.generation})).stale) return stale();
    } else if (op==='ack') {
      await acknowledge(user,rows,source,body.ids);
    } else if (op==='session.commit' || op==='session.resolve') {
      const row=remoteResult.get(account,slot,user.loginSessionId,body.input_id);
      const target=row && rows.find(route=>route.device.device_slot===row.to_slot &&
        route.device.login_session_id===row.to_login_session_id && route.device.device_id===row.sender_device);
      // The owner has durably committed. Lost notification is recoverable
      // through query/lookup; never turn it into a second host execution.
      if (target && target.node!==id) {
        row.checkout=handoff.checkout(account,body.input_id);
        try {await send(account,source,target,'result',row);} catch { /* Query is authoritative. */ }
      }
    }
    return result;
  }
  const service={
    subscribe:core.subscribe,
    async handle(request) {try {return await route(request);} catch {return unavailable();}},
    observe(user,forward) {
      const deviceKey=key(user.accountId,user.slot);
      const entry={generation:localRoutes.get(deviceKey)?.generation,rooms:new Set(),forward};
      subscribers.set(deviceKey,entry);
      const release=core.observe(user,forward);
      return ()=>{release();if (subscribers.get(deviceKey)===entry) subscribers.delete(deviceKey);};
    },
    markDisconnected(user,connection) {
      const deviceKey=key(user.accountId,user.slot),entry=localRoutes.get(deviceKey);
      if (entry?.connection!==connection) return;
      localRoutes.delete(deviceKey);
      core.markDisconnected(user);
      void directoryCall('leave',user.accountId,{slot:user.slot,previous:entry.generation}).catch(()=>{});
    }
  };
  const internal=createInternalServer({identity,allowed,operations:['deliver'],handle:receive});
  const server=createServer(service,authorize,transports);
  const maintenance=setInterval(()=>{
    core.cleanup();
    handoff.cleanup();
    for (const [viewerKey,entry] of remoteViewers) {
      void read(entry.account).then(rows=>{
        if (remoteViewers.get(viewerKey)===entry && !rows.some(row=>row.generation===entry.generation))
          forget(viewerKey);
      }).catch(()=>{});
    }
  },ONLINE_TIMEOUT_MS);
  maintenance.unref();
  async function close() {
    clearInterval(maintenance);
    await server.drainSessions();
    for (const link of links.values()) link.client.close();
    await Promise.all([server,internal].map(listener=>new Promise(resolve=>listener.close(resolve))));
    directory.close();
  }
  return {server,internal,close};
}

// The preview has no state migration. Never infer this mode from a partial
// cluster config, or open a production standalone/authority database.
async function start(env) {
  if (env.MAIIM_PEER_PREVIEW!=='1' || !env.MAIIM_PEER_DB || (!env.MAIIM_DIRECTORY_URL && !env.MAIIM_DIRECTORY_URLS) ||
      env.MAIIM_LEDGER_URL || env.MAIIM_LEDGER_DB || env.MAICHAT_SESSION_SYNC_DB_PATH)
    throw Error('Dedicated preview configuration required');
  const options=nodeOptions(env);
  const {identity,httpPort,privatePort,privateHost,tcp,quic}=options;
  const directory=require('./maiim-directory-pool').directoryPool(env,identity);
  const db=openSessionSyncStore(env.MAIIM_PEER_DB,{exclusive:true});
  let node;
  try {
    node=createPeerNode({...options,db,directory,transports:{tcp,quic}});
    node.internal.listen(privatePort,privateHost);
    await once(node.internal,'listening');
    node.server.listen(httpPort,'127.0.0.1');
    await once(node.server,'listening');
    await Promise.all([node.server.tcpReady,node.server.quicReady]);
  } catch (error) {
    await node?.close();
    directory.close();db.close();
    throw error;
  }
  process.once('SIGTERM',async()=>{await node.close();db.close();});
  return node;
}
module.exports={createPeerNode,start};
