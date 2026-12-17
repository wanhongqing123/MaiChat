'use strict';

// MaiIM v1: same-account prompts and ordered media references. The owner remains the sole writer
// of Session history. The relay stores routing facts, hashes and receipt IDs,
// never a second prompt body or a model response.
const { createHash, randomUUID } = require('node:crypto');

const MAX_OPEN_RECEIPTS = 128;
const QUERY_BATCH = 32;
const RECEIPT_LANE = 2;
const reply = (statusCode, body) => ({statusCode, body});
const invalid = () => reply(400, {error: 'Invalid Session receipt'});
const stale = () => reply(409, {error: 'Session binding changed', errorCode: 'SESSION_REPLACED'});
const conflict = () => reply(409, {error: 'Request identity conflict', errorCode: 'REQUEST_CONFLICT'});
const busy = () => reply(429, {error: 'Session queue full', errorCode: 'QUEUE_FULL'});

function installSessionReceipts(db) {
  if (!db.pragma('table_info(sync_sessions)').some(c => c.name === 'receipt_epoch'))
    db.exec('ALTER TABLE sync_sessions ADD COLUMN receipt_epoch TEXT');
  if (!db.pragma('table_info(sync_sessions)').some(c => c.name === 'input_parts'))
    db.exec('ALTER TABLE sync_sessions ADD COLUMN input_parts INTEGER NOT NULL DEFAULT 0');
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
}

function sessionReceipts({db, device, now, wake, validId, onlineMs, lifetimeMs, attachmentMs, maxPending}) {
  const room = db.prepare(`SELECT receipt_epoch,input_parts FROM sync_sessions
    WHERE account_id=? AND slot=? AND login_session_id=? AND session_id=?`);
  const lookup = db.prepare(`SELECT * FROM maiim_session_receipts
    WHERE account_id=? AND sender_slot=? AND sender_login=? AND request_id=?`);
  const forDelivery = db.prepare(`SELECT epoch FROM maiim_session_receipts
    WHERE envelope_id=? AND state='accepted'`);
  const inFlight = db.prepare(`SELECT COUNT(*) n FROM maiim_session_receipts r
    LEFT JOIN sync_envelopes e ON e.id=r.result_id
    WHERE r.account_id=? AND r.sender_slot=? AND r.sender_login=? AND r.reserve_until>?
    AND (r.state='accepted' OR e.acked_at IS NULL AND e.id IS NOT NULL)`);
  const capacity = db.prepare(`SELECT COUNT(*) n FROM sync_envelopes WHERE account_id=?
    AND to_slot=? AND to_login_session_id=? AND acked_at IS NULL AND publication<>2`);
  const reserve = db.prepare(`INSERT INTO maiim_session_receipts
    (account_id,sender_slot,sender_login,sender_device,request_id,owner_slot,owner_login,
     session_id,epoch,envelope_id,content_hash,state,created_at,reserve_until)
    VALUES (?,?,?,?,?,?,?,?,?,?,?,'accepted',?,?)`);
  const delivered = db.prepare('SELECT 1 FROM sync_envelopes WHERE id=? AND delivered_at IS NOT NULL AND expires_at>?');
  const record = db.prepare(`UPDATE maiim_session_receipts SET state=?,result=?,result_id=?,reserve_until=?
    WHERE envelope_id=? AND state='accepted'`);
  const enqueue = db.prepare(`INSERT INTO sync_envelopes(account_id,to_slot,to_login_session_id,
    from_slot,from_login_session_id,client_message_id,session_id,kind,payload,created_at,expires_at,publication)
    VALUES(?,?,?,?,?,?,?,?,?,?,?,?)`);
  const ack = db.prepare('UPDATE sync_envelopes SET acked_at=? WHERE id=? AND acked_at IS NULL');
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

  // Admission and the return reservation share the same transaction. This
  // lane has its own small cap, independent of the 1,000 publication slots.
  const submit = db.transaction((principal, body) => {
    const {accountId, slot, loginSessionId} = principal;
    // The request ID is the only client-supplied identity. Envelope IDs
    // are assigned by the relay and never reused as retry tokens.
    if (!validId(body.request_id,96) || !validId(body.session_id) ||
        !validId(body.to_slot) || !validId(body.to_login_session_id) || body.to_slot === slot ||
        typeof body.text !== 'string' || (!body.text.trim() && !body.attachments) || Buffer.byteLength(body.text)>16384 ||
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
    if (!matches(accountId,body.to_slot,body.to_login_session_id,body.session_id,body.session_epoch)) return stale();
    const sender = device.get(accountId,slot);
    const owner = device.get(accountId,body.to_slot);
    if (!sender || sender.login_session_id !== loginSessionId ||
        owner?.login_session_id !== body.to_login_session_id) return stale();
    const payload = JSON.stringify({request_id:body.request_id,text:body.text,
      attachments:refs,quoteMessageId:body.quoteMessageId});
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
    if (capacity.get(accountId,body.to_slot,body.to_login_session_id).n >= maxPending ||
        inFlight.get(accountId,slot,loginSessionId,timestamp).n >= MAX_OPEN_RECEIPTS) return busy();
    const expires = timestamp + (refs ? attachmentMs : lifetimeMs);
    const id = enqueue.run(accountId,body.to_slot,body.to_login_session_id,slot,loginSessionId,
      randomUUID(),body.session_id,'session.input',payload,timestamp,expires,0).lastInsertRowid;
    reserve.run(accountId,slot,loginSessionId,sender.device_id,body.request_id,body.to_slot,
      body.to_login_session_id,body.session_id,body.session_epoch,id,hash,
      timestamp,expires);
    return reply(200,{id,request_id:body.request_id,state:'accepted'});
  });

  const complete = db.transaction((principal, body) => {
    const {accountId,slot,loginSessionId} = principal;
    if (!validId(body.from_slot) || !validId(body.from_login_session_id) ||
        !validId(body.request_id,96) || !Number.isSafeInteger(body.input_id) ||
        !validId(body.session_id) || typeof body.result?.ok !== 'boolean') return invalid();
    const row = lookup.get(accountId,body.from_slot,body.from_login_session_id,body.request_id);
    const sender = device.get(accountId,body.from_slot);
    if (!row || row.owner_slot !== slot || row.owner_login !== loginSessionId ||
        row.session_id !== body.session_id || row.envelope_id !== body.input_id ||
        row.epoch !== body.session_epoch || sender?.login_session_id !== row.sender_login ||
        sender.device_id !== row.sender_device ||
        !matches(accountId,slot,loginSessionId,row.session_id,row.epoch)) return stale();
    const value = body.result;
    if (value.ok && (!validId(value.user_message_id) ||
        (value.turnId !== undefined && value.turnId !== '' && !validId(value.turnId)))) return invalid();
    const unknown = value.delivery_unknown === true || value.unknown === true;
    if (unknown && value.ok) return invalid();
    const state = value.ok ? 'received' : unknown ? 'unknown' : 'rejected';
    const result = value.ok ? {ok:true,user_message_id:value.user_message_id,
      ...(value.turnId ? {turnId:value.turnId} : {})} :
      unknown ? {ok:false,delivery_unknown:true} : {ok:false};
    const encoded = JSON.stringify(result);
    if (row.state !== 'accepted')
      return row.result === encoded ? reply(200,{state,duplicate:true}) : conflict();
    const timestamp = now();
    if (!delivered.get(row.envelope_id,timestamp)) return stale();
    // A receipt is a bounded, typed mailbox item. No content chunking,
    // transfer reassembly or caller-selected destination is involved.
    const receipt = {request_id:row.request_id,session_epoch:row.epoch,state,result};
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
    const sender = device.get(accountId,slot);
    return reply(200,{receipts:body.request_ids.map(id=>{
      const row = lookup.get(accountId,slot,loginSessionId,id);
      return snapshot(row && row.epoch === body.session_epoch && row.sender_device === sender?.device_id
        ? row : null,id);
    })});
  }

  // Called within the directory/room transaction. Keep a dedup tombstone
  // but remove pending input, return payload and readable result together.
  function revoke(account, slot, session) {
    // Retire only indexes owned by this slot, never rooms it merely viewed.
    if (session === undefined) db.prepare('DELETE FROM maiim_room_changes WHERE account_id=? AND owner_slot=?').run(account,slot);
    else db.prepare('DELETE FROM maiim_room_changes WHERE account_id=? AND owner_slot=? AND session_id=?')
      .run(account,slot,session);
    const rows = session === undefined
      ? db.prepare(`SELECT envelope_id,result_id FROM maiim_session_receipts WHERE account_id=?
          AND (owner_slot=? OR sender_slot=?) AND state<>'retired'`).all(account,slot,slot)
      : db.prepare(`SELECT envelope_id,result_id FROM maiim_session_receipts
          WHERE account_id=? AND owner_slot=? AND session_id=? AND state<>'retired'`).all(account,slot,session);
    for (const row of rows) {
      eraseEnvelope.run(row.envelope_id);
      if (row.result_id) eraseEnvelope.run(row.result_id);
      retire.run(row.envelope_id);
    }
  }

  function handle(op,principal,body) {
    if (op === 'session.query') return query(principal,body);
    const sending = op === 'session.submit';
    const res = (sending ? submit : complete)(principal,body);
    if (res.statusCode === 200 && !res.body.duplicate)
      wake(principal.accountId, sending ? body.to_slot : body.from_slot,
        sending ? body.to_login_session_id : body.from_login_session_id);
    return res;
  }
  return {handle, revoke, epochFor: id => forDelivery.get(id)?.epoch};
}
module.exports = {installSessionReceipts, sessionReceipts};
