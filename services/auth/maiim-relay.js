// A relay is an application protocol over ordinary authenticated custom C2C.
// The sender never supplies the target in a delivery. Only the recipient's
// current, explicitly selected installation can admit text to its own room.
'use strict';
const {createHash,randomUUID}=require('node:crypto');
const {installDelivery,deliveryQueue}=require('./maiim-delivery');
const NS='maichat.session.relay';
const ok=body=>({statusCode:200,body});
const fail=(statusCode,errorCode)=>({statusCode,body:{errorCode,error:'Session relay unavailable'}});
const denied=()=>fail(403,'RELAY_NOT_AUTHORIZED');
const invalid=()=>fail(400,'INVALID_RELAY');
const conflict=()=>fail(409,'RELAY_CONFLICT');
const hash=fields=>createHash('sha256').update(JSON.stringify(fields)).digest('hex');
const valid=value=>typeof value==='string' && /^[A-Za-z0-9_-]{1,96}$/.test(value);
const line=value=>typeof value==='string' && !!value.trim() && Buffer.byteLength(value)<=6000;
const route=x=>x==='tencent'||x==='maiim';
const digest=frame=>hash([frame.share,frame.id,frame.kind,frame.text,frame.replyTo||'']);
const pack=(kind,share,id,text,replyTo)=>({ns:NS,v:1,kind,share,id,text,...(replyTo?{replyTo}:{})});

function createRelay({db,now,device,friendAccess,maiim,isCurrent}) {
  installDelivery(db,{fanout:true});
  const queue=deliveryQueue(db,now,{fanout:true});
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_relay_grants(
    share TEXT PRIMARY KEY, owner TEXT NOT NULL, human TEXT NOT NULL, peer TEXT NOT NULL,
    peer_account TEXT NOT NULL, friendship TEXT NOT NULL, transport TEXT NOT NULL,
    forward_slot TEXT NOT NULL, forward_login TEXT NOT NULL, installation TEXT NOT NULL,
    target_slot TEXT NOT NULL, target_login TEXT NOT NULL, room TEXT NOT NULL, epoch TEXT NOT NULL,
    label TEXT NOT NULL, expires INTEGER NOT NULL);
    CREATE INDEX IF NOT EXISTS maiim_grants_expiry ON maiim_relay_grants(expires);
    CREATE INDEX IF NOT EXISTS maiim_grants_by_peer ON maiim_relay_grants(owner,peer,expires);
    CREATE TABLE IF NOT EXISTS maiim_relay_requests(
      owner TEXT, peer TEXT, peer_account TEXT NOT NULL, request TEXT, share TEXT NOT NULL, source_login TEXT NOT NULL,
      source_room TEXT NOT NULL, fingerprint TEXT NOT NULL, operation TEXT UNIQUE NOT NULL,
      input INTEGER UNIQUE, turn TEXT, terminal INTEGER NOT NULL DEFAULT 0, expires INTEGER NOT NULL,
      source_slot TEXT NOT NULL, source_epoch TEXT NOT NULL, user_row TEXT,
      PRIMARY KEY(owner,peer,request));
    CREATE INDEX IF NOT EXISTS maiim_relay_expiry ON maiim_relay_requests(expires);
    CREATE INDEX IF NOT EXISTS maiim_relay_share ON maiim_relay_requests(share,terminal);
    CREATE INDEX IF NOT EXISTS maiim_relay_user ON maiim_relay_requests(owner,user_row,terminal);
    CREATE INDEX IF NOT EXISTS maiim_relay_turn ON maiim_relay_requests(owner,turn,terminal);
    CREATE TABLE IF NOT EXISTS maiim_relay_events(
      id TEXT PRIMARY KEY, operation TEXT NOT NULL REFERENCES maiim_relay_requests(operation) ON DELETE CASCADE,
      kind TEXT NOT NULL, fingerprint TEXT NOT NULL, UNIQUE(operation,kind));`);
  const room=db.prepare(`SELECT receipt_epoch,invoke_epoch FROM sync_sessions
    WHERE account_id=? AND slot=? AND login_session_id=? AND session_id=?`);
  const grant=db.prepare('SELECT * FROM maiim_relay_grants WHERE share=?');
  const requests=db.prepare('SELECT * FROM maiim_relay_requests WHERE owner=? AND peer=? AND request=?');
  const byInput=db.prepare('SELECT * FROM maiim_relay_requests WHERE input=?');
  const event=db.prepare('SELECT * FROM maiim_relay_events WHERE operation=? AND kind=?');
  const address=g=>({account:g.owner,viewer:'relay:'+g.share,receiver:'relay:'+g.forward_login});
  const connector=id=>id.startsWith('hcx_');
  function epoch(owner,slot,login,id) {
    const row=room.get(owner,slot,login,id);
    return connector(id)?row?.invoke_epoch:row?.receipt_epoch;
  }
  function active(g) {
    if (!g || g.expires<=now()) return false;
    const installation=device.get(g.owner,g.forward_slot);
    return installation?.login_session_id===g.forward_login && installation.device_id===g.installation &&
      device.get(g.owner,g.target_slot)?.login_session_id===g.target_login &&
      epoch(g.owner,g.target_slot,g.target_login,g.room)===g.epoch;
  }
  function sourceCurrent(p,r) {
    return r.source_login===p.loginSessionId && r.source_slot===p.slot && (!r.source_room ||
      epoch(p.accountId,p.slot,p.loginSessionId,r.source_room)===r.source_epoch);
  }
  function forwarder(g,p) {
    return p.accountId===g.owner && p.imUserId===g.human && p.slot===g.forward_slot &&
      p.loginSessionId===g.forward_login;
  }
  function allows(g,p,peer,relation,transport) {
    if (!active(g)||!relation||relation.epoch!==g.friendship||g.transport!==transport) return false;
    return (forwarder(g,p) && peer===g.peer && relation.peer===g.peer_account) ||
      (p.imUserId===g.peer && p.accountId===g.peer_account && peer===g.human && relation.peer===g.owner);
  }
  function cancel(share) {
    // Never label an input already taken by the host as unexecuted.
    db.prepare(`DELETE FROM sync_envelopes WHERE delivered_at IS NULL AND id IN
      (SELECT input FROM maiim_relay_requests WHERE share=?)`).run(share);
    db.prepare(`UPDATE maiim_session_receipts SET state='retired',reserve_until=0 WHERE state='accepted'
      AND envelope_id IN (SELECT input FROM maiim_relay_requests WHERE share=?)
      AND NOT EXISTS (SELECT 1 FROM sync_envelopes e WHERE e.id=envelope_id)`).run(share);
    db.prepare("DELETE FROM maiim_pending WHERE viewer=? OR (viewer='relay-control' AND room=?)")
      .run('relay:'+share,share);
    db.prepare('DELETE FROM maiim_relay_grants WHERE share=?').run(share);
  }
  const sweep=db.transaction(()=>{
    for(const row of db.prepare('SELECT share FROM maiim_relay_grants WHERE expires<=?').all(now())) cancel(row.share);
    // Retain a tombstone beyond grant expiry so delayed replays cannot be
    // treated as a new operation under a new grant.
    db.prepare('DELETE FROM maiim_relay_requests WHERE expires<=?').run(now()-30*86400000);
  });
  function share(p,b,relation) {
    const {target,peer,transport,label}=b;
    if (!isCurrent(p)||!target||!valid(target.slot)||target.slot===p.slot||
        !valid(target.login)||!valid(target.session)||!valid(target.epoch)||
        !line(label)||Buffer.byteLength(label)>128||b.allow_text_result!==true) return invalid();
    const self=device.get(p.accountId,p.slot);
    const g={share:randomUUID(),owner:p.accountId,human:p.imUserId,peer,peer_account:relation.peer,
      friendship:relation.epoch,transport,forward_slot:p.slot,forward_login:p.loginSessionId,
      installation:self.device_id,target_slot:target.slot,target_login:target.login,
      room:target.session,epoch:target.epoch,label,expires:now()+15*60000};
    if (!active(g)) return conflict();
    const same=db.prepare(`SELECT * FROM maiim_relay_grants WHERE owner=? AND peer=?
      AND target_slot=? AND room=?`).all(g.owner,peer,g.target_slot,g.room);
    for (const old of same) {
      if (allows(old,p,peer,relation,transport) && old.epoch===g.epoch) return ok(publicGrant(old));
      if (active(old) && old.friendship===relation.epoch) return conflict();
      cancel(old.share);
    }
    if(db.prepare('SELECT count(*) FROM maiim_relay_grants WHERE owner=?').pluck().get(g.owner)>=32)
      return fail(429,'RELAY_LIMIT');
    db.prepare(`INSERT INTO maiim_relay_grants VALUES(@share,@owner,@human,@peer,@peer_account,
      @friendship,@transport,@forward_slot,@forward_login,@installation,@target_slot,@target_login,
      @room,@epoch,@label,@expires)`).run(g);
    return ok(publicGrant(g));
  }
  function publicGrant(g) {return {share:g.share,label:g.label,expires:g.expires};}

  function prepare(p,g,b) {
    if (p.accountId!==g.peer_account || !valid(b.id)||!line(b.text)) return invalid();
    const source=b.source_session??'';
    if (typeof source!=='string') return invalid();
    if (source && (!valid(source)|| !isCurrent(p)|| !epoch(p.accountId,p.slot,p.loginSessionId,source)))
      return denied();
    const frame=pack('input',g.share,b.id,b.text);
    if (Buffer.byteLength(JSON.stringify(frame))>10000) return invalid();
    const prior=requests.get(g.owner,g.peer,b.id);
    if (prior) {
      if (prior.share!==g.share||prior.fingerprint!==digest(frame)||!sourceCurrent(p,prior)||
          prior.source_room!==source) return conflict();
      return ok({duplicate:true,state:prior.input?'accepted':'unknown'});
    }
    const open=db.prepare(`SELECT count(*) FROM maiim_relay_requests WHERE share=? AND terminal=0`).pluck().get(g.share);
    if (open>=32) return fail(429,'RELAY_LIMIT');
    db.prepare(`INSERT INTO maiim_relay_requests(owner,peer,peer_account,request,share,source_login,source_room,
      fingerprint,operation,expires,source_slot,source_epoch) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)`)
      .run(g.owner,g.peer,g.peer_account,b.id,g.share,p.loginSessionId,source,digest(frame),randomUUID(),g.expires,
        p.slot,source?epoch(p.accountId,p.slot,p.loginSessionId,source):'');
    return ok({frame});
  }

  function receive(p,g,f) {
    if (!f || f.ns!==NS || f.v!==1 || f.share!==g.share || !valid(f.id)||!line(f.text)||
        !['input','receipt','result','error'].includes(f.kind) ||
        Object.keys(f).some(k=>!['ns','v','share','id','kind','text','replyTo'].includes(k))) return invalid();
    if (f.kind!=='input') {
      if (p.accountId!==g.peer_account || !valid(f.replyTo)) return denied();
      const r=requests.get(g.owner,g.peer,f.replyTo);
      if (!r || r.share!==g.share || !sourceCurrent(p,r)) return denied();
      const expected=event.get(r.operation,f.kind);
      if (!expected || expected.id!==f.id || expected.fingerprint!==digest(f)) return denied();
      return ok({display:true,replyTo:r.request,source_session:r.source_room});
    }
    if (!forwarder(g,p) || f.replyTo!==undefined) return denied();
    const r=requests.get(g.owner,g.peer,f.id);
    if (!r || r.share!==g.share || r.fingerprint!==digest(f)) return denied();
    if (r.input) return ok({duplicate:true,accepted:true});
    if (r.source_room && epoch(g.peer_account,r.source_slot,r.source_login,r.source_room)!==r.source_epoch)
      return denied();
    // Exactly one durable admission. The inner operation ID and target are
    // never caller supplied. Control, settings and file operations cannot pass.
    const target={to_slot:g.target_slot,to_login_session_id:g.target_login,session_id:g.room,request_id:r.operation};
    const call=connector(g.room)
      ? maiim.handle('session.invoke',p,{...target,invoke_epoch:g.epoch,operation:{action:'prompt',text:f.text}})
      : maiim.handle('session.submit',p,{...target,session_epoch:g.epoch,text:f.text});
    if (call.statusCode!==200) return fail(call.statusCode,'RELAY_TARGET_UNAVAILABLE');
    db.prepare('UPDATE maiim_relay_requests SET input=? WHERE operation=?').run(call.body.id,r.operation);
    return ok({accepted:true});
  }

  // Responses use the original IM transport. Only the approved final text
  // is retained until submission. Raw session history and tool detail stay in B.
  function emit(g,r,kind,text) {
    if (!active(g)||r.terminal||event.get(r.operation,kind)) return;
    let f=pack(kind,g.share,randomUUID(),text,r.request);
    if (Buffer.byteLength(JSON.stringify(f))>10000 || !line(text)) {
      kind='error';
      f=pack(kind,g.share,f.id,'result_too_large',r.request);
    }
    db.prepare('INSERT INTO maiim_relay_events VALUES(?,?,?,?)').run(f.id,r.operation,kind,digest(f));
    queue.publish({...address(g),room:g.share,message:f.id,receipt:f.id,payload:JSON.stringify(f),expires:g.expires});
    if (kind!=='receipt') db.prepare('UPDATE maiim_relay_requests SET terminal=1 WHERE operation=?').run(r.operation);
  }
  function committed(p,body) {
    if (!valid(body.request_id) || !Number.isSafeInteger(body.input_id)) return;
    const r=byInput.get(body.input_id);
    if (!r || r.terminal || r.operation!==body.request_id) return;
    const g=grant.get(r.share);
    if (!active(g)||g.owner!==p.accountId||g.target_slot!==p.slot||g.target_login!==p.loginSessionId) return;
    const value=body.result;
    if (!value.ok) return emit(g,r,'error',value.unknown||value.delivery_unknown?'outcome_unknown':'rejected');
    // Ordinary queued prompts may be committed before the model assigns a
    // turn. Bind later only via the exact persisted user row, never by time.
    db.prepare(`UPDATE maiim_relay_requests SET user_row=?,turn=COALESCE(turn,?)
      WHERE operation=? AND user_row IS NULL`).run(value.user_message_id,
        valid(value.turnId)?value.turnId:null,r.operation);
    emit(g,r,'receipt','received');
  }
  function published(p,session,messages) {
    for (const msg of messages) {
      if (msg.role!=='user'||!valid(msg.turnId)||msg.sessionId!==session) continue;
      const candidates=db.prepare(`SELECT * FROM maiim_relay_requests
        WHERE owner=? AND user_row=? AND terminal=0 AND turn IS NULL`).all(p.accountId,msg.id);
      for (const r of candidates) {
        const g=grant.get(r.share);
        if (!active(g)||g.room!==session||g.target_slot!==p.slot||g.target_login!==p.loginSessionId) continue;
        db.prepare('UPDATE maiim_relay_requests SET turn=? WHERE operation=?').run(msg.turnId,r.operation);
      }
    }
    for (const msg of messages) {
      if (msg.role!=='assistant'||msg.historyDisplay||msg.active!==false||!valid(msg.turnId)||msg.sessionId!==session||
          !Number.isSafeInteger(msg.completed)||msg.completed<=0) continue;
      const rows=db.prepare(`SELECT * FROM maiim_relay_requests WHERE owner=? AND turn=? AND terminal=0`)
        .all(p.accountId,msg.turnId);
      for (const r of rows) {
        const g=grant.get(r.share);
        if (!active(g)||g.room!==session||g.target_slot!==p.slot||g.target_login!==p.loginSessionId) continue;
        const text=msg.parts.filter(v=>v?.kind==='text' && typeof v.text==='string').map(v=>v.text).join('\n');
        if (text.trim()) emit(g,r,'result',text);
      }
    }
  }
  const transact=db.transaction((action,p,b,rights)=>{
    const {peer,transport}=b;
    if (action==='grant') return share(p,b,rights);
    if (action==='list') {
      const rows=db.prepare('SELECT * FROM maiim_relay_grants WHERE owner=? AND peer=?')
        .all(rights.peer,p.imUserId);
      const mine=db.prepare('SELECT * FROM maiim_relay_grants WHERE owner=? AND peer=?')
        .all(p.accountId,peer);
      return ok({grants:rows.filter(g=>allows(g,p,peer,rights,transport)).map(publicGrant),
        mine:mine.filter(g=>allows(g,p,peer,rights,transport)).map(publicGrant)});
    }
    if (!valid(b.share)) return invalid();
    const g=grant.get(b.share);
    if (!allows(g,p,peer,rights,transport)) return denied();
    if (action==='prepare') return prepare(p,g,b);
    if (action==='receive') return receive(p,g,b.frame);
    if (!forwarder(g,p)) return denied();
    if (action==='confirm' && valid(b.id)) {
      queue.confirm(address(g),[b.id]);
      return ok({ok:true});
    }
    return invalid();
  });
  async function handle(action,b,p,headers) {
    if (!valid(p.imUserId)||!b||!route(b.transport)) return invalid();
    const access=peer=>friendAccess(headers,{action:'relay',peer_im_id:peer});
    if (action==='pending') {
      const rows=db.prepare(`SELECT * FROM maiim_relay_grants WHERE owner=? AND forward_login=?
        AND transport=? ORDER BY expires`).all(p.accountId,p.loginSessionId,b.transport);
      const pending=[];
      let bytes=0;
      for (const g of rows) {
        const page=queue.page(address(g),{limit:16,maxBytes:60000});
        if (!page.rows.length) continue;
        const rights=await access(g.peer);
        const current=grant.get(g.share);
        if (!allows(current,p,g.peer,rights,b.transport) || !forwarder(current,p)) continue;
        for(const row of page.rows) {
          const frame=JSON.parse(row.payload);
          if (pending.length>=16 || (pending.length && bytes+Buffer.byteLength(row.payload)>60000))
            return ok({pending});
          pending.push({peer:g.peer,frame});
          bytes+=Buffer.byteLength(row.payload);
        }
      }
      return ok({pending});
    }
    if (!valid(b.peer)||b.peer===p.imUserId) return invalid();
    if (action==='revoke') {
      if (!valid(b.share)) return invalid();
      const g=grant.get(b.share);
      if (!g||g.owner!==p.accountId||g.human!==p.imUserId||g.peer!==b.peer) return denied();
      db.transaction(cancel).immediate(g.share);
      return ok({ok:true});
    }
    const rights=await access(b.peer);
    if (!valid(rights?.peer)||!valid(rights?.epoch)) return denied();
    return transact.immediate(action,p,b,rights);
  }
  // No second queue. A private delivery on the ordinary mailbox uses the
  // original operation and the exact authenticated login on the other side.
  function nativeTarget(p,record,frame) {
    if (frame.v!==1 || !valid(frame.share) || !valid(frame.id) || frame.id!==record.operation ||
        !line(frame.text) || !['input','receipt','result','error'].includes(frame.kind)) return null;
    const g=grant.get(frame.share);
    if (!active(g)||g.transport!=='maiim') return null;
    if (frame.kind==='input') {
      const r=requests.get(g.owner,g.peer,frame.id);
      if (p.imUserId!==g.peer || p.accountId!==g.peer_account || record.receiver!==g.human ||
          !r || r.share!==g.share || !sourceCurrent(p,r) ||
          r.fingerprint!==digest(frame)) return null;
      return {login:g.forward_login,expires:g.expires};
    }
    if (!forwarder(g,p)||record.receiver!==g.peer||!valid(frame.replyTo)) return null;
    const r=requests.get(g.owner,g.peer,frame.replyTo);
    if (!r || r.share!==g.share || event.get(r.operation,frame.kind)?.fingerprint!==digest(frame)) return null;
    return {login:r.source_login,expires:g.expires};
  }
  return {handle,committed,published,sweep,nativeTarget};
}
module.exports={createRelay};
