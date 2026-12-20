'use strict';

// MaiIM v1: same-account inputs and target-bound controls. The owner remains the sole writer
// of Session history. The relay stores routing facts, hashes and receipt IDs,
// never a second prompt body or a model response.
const { createHash, randomUUID } = require('node:crypto');

const MAX_OPEN_RECEIPTS = 128;
const QUERY_BATCH = 32;
const RECEIPT_LANE = 2;
const CONTROL_LANE = 3;
const MAX_CONTROLS = 32;
const CONTROL_DELIVERY_MS = 30000;
const inactive = () => reply(409,{error:'Control target is no longer active',errorCode:'CONTROL_STALE'});
const reply = (statusCode, body) => ({statusCode, body});
const invalid = () => reply(400, {error: 'Invalid Session receipt'});
const stale = () => reply(409, {error: 'Session binding changed', errorCode: 'SESSION_REPLACED'});
const conflict = () => reply(409, {error: 'Request identity conflict', errorCode: 'REQUEST_CONFLICT'});
const busy = () => reply(429, {error: 'Session queue full', errorCode: 'QUEUE_FULL'});

function installSessionReceipts(db) {
  require('./maiim-actions').installActions(db);
  if (!db.pragma('table_info(sync_sessions)').some(c => c.name === 'receipt_epoch'))
    db.exec('ALTER TABLE sync_sessions ADD COLUMN receipt_epoch TEXT');
  if (!db.pragma('table_info(sync_sessions)').some(c => c.name === 'input_parts'))
    db.exec('ALTER TABLE sync_sessions ADD COLUMN input_parts INTEGER NOT NULL DEFAULT 0');
  if (!db.pragma('table_info(sync_sessions)').some(c => c.name === 'controls'))
    db.exec('ALTER TABLE sync_sessions ADD COLUMN controls INTEGER NOT NULL DEFAULT 0');
  db.exec(`
    CREATE TABLE IF NOT EXISTS maiim_session_receipts (
      account_id TEXT NOT NULL,
      sender_slot TEXT NOT NULL,
      sender_login TEXT NOT NULL,
      sender_device TEXT NOT NULL,
      request_id TEXT NOT NULL,
      owner_slot TEXT NOT NULL,
      owner_login TEXT NOT NULL,
      session_id TEXT NOT NULL,
      epoch TEXT NOT NULL,
      envelope_id INTEGER NOT NULL UNIQUE,
      content_hash TEXT NOT NULL,
      state TEXT NOT NULL,
      result TEXT,
      result_id INTEGER,
      created_at INTEGER NOT NULL,
      reserve_until INTEGER NOT NULL,
      PRIMARY KEY(account_id, sender_slot, sender_login, request_id)
    );
    CREATE INDEX IF NOT EXISTS maiim_session_room
      ON maiim_session_receipts(account_id, owner_slot, session_id, epoch);
    CREATE INDEX IF NOT EXISTS maiim_session_open
      ON maiim_session_receipts(account_id, sender_slot, sender_login, reserve_until);
    CREATE INDEX IF NOT EXISTS maiim_session_age ON maiim_session_receipts(created_at);
  `);
  // Existing receipts are all ordinary inputs. Their payload hashes and IDs
  // stay valid through this additive migration.
  const fields = db.pragma('table_info(maiim_session_receipts)').map(c=>c.name);
  if (!fields.includes('operation'))
    db.exec("ALTER TABLE maiim_session_receipts ADD COLUMN operation TEXT NOT NULL DEFAULT 'prompt'");
  if (!fields.includes('target_id'))
    db.exec("ALTER TABLE maiim_session_receipts ADD COLUMN target_id TEXT NOT NULL DEFAULT ''");
  db.exec(`CREATE INDEX IF NOT EXISTS maiim_control_target ON maiim_session_receipts
    (account_id,owner_slot,session_id,epoch,operation,target_id) WHERE operation<>'prompt'`);
}

function sessionReceipts({db, device, now, wake, validId, validWorkspacePath, onlineMs, lifetimeMs, attachmentMs, maxPending}) {
  // In peer mode the owner still owns the only request ledger. Resolve the
  // sender against the authenticated route snapshot, not a stale local slot.
  const senderDevice=(principal,slot)=>principal.peerSenders ? principal.peerSenders.get(slot) :
    device.get(principal.accountId,slot);
  const room = db.prepare(`SELECT receipt_epoch,input_parts,controls,busy,turn_id FROM sync_sessions
    WHERE account_id=? AND slot=? AND login_session_id=? AND session_id=?`);
  const lookup = db.prepare(`SELECT * FROM maiim_session_receipts
    WHERE account_id=? AND sender_slot=? AND sender_login=? AND request_id=?`);
  const forDelivery = db.prepare(`SELECT epoch,operation,target_id,reserve_until FROM maiim_session_receipts
    WHERE envelope_id=? AND state='accepted'`);
  const inFlight = db.prepare(`SELECT COUNT(*) n FROM maiim_session_receipts r
    LEFT JOIN sync_envelopes e ON e.id=r.result_id
    WHERE r.account_id=? AND r.sender_slot=? AND r.sender_login=? AND r.reserve_until>?
    AND (r.state='accepted' OR e.acked_at IS NULL AND e.id IS NOT NULL)`);
  const capacity = db.prepare(`SELECT COUNT(*) n FROM sync_envelopes WHERE account_id=?
    AND to_slot=? AND to_login_session_id=? AND acked_at IS NULL AND publication NOT IN (2,3)`);
  const reserve = db.prepare(`INSERT INTO maiim_session_receipts
    (account_id,sender_slot,sender_login,sender_device,request_id,owner_slot,owner_login,
     session_id,epoch,envelope_id,content_hash,state,created_at,reserve_until,operation,target_id)
    VALUES (?,?,?,?,?,?,?,?,?,?,?,'accepted',?,?,?,?)`);
  const delivered = db.prepare('SELECT 1 FROM sync_envelopes WHERE id=? AND delivered_at IS NOT NULL AND expires_at>?');
  const record = db.prepare(`UPDATE maiim_session_receipts SET state=?,result=?,result_id=?,reserve_until=?
    WHERE envelope_id=? AND state='accepted'`);
  const enqueue = db.prepare(`INSERT INTO sync_envelopes(account_id,to_slot,to_login_session_id,
    from_slot,from_login_session_id,client_message_id,session_id,kind,payload,created_at,expires_at,publication)
    VALUES(?,?,?,?,?,?,?,?,?,?,?,?)`);
  // After the owner commits, retry identity lives in the receipt ledger.
  // Discard prompt text and answers from the transient delivery queue.
  const ack = db.prepare(`UPDATE sync_envelopes SET acked_at=?,
    payload=json_object('request_id',json_extract(payload,'$.request_id'))
    WHERE id=? AND acked_at IS NULL`);
  const calls = require('./maiim-actions').actions({db,device,senderDevice,now,wake,validId,validWorkspacePath,
    onlineMs,lifetimeMs,attachmentMs,maxPending,capacity,inFlight,reserve,lookup,enqueue,ack,record,
    delivered,maxOpen:MAX_OPEN_RECEIPTS});
  const eraseEnvelope = db.prepare('DELETE FROM sync_envelopes WHERE id=?');
  const retire = db.prepare(`UPDATE maiim_session_receipts SET state='retired',result=NULL,reserve_until=0
    WHERE envelope_id=?`);

  function matches(account, slot, login, session, epoch) {
    return validId(epoch) && room.get(account, slot, login, session)?.receipt_epoch === epoch;
  }
  function snapshot(row, requestId) {
    const state = !row || row.state === 'retired' || (row.state === 'accepted' && row.reserve_until <= now())
      ? 'unknown' : row.state;
    return {request_id: requestId, state, ...(row?.result ? {result: JSON.parse(row.result)} : {})};
  }

  const projection = db.prepare(`SELECT permissions,questions FROM sync_room_state
    WHERE account_id=? AND owner_slot=? AND session_id=?`);
  const claimed = db.prepare(`SELECT 1 FROM maiim_session_receipts WHERE account_id=? AND owner_slot=?
    AND session_id=? AND epoch=? AND operation<>'prompt' AND operation=? AND target_id=?
    AND (state IN ('applied','unknown') OR (state='accepted' AND reserve_until>?)) LIMIT 1`);
  const controlsPending = db.prepare(`SELECT COUNT(*) n FROM sync_envelopes WHERE account_id=?
    AND to_slot=? AND to_login_session_id=? AND publication=3 AND acked_at IS NULL`);

  // These are closed schemas. Never forward arbitrary host operations, file
  // references, user credentials or a free-form approval choice.
  function controlPayload(body) {
    const {action,target_id:id,decision,text,request_id} = body;
    const fields = ['to_slot','to_login_session_id','session_id','session_epoch','request_id','action','target_id'];
    if (typeof id!=='string' || !id.trim() || Buffer.byteLength(id)>128 || /[\x00-\x1f\x7f]/.test(id))
      return null;
    const payload = {action,request_id};
    if (action==='stop' && validId(id)) payload.turnId=id;
    else if (action==='permission' && ['approved','denied','approved_for_session'].includes(decision)) {
      fields.push('decision');
      Object.assign(payload,{id,decision});
    } else if (action==='answer' && typeof text==='string' && text.trim() && Buffer.byteLength(text)<=16384) {
      fields.push('text');
      Object.assign(payload,{id,text});
    } else return null;
    return Object.keys(body).every(k=>fields.includes(k)) ? payload : null;
  }

  function activeTarget(account,body) {
    const live = room.get(account,body.to_slot,body.to_login_session_id,body.session_id);
    if (!live?.controls) return false;
    if (body.action==='stop') return live.busy===1 && live.turn_id===body.target_id;
    const state = projection.get(account,body.to_slot,body.session_id);
    if (!state) return false;
    const items = JSON.parse(body.action==='permission'?state.permissions:state.questions);
    const item = items.find(row=>row?.id===body.target_id);
    return !!item && (body.decision!=='approved_for_session' ||
      (item.allowForSession===true && item.rememberOnApproval!==true));
  }

  // Admission and the return reservation share the same transaction. This
  // lane has its own small cap, independent of the 1,000 publication slots.
  const submit = db.transaction((principal, body, control) => {
    const {accountId, slot, loginSessionId} = principal;
    // The request ID is the only client-supplied identity. Envelope IDs
    // are assigned by the relay and never reused as retry tokens.
    if (!validId(body.request_id,96) || !validId(body.session_id) ||
        !validId(body.to_slot) || !validId(body.to_login_session_id) || body.to_slot === slot) return invalid();
    let payload;
    if (control) {
      const command = controlPayload(body);
      if (!command) return invalid();
      payload = JSON.stringify(command);
    } else {
      if (typeof body.text !== 'string' || (!body.text.trim() && !body.attachments) || Buffer.byteLength(body.text)>16384 ||
          Object.keys(body).some(k => !['to_slot','to_login_session_id','session_id',
            'session_epoch','text','request_id','attachments','quoteMessageId'].includes(k))) return invalid();
      // Resolve bytes only at the owner using its existing room-scoped grant.
      // Reject extra keys instead of blindly forwarding paths or signed URLs.
      const refs = body.attachments;
      if (refs !== undefined && (!Array.isArray(refs) || !refs.length || refs.length > 10 ||
          refs.some(item => !item || Object.keys(item).length !== 1 || typeof item.attachment_id !== 'string' ||
            !/^[a-f0-9]{8}(-[a-f0-9]{4}){3}-[a-f0-9]{12}$/.test(item.attachment_id)))) return invalid();
      if (body.quoteMessageId !== undefined && !validId(body.quoteMessageId)) return invalid();
      if ((refs || body.quoteMessageId) && !room.get(accountId,body.to_slot,body.to_login_session_id,
          body.session_id)?.input_parts) return stale();
      payload = JSON.stringify({request_id:body.request_id,text:body.text,
        attachments:refs,quoteMessageId:body.quoteMessageId});
    }
    if (!matches(accountId,body.to_slot,body.to_login_session_id,body.session_id,body.session_epoch)) return stale();
    const sender = senderDevice(principal,slot);
    const owner = device.get(accountId,body.to_slot);
    if (!sender || sender.login_session_id !== loginSessionId ||
        owner?.login_session_id !== body.to_login_session_id) return stale();
    if (Buffer.byteLength(payload)>65536) return reply(413,{error:'Prompt is too large'});
    const hash = createHash('sha256').update(payload).digest('hex');
    const previous = lookup.get(accountId,slot,loginSessionId,body.request_id);
    if (previous) {
      if (previous.sender_device !== sender.device_id || previous.epoch !== body.session_epoch ||
          previous.content_hash !== hash || previous.owner_slot !== body.to_slot ||
          previous.owner_login !== body.to_login_session_id || previous.session_id !== body.session_id)
        return conflict();
      return reply(200,{...snapshot(previous,body.request_id),id:previous.envelope_id,duplicate:true});
    }
    const timestamp = now();
    if (owner.last_seen <= timestamp-onlineMs) return reply(409,{error:'Target device is offline'});
    if (control) {
      // Across different sending devices the first decision owns the target.
      // Look up a duplicate R above before inspecting mutable business state.
      if (!activeTarget(accountId,body)) return inactive();
      if (claimed.get(accountId,body.to_slot,body.session_id,body.session_epoch,body.action,
          body.target_id,timestamp)) return conflict();
      if (controlsPending.get(accountId,body.to_slot,body.to_login_session_id).n>=MAX_CONTROLS) return busy();
    } else if (capacity.get(accountId,body.to_slot,body.to_login_session_id).n>=maxPending) return busy();
    if (inFlight.get(accountId,slot,loginSessionId,timestamp).n >=
        MAX_OPEN_RECEIPTS + (control?MAX_CONTROLS:0)) return busy();
    // Undelivered controls expire promptly. Only taking the control extends
    // its result window. An expired, unclaimed slot cannot block a fresh tap.
    const expires = timestamp + (control ? CONTROL_DELIVERY_MS : body.attachments ? attachmentMs : lifetimeMs);
    const id = enqueue.run(accountId,body.to_slot,body.to_login_session_id,slot,loginSessionId,
      randomUUID(),body.session_id,control?'session.control':'session.input',payload,timestamp,
      expires,control?CONTROL_LANE:0).lastInsertRowid;
    reserve.run(accountId,slot,loginSessionId,sender.device_id,body.request_id,body.to_slot,
      body.to_login_session_id,body.session_id,body.session_epoch,id,hash,
      timestamp,expires,control?body.action:'prompt',control?body.target_id:'');
    return reply(200,{id,request_id:body.request_id,state:'accepted'});
  });

  const complete = db.transaction((principal, body) => {
    const {accountId,slot,loginSessionId} = principal;
    if (!validId(body.from_slot) || !validId(body.from_login_session_id) ||
        !validId(body.request_id,96) || !Number.isSafeInteger(body.input_id) ||
        !validId(body.session_id) || typeof body.result?.ok !== 'boolean') return invalid();
    const row = lookup.get(accountId,body.from_slot,body.from_login_session_id,body.request_id);
    const sender = senderDevice(principal,body.from_slot);
    if (!row || row.operation.startsWith('invoke:') || row.owner_slot !== slot || row.owner_login !== loginSessionId ||
        row.session_id !== body.session_id || row.envelope_id !== body.input_id ||
        row.epoch !== body.session_epoch || sender?.login_session_id !== row.sender_login ||
        sender.device_id !== row.sender_device ||
        !matches(accountId,slot,loginSessionId,row.session_id,row.epoch)) return stale();
    const value = body.result;
    const control = row.operation!=='prompt';
    if (control && (value.action!==row.operation || value.target_id!==row.target_id ||
        (row.operation==='answer' && value.ok && value.question_id!==row.target_id))) return conflict();
    if (!control && value.ok && (!validId(value.user_message_id) ||
        (value.turnId !== undefined && value.turnId !== '' && !validId(value.turnId)))) return invalid();
    const unknown = value.delivery_unknown === true || value.unknown === true;
    if (unknown && value.ok) return invalid();
    const state = value.ok ? (control?'applied':'received') : unknown ? 'unknown' : 'rejected';
    const result = control ? {ok:value.ok,action:row.operation,target_id:row.target_id,
      ...(unknown ? {delivery_unknown:true} : {}),
      ...(value.ok && row.operation==='answer'?{question_id:row.target_id}:{})} :
      value.ok ? {ok:true,user_message_id:value.user_message_id,
      ...(value.turnId ? {turnId:value.turnId} : {})} :
      unknown ? {ok:false,delivery_unknown:true} : {ok:false};
    const encoded = JSON.stringify(result);
    if (row.state !== 'accepted')
      return row.result === encoded ? reply(200,{state,duplicate:true}) : conflict();
    const timestamp = now();
    if (!delivered.get(row.envelope_id,timestamp)) return stale();
    // A receipt is a bounded, typed mailbox item. No content chunking,
    // transfer reassembly or caller-selected destination is involved.
    const receipt = {request_id:row.request_id,session_epoch:principal.originalEpoch||row.epoch,state,result};
    const until = timestamp+lifetimeMs;
    const resultId = enqueue.run(accountId,row.sender_slot,row.sender_login,slot,loginSessionId,
      randomUUID(),row.session_id,'session.receipt',JSON.stringify(receipt),timestamp,until,RECEIPT_LANE).lastInsertRowid;
    record.run(state,encoded,resultId,until,row.envelope_id);
    ack.run(timestamp,row.envelope_id);
    return reply(200,{state});
  });

  function query(principal,body) {
    const {accountId,slot,loginSessionId} = principal;
    if (!Array.isArray(body.request_ids) || !body.request_ids.length || body.request_ids.length>QUERY_BATCH ||
        body.request_ids.some(id=>!validId(id,96)) || !validId(body.to_slot) ||
        !validId(body.to_login_session_id) || !validId(body.session_id)) return invalid();
    if (!matches(accountId,body.to_slot,body.to_login_session_id,body.session_id,body.session_epoch)) return stale();
    const sender = senderDevice(principal,slot);
    return reply(200,{receipts:body.request_ids.map(id=>{
      const row = lookup.get(accountId,slot,loginSessionId,id);
      return snapshot(row && !row.operation.startsWith('invoke:') && row.epoch === body.session_epoch && row.sender_device === sender?.device_id
        ? row : null,id);
    })});
  }

  // Called within the directory/room transaction. Keep a dedup tombstone
  // but remove pending input, return payload and readable result together.
  function revoke(account, slot, session, ownerOnly=false) {
    // Retire only indexes owned by this slot, never rooms it merely viewed.
    if (session === undefined) db.prepare('DELETE FROM maiim_room_changes WHERE account_id=? AND owner_slot=?').run(account,slot);
    else db.prepare('DELETE FROM maiim_room_changes WHERE account_id=? AND owner_slot=? AND session_id=?')
      .run(account,slot,session);
    const rows = session === undefined
      ? db.prepare(`SELECT envelope_id,result_id FROM maiim_session_receipts WHERE account_id=?
          AND (owner_slot=? OR sender_slot=?) AND state<>'retired'`).all(account,slot,ownerOnly?null:slot)
      : db.prepare(`SELECT envelope_id,result_id FROM maiim_session_receipts
          WHERE account_id=? AND owner_slot=? AND session_id=? AND state<>'retired'`).all(account,slot,session);
    if (session!==undefined) {
      // Room deletion can race the final owner reply. Only a delete already
      // taken by the same device may outlive that directory entry.
      rows.push(...db.prepare(`SELECT r.envelope_id,r.result_id FROM maiim_session_receipts r
        LEFT JOIN sync_envelopes e ON e.id=r.envelope_id
        WHERE r.account_id=? AND r.owner_slot=? AND r.session_id='session_lifecycle' AND r.target_id=?
          AND r.state<>'retired' AND (r.operation='invoke:session_set_workspace' OR
          (r.operation='invoke:session_delete' AND r.state='accepted' AND e.delivered_at IS NULL))`)
        .all(account,slot,session));
    }
    for (const row of rows) {
      eraseEnvelope.run(row.envelope_id);
      if (row.result_id) eraseEnvelope.run(row.result_id);
      retire.run(row.envelope_id);
    }
  }

  function handle(op,principal,body) {
    if (['session.invoke','session.resolve','session.lookup'].includes(op)) return calls.handle(op,principal,body);
    if (op === 'session.query') return query(principal,body);
    const sending = op==='session.submit' || op==='session.control';
    const res = sending ? submit(principal,body,op==='session.control') : complete(principal,body);
    if (res.statusCode === 200 && !res.body.duplicate)
      wake(principal.accountId, sending ? body.to_slot : body.from_slot,
        sending ? body.to_login_session_id : body.from_login_session_id);
    return res;
  }
  const extendInput = db.prepare('UPDATE sync_envelopes SET expires_at=? WHERE id=?');
  const extendReceipt = db.prepare('UPDATE maiim_session_receipts SET reserve_until=? WHERE envelope_id=?');
  const settleStale = db.prepare(`UPDATE maiim_session_receipts SET state=?,result=?,reserve_until=0
    WHERE envelope_id=? AND state='accepted'`);
  function canDeliver(item,receiver) {
    const row = forDelivery.get(item.id);
    if (!row) return false;
    if (activeTarget(receiver.accountId,{to_slot:receiver.slot,
        to_login_session_id:receiver.loginSessionId,session_id:item.session_id,
        action:row.operation,target_id:row.target_id,decision:JSON.parse(item.payload).decision})) return true;
    // A stale target is never handed to the host. Queries resolve even if
    // the sender missed the change of turn or the original approval.
    settleStale.run('rejected',JSON.stringify({ok:false,action:row.operation,target_id:row.target_id}),item.id);
    eraseEnvelope.run(item.id);
    return false;
  }
  function forInbox(id) {
    const row=forDelivery.get(id);
    if (row && row.operation!=='prompt') {
      const until=now()+lifetimeMs;
      extendInput.run(until,id);
      extendReceipt.run(until,id);
    }
    return row?.epoch;
  }
  return {handle, revoke, forInbox, canDeliver, invocation:calls.delivery};
}
module.exports = {installSessionReceipts, sessionReceipts};
