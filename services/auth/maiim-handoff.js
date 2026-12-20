'use strict';

// A remote checkout leaves a non-executable witness on the sender's ingress.
// Never copy an input, approval answer, attachment or private tool output.
const {randomUUID}=require('node:crypto');

function createHandoff(db,now=Date.now) {
  db.pragma('synchronous = FULL');
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_peer_checkout (
    account_id TEXT NOT NULL, sender TEXT NOT NULL, login TEXT NOT NULL, request TEXT NOT NULL,
    owner TEXT NOT NULL, owner_login TEXT NOT NULL, installation TEXT NOT NULL, origin TEXT NOT NULL,
    grant TEXT NOT NULL, wire_id INTEGER NOT NULL, expires INTEGER NOT NULL,
    witness TEXT, local_id INTEGER UNIQUE, active_grant TEXT,
    PRIMARY KEY(account_id,sender,login,request));
    CREATE INDEX IF NOT EXISTS maiim_peer_restore ON maiim_peer_checkout(account_id,owner,owner_login,installation);
    CREATE INDEX IF NOT EXISTS maiim_peer_expiry ON maiim_peer_checkout(expires)`);
  const checkout=db.prepare(`SELECT r.sender_slot,r.sender_login,r.sender_device,r.request_id,
    r.owner_slot,r.owner_login,r.session_id,r.epoch,r.envelope_id,r.content_hash,r.state,r.result,
    r.created_at,r.reserve_until,r.operation,r.target_id,e.delivered_at,o.client_message_id AS result_key
    FROM maiim_session_receipts r JOIN sync_envelopes e ON e.id=r.envelope_id
    LEFT JOIN sync_envelopes o ON o.id=r.result_id
    WHERE r.account_id=? AND r.envelope_id=? AND e.delivered_at IS NOT NULL AND r.state<>'retired'`);
  const fields=new Set(checkout.columns().map(column=>column.name));
  const find=db.prepare(`SELECT * FROM maiim_peer_checkout WHERE account_id=? AND sender=? AND login=? AND request=?`);
  const save=db.prepare(`INSERT INTO maiim_peer_checkout
    (account_id,sender,login,request,owner,owner_login,installation,origin,grant,wire_id,expires,witness)
    VALUES(?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(account_id,sender,login,request) DO UPDATE SET
    witness=excluded.witness,expires=excluded.expires`);
  function remember(account,source,target,row) {
    const host=source.device,viewer=target.device;
    if (!row || Object.keys(row).some(field=>!fields.has(field)) ||
        row.owner_slot!==host.device_slot || row.owner_login!==host.login_session_id ||
        row.sender_slot!==viewer.device_slot || row.sender_login!==viewer.login_session_id ||
        row.sender_device!==viewer.device_id || !Number.isSafeInteger(row.envelope_id) || row.envelope_id<1 ||
        !Number.isSafeInteger(row.delivered_at) || !Number.isSafeInteger(row.reserve_until) ||
        row.reserve_until<=now() || row.reserve_until>now()+3*3600000 ||
        !['accepted','received','applied','rejected','unknown'].includes(row.state) ||
        !/^[a-f0-9]{64}$/.test(row.content_hash) || Buffer.byteLength(JSON.stringify(row))>8192) return false;
    const identity=[account,row.sender_slot,row.sender_login,row.request_id];
    const previous=find.get(...identity);
    if (previous) {
      if (previous.local_id || previous.origin!==source.node || previous.grant!==row.epoch ||
          previous.wire_id!==row.envelope_id || previous.installation!==host.device_id ||
          previous.owner!==row.owner_slot || previous.owner_login!==row.owner_login) return false;
      const saved=JSON.parse(previous.witness);
      if (saved.content_hash!==row.content_hash || saved.sender_device!==row.sender_device ||
          saved.operation!==row.operation || saved.session_id!==row.session_id || saved.target_id!==row.target_id) return false;
      if (saved.state!=='accepted') return saved.state===row.state && saved.result===row.result;
    }
    save.run(...identity,row.owner_slot,row.owner_login,host.device_id,source.node,row.epoch,
      row.envelope_id,row.reserve_until,JSON.stringify(row));
    return true;
  }

  const waiting=db.prepare(`SELECT * FROM maiim_peer_checkout WHERE account_id=? AND owner=? AND owner_login=?
    AND installation=? AND origin=? AND local_id IS NULL AND expires>?`);
  const existing=db.prepare(`SELECT 1 FROM maiim_session_receipts WHERE account_id=? AND sender_slot=?
    AND sender_login=? AND request_id=?`);
  const result=db.prepare(`SELECT id FROM sync_envelopes WHERE account_id=? AND from_slot=? AND from_login_session_id=?
    AND client_message_id=? AND to_slot=? AND to_login_session_id=? AND publication=2`);
  // Reserve a fresh database-local id. A delivered marker is never a pending
  // command, even if the process exits before the owner reports its result.
  const marker=db.prepare(`INSERT INTO sync_envelopes(account_id,to_slot,to_login_session_id,from_slot,
    from_login_session_id,client_message_id,session_id,kind,payload,created_at,expires_at,delivered_at,acked_at)
    VALUES(?,?,?,?,?,?,?,'peer.checkout',?,?,?,?,?)`);
  const restore=db.prepare(`INSERT INTO maiim_session_receipts(account_id,sender_slot,sender_login,sender_device,
    request_id,owner_slot,owner_login,session_id,epoch,envelope_id,content_hash,state,result,result_id,created_at,
    reserve_until,operation,target_id) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)`);
  const consume=db.prepare(`UPDATE maiim_peer_checkout SET local_id=?,active_grant=?,witness=NULL
    WHERE account_id=? AND sender=? AND login=? AND request=?`);
  function grant(device,rooms,row) {
    if (row.operation==='invoke:session_create') return device.invoke_epoch;
    const room=rooms.get(row.session_id==='session_lifecycle'?row.target_id:row.session_id);
    if (row.operation.startsWith('invoke:')) return room?.invoke_epoch;
    if (row.operation!=='prompt' && !room?.maiim_controls) return null;
    return room?.session_epoch;
  }
  const adopt=db.transaction((account,prior,device,sessions)=>{
    const {device_slot:owner,login_session_id:login,device_id:installation}=device;
    if (prior.device.device_id!==installation || prior.device.login_session_id!==login) return;
    const before=new Map(prior.sessions.map(room=>[room.id,room]));
    const after=new Map(sessions.map(room=>[room.id,room]));
    for (const entry of waiting.all(account,owner,login,installation,prior.node,now())) {
      const row=JSON.parse(entry.witness);
      const active=grant(device,after,row);
      if (!active || grant(prior.device,before,row)!==entry.grant) continue;
      const identity=[account,row.sender_slot,row.sender_login,row.request_id];
      if (existing.get(...identity)) continue;
      const output=row.result_key && result.get(account,owner,login,row.result_key,row.sender_slot,row.sender_login);
      const local=marker.run(account,owner,login,row.sender_slot,row.sender_login,randomUUID(),row.session_id,
        JSON.stringify({request_id:row.request_id}),row.created_at,row.reserve_until,row.delivered_at,
        row.state==='accepted'?null:now()).lastInsertRowid;
      restore.run(account,row.sender_slot,row.sender_login,row.sender_device,row.request_id,owner,login,
        row.session_id,active,local,row.content_hash,row.state,row.result,output?.id??null,
        row.created_at,row.reserve_until,row.operation,row.target_id);
      consume.run(local,active,...identity);
    }
  });

  const translated=db.prepare(`SELECT c.local_id,c.active_grant,c.wire_id,c.grant,r.operation,r.session_id,
    r.owner_slot,r.owner_login,r.sender_slot,r.sender_login FROM maiim_peer_checkout c
    JOIN maiim_session_receipts r ON r.envelope_id=c.local_id AND r.epoch=c.active_grant
    WHERE c.account_id=? AND c.owner=? AND c.owner_login=? AND c.grant=? AND c.request=?
      AND r.state<>'retired' AND c.expires>?`);
  // Only queries and final replies may refer to an earlier grant. Never
  // translate a new submission, operation, subscription or control.
  function translate(user,op,body) {
    const completing=op==='session.commit' || op==='session.resolve';
    if (!completing && op!=='session.query' && op!=='session.lookup') return;
    const action=op==='session.resolve' || op==='session.lookup';
    const field=action?'invoke_epoch':'session_epoch';
    const requests=op==='session.query'?body.request_ids:[body.request_id];
    const owner=completing?user.slot:body.to_slot,login=completing?user.loginSessionId:body.to_login_session_id;
    if (![owner,login,body[field]].every(value=>typeof value==='string') ||
        !Array.isArray(requests) || requests.length>32 || !requests.length) return;
    let match;
    const matched=new Set();
    for (const request of requests) {
      if (typeof request!=='string') return;
      const rows=translated.all(user.accountId,owner,login,body[field],request,now());
      const row=rows.find(item=>item.operation.startsWith('invoke:')===action &&
        (op==='session.resolve' || item.session_id===body.session_id) &&
        (!completing || item.wire_id===body.input_id) && (op==='session.resolve' ||
          (item.sender_slot===(completing?body.from_slot:user.slot) &&
           item.sender_login===(completing?body.from_login_session_id:user.loginSessionId))));
      if (!row && op==='session.query') continue;
      if (!row || (match && match.active_grant!==row.active_grant)) return;
      matched.add(request);
      match=row;
    }
    if (!match) return;
    return {body:{...body,[field]:match.active_grant,...(completing?{input_id:match.local_id}:{})},
      original:match.grant,wireId:match.wire_id,matched};
  }
  // If the witness could not be confirmed, never expose this payload. The
  // normal receipt query reports unknown and keeps the deduplication key.
  const abandon=db.transaction((account,input)=>{
    const expired=db.prepare(`UPDATE maiim_session_receipts SET reserve_until=0
      WHERE account_id=? AND envelope_id=? AND state='accepted'`).run(account,input);
    if (expired.changes) db.prepare(`DELETE FROM sync_envelopes WHERE account_id=? AND id=?`).run(account,input);
  });
  const expire=db.prepare('DELETE FROM maiim_peer_checkout WHERE expires<=?');
  return {checkout:(account,input)=>checkout.get(account,input),remember,adopt,translate,abandon,cleanup:()=>expire.run(now())};
}
module.exports={createHandoff};
