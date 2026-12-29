'use strict';

const { createHash, randomUUID } = require('node:crypto');
const { matchesConversation } = require('./maiim-conversation');
const nodePath = require('node:path');
const logs = require('./maiim-diagnostics');
const { sessionReceipts } = require('./maiim-session');

const DEVICE_SLOTS = new Set(['ios_phone', 'android_phone', 'tablet', 'mac', 'windows']);
const ONLINE_TIMEOUT_MS = 45_000;
const ENVELOPE_LIFETIME_MS = 10 * 60_000;
const ATTACHMENT_COMMAND_LIFETIME_MS = 2 * 60 * 60_000;
const EVENT_RETRY_MS = 30_000;
const MAX_PAYLOAD_BYTES = 64 * 1024;
// The per-device safety bound applies to an assembled directory. Each
// incoming WebSocket frame still has the original 96 KiB budget.
const MAX_SESSIONS = 4096;
const MAX_PENDING = 1000;
const INBOX_BATCH = 8;
const PUBLICATION_MINIMUM = 2;
const RECEIPT_LIFETIME_MS = 30 * 24 * 60 * 60_000;
// Match the existing clients' complete publish-body budget. Image receipts and
// tool metadata can push a finished report past 48 KiB without exceeding that
// transport contract; rejecting it would leave the older running copy stored.
const MAX_ROOM_MESSAGE_BYTES = 95 * 1024;
const MAX_QUESTION_MESSAGES = 64;
const MAX_QUESTION_MESSAGES_BYTES = 48 * 1024;
const SESSION_LIFECYCLE_ID = 'session_lifecycle';

function reply(statusCode, body) { return { statusCode, body }; }
function validId(value, max = 128) {
  return typeof value === 'string' && value.length > 0 && value.length <= max &&
    /^[A-Za-z0-9_-]+$/.test(value);
}

function validTitle(value) {
  return typeof value === 'string' && [...value].length <= 120 &&
    Buffer.byteLength(value, 'utf8') <= 480 &&
    !/[\u0000-\u001f\u007f-\u009f]/u.test(value);
}
function validWorkspacePath(value) {
  return typeof value === 'string' && value.length > 0 &&
    Buffer.byteLength(value, 'utf8') <= 4096 &&
    !/[\u0000-\u001f\u007f-\u009f]/u.test(value) &&
    (nodePath.posix.isAbsolute(value) || nodePath.win32.isAbsolute(value));
}

function validRemoteImage(part,slot,sessionId) {
  const image = part?.remoteImage;
  if (image === undefined) return true;
  const fields = new Set(['state','retention','attachment_id','owner_login_session_id',
    'room_key','name','media_type','content_type','size_bytes','expires_at','error_code',
    'owner_slot','session_id','message_id','part_id','generation']);
  if (part.kind !== 'image' || part.remotePartId !== part.id || !image ||
      typeof image !== 'object' || Array.isArray(image) ||
      Object.keys(image).some(key => !fields.has(key)) || image.retention !== 'temporary' ||
      !['pending','ready','failed','expired'].includes(image.state)) return false;
  if (image.expires_at !== undefined && (!Number.isSafeInteger(image.expires_at) || image.expires_at <= 0)) return false;
  if (image.generation !== undefined && (!Number.isSafeInteger(image.generation) || image.generation < 0)) return false;
  if (image.state !== 'ready') return true;
  return /^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$/.test(image.attachment_id || '') &&
    validId(image.owner_login_session_id) && image.room_key === `${slot}:${sessionId}` &&
    image.media_type === 'image' && ['image/jpeg','image/png','image/webp','image/heic','image/gif'].includes(image.content_type) &&
    Number.isSafeInteger(image.size_bytes) && image.size_bytes > 0 && image.size_bytes <= 20_000_000 &&
    Number.isSafeInteger(image.expires_at) && typeof image.name === 'string' && image.name.length > 0 &&
    Buffer.byteLength(image.name) <= 240 && !/[\u0000-\u001f\u007f-\u009f/\\]/u.test(image.name);
}

// Same-generation snapshots retain the original immutable receipt. An explicit
// next generation is a control-plane lease, never a caller-chosen object key or expiry.
function mergeRemoteImage(previous,part,principal,sessionId,messageId,serverNow) {
  const saved = previous?.remoteImage;
  const next = part.remoteImage;
  const conflict = () => {
    const error = new Error('Image publication identity changed');
    error.code = 'IMAGE_PUBLICATION_CONFLICT'; throw error;
  };
  const currentGeneration = saved?.generation ?? 0;
  const nextGeneration = next?.generation ?? 0;
  if (!saved || part.kind !== 'image') {
    if (next && nextGeneration !== 0) conflict();
    return part;
  }
  if (!next) return { ...part,remoteImage:saved };
  // A delayed old owner snapshot must not overwrite or reopen the newer lease.
  if (nextGeneration < currentGeneration) return { ...part,remoteImage:saved };
  if (nextGeneration > currentGeneration) {
    const settled = saved.state === 'failed' || saved.state === 'expired' ||
      (saved.state === 'ready' && saved.expires_at <= serverNow);
    if (!settled || nextGeneration !== currentGeneration+1 || next.state !== 'pending') conflict();
    for (const key of ['attachment_id','room_key','name','media_type','content_type','size_bytes','expires_at','error_code'])
      if (next[key] !== undefined) conflict();
    if (next.owner_login_session_id !== undefined && next.owner_login_session_id !== principal.loginSessionId) conflict();
    for (const [key,value] of Object.entries({owner_slot:principal.slot,session_id:sessionId,message_id:messageId,part_id:part.id}))
      if (next[key] !== undefined && next[key] !== value) conflict();
    return { ...part,remoteImage:{...next,owner_login_session_id:principal.loginSessionId} };
  }
  if (currentGeneration > 0) {
    for (const [key,value] of Object.entries({owner_slot:principal.slot,session_id:sessionId,message_id:messageId,part_id:part.id}))
      if (next[key] !== undefined && next[key] !== value) conflict();
    if (saved.state === 'pending' && next.state === 'ready' && next.expires_at <= serverNow) conflict();
  }
  if (next) for (const key of ['attachment_id','owner_login_session_id','room_key',
    'name','media_type','content_type','size_bytes','expires_at']) {
    if (saved[key] !== undefined && next[key] !== undefined && saved[key] !== next[key]) {
      conflict();
    }
  }
  if (!next || (saved.state !== 'pending' && next.state === 'pending') ||
      (['failed','expired'].includes(saved.state) && next.state !== saved.state))
    return { ...part,remoteImage:saved };
  return { ...part,remoteImage:{...saved,...next} };
}

// These are display projections of child-owned question tools, not extra root messages.
// Bound both count and bytes before the transaction or event fanout touches the database.
function validQuestionMessages(value) {
  if (value === undefined) return true;
  if (!Array.isArray(value) || value.length > MAX_QUESTION_MESSAGES ||
      Buffer.byteLength(JSON.stringify(value)) > MAX_QUESTION_MESSAGES_BYTES) return false;
  if (new Set(value.map(message => message?.id)).size !== value.length) return false;
  return value.every(message => message && typeof message === 'object' && !Array.isArray(message) &&
    validId(message.id) && validId(message.sessionId) && message.role === 'assistant' &&
    message.questionProjection === true && Array.isArray(message.parts) && message.parts.length > 0 &&
    message.parts.every(part => part && typeof part === 'object' && !Array.isArray(part) &&
      validId(part.id) && part.kind === 'tool' && part.tool === 'question' &&
      typeof part.input === 'string' && (part.output === undefined || typeof part.output === 'string') &&
      (part.error === undefined || typeof part.error === 'string')));
}

function createSessionSyncService({ db, authorize, now = Date.now, shortPoll=false, onRoomChange,studio,chat,relay,trialAccounts }) {
  const {restrictTrial}=require('./maiim-trial');
  chat=restrictTrial(chat,trialAccounts);
  relay=restrictTrial(relay,trialAccounts);
  // One message database and writer for Session, connector and Studio.
  // Workstation grants are deliberately not normal account sessions.
  const ordinary = chat && require('./maiim-chat').createChat({
    db,now,...chat,relayTarget:(p,record,frame)=>forwarding?.nativeTarget(p,record,frame)
  });
  const workstation=studio && require('./studio-maiim').createStudioMaiIM({
    db,now,json:reply,authorize:studio.authorize,storage:studio.storage,
    onDirectory:account=>publishCatalog(account,{studio:true})
  });
  if (!db || typeof authorize !== 'function') throw new Error('Sync service needs a store and auth');
  // Install the retirement triggers after both optional inbox schemas exist.
  const cleanupChatFiles = (chat || studio) && require('./chat-file-cleanup')
    .chatFileCleanup(db,now,chat?.storage || studio?.storage);
  const waiters = new Map();
  const mailboxes = new Map();
  const catalogs = new Map();
  const history = require('./maiim-history').roomHistory(db,validId);
  // Live, negotiated destinations consume revisions instead of duplicate
  // publication fragments. Legacy observers keep their original mailbox.
  const observers = new Map();
  const mailbox = require('./maiim-mailbox').createMailbox(db,now);
  function observe(principal, forward) {
    const id = key(principal.accountId,principal.slot,principal.loginSessionId);
    const token = {principal,forward,following:new Set(),resumes:new Map()};
    observers.set(id,token);
    return () => { if (observers.get(id)===token) observers.delete(id); };
  }
  const device = db.prepare('SELECT * FROM sync_devices WHERE account_id=? AND slot=?');
  const currentSession = db.prepare(`SELECT controls FROM sync_sessions
    WHERE account_id=? AND slot=? AND login_session_id=? AND session_id=?`);
  const pending = db.prepare(`SELECT id,from_slot,from_login_session_id,
    client_message_id,session_id,kind,payload,created_at FROM sync_envelopes
    WHERE account_id=? AND to_slot=? AND to_login_session_id=? AND acked_at IS NULL
      AND publication=? AND expires_at>? AND (delivered_at IS NULL OR
        (kind IN ('event','session.receipt','session.result') AND delivered_at<=?))
    ORDER BY id LIMIT ?`);

  function key(accountId, slot, loginSessionId) {
    return `${accountId}:${slot}:${loginSessionId}`;
  }
  function wake(accountId, slot, loginSessionId) {
    const target = key(accountId, slot, loginSessionId);
    const callbacks = waiters.get(target);
    waiters.delete(target);
    if (callbacks) for (const callback of callbacks) callback();
    for (const callback of mailboxes.get(target) || []) callback();
  }
  function publishCatalog(accountId, change) {
    for (const callback of catalogs.get(accountId) || []) callback(change);
  }
  function subscribe(principal, onMailbox, onCatalog) {
    const target = key(principal.accountId, principal.slot, principal.loginSessionId);
    const mailboxListeners = mailboxes.get(target) || new Set();
    const catalogListeners = catalogs.get(principal.accountId) || new Set();
    mailboxListeners.add(onMailbox);
    catalogListeners.add(onCatalog);
    mailboxes.set(target, mailboxListeners);
    catalogs.set(principal.accountId, catalogListeners);
    return () => {
      mailboxListeners.delete(onMailbox);
      catalogListeners.delete(onCatalog);
      if (!mailboxListeners.size) mailboxes.delete(target);
      if (!catalogListeners.size) catalogs.delete(principal.accountId);
    };
  }
  // No cross-account room grants, directory cache or command tickets.
  // Desktop discovery uses its own friend check in the signaling service.
  function markDisconnected(principal) {
    db.prepare(`UPDATE sync_envelopes SET delivered_at=NULL
      WHERE account_id=? AND to_slot=? AND to_login_session_id=?
        AND kind IN ('event','session.receipt','session.result') AND acked_at IS NULL`).run(
      principal.accountId, principal.slot, principal.loginSessionId);
    const changed = db.prepare(`UPDATE sync_devices SET last_seen=0
      WHERE account_id=? AND slot=? AND login_session_id=? AND last_seen!=0`).run(
      principal.accountId, principal.slot, principal.loginSessionId);
    if (changed.changes) publishCatalog(principal.accountId);
  }
  function isCurrent(principal) {
    // Only the trusted peer adapter sets this after matching both connection
    // generations. A remote viewer never registers a shadow local device.
    if (principal.peerSource) return principal.peerSenders.get(principal.slot)?.login_session_id===principal.loginSessionId;
    const row = device.get(principal.accountId, principal.slot);
    return row && row.login_session_id === principal.loginSessionId;
  }
  const readPending = db.transaction(principal => {
    const timestamp = now();
    // Both replies and publications may contain opaque event chunks. Classify
    // by their write path, never by client fields or decoded chunk contents.
    const take = (publication, limit) => pending.all(principal.accountId, principal.slot,
      principal.loginSessionId, publication, timestamp, timestamp - EVENT_RETRY_MS, limit);
    // A terminal owner receipt has already been reserved. Let it precede
    // ordinary events without starving prompts or history publication.
    const receipts = take(2, 2);
    // Controls can interrupt a turn even with a saturated input mailbox.
    // Never mark a deferred request delivered or replay a control.
    const controls = take(3,32).filter(row=>maiim.canDeliver(row,principal)).slice(0,2);
    const room = INBOX_BATCH - receipts.length - controls.length;
    const direct = take(0, room);
    const updates = take(1, Math.max(PUBLICATION_MINIMUM, room - direct.length));
    // Keep the wire limit and reserve progress for both streams. Only mark
    // the final selection delivered, so deferred commands remain eligible.
    const rows = receipts.concat(controls,direct.slice(0, room - updates.length), updates);
    const markCommand = db.prepare(`UPDATE sync_envelopes SET delivered_at=?
      WHERE id=?`);
    for (const row of rows) markCommand.run(timestamp, row.id);
    return rows.map(row => {
      if (row.kind==='session.invoke') {
        const request=maiim.invocation(row.id);
        return {...row, client_message_id:request.request_id, invoke_epoch:request.epoch,
          to_login_session_id:principal.loginSessionId, payload:JSON.parse(row.payload)};
      }
      const epoch = (row.kind === 'session.input' || row.kind === 'session.control') && maiim.forInbox(row.id);
      // Bind queued native input to the receiving login even if the client
      // reconnects between reading the inbox and reaching its owner queue.
      const payload = JSON.parse(row.payload);
      // Commands retain their existing closed schema. The relay binds the
      // public identity after resolving the route, outside the command body.
      let conversation;
      if (epoch || row.kind==='session.receipt') {
        const kind = row.kind==='session.receipt' ? 'receipt' : row.kind==='session.input' ? 'input' :
          payload.action==='permission' ? 'approval' : payload.action==='answer' ? 'question' : 'interrupt';
        const id=payload.request_id;
        if (id) conversation={ns:'mai.conversation',v:1,kind,id,sessionId:row.session_id,
          turnId:payload.result?.turnId || payload.turnId || (kind==='input'?id:''),
          ...(payload.state ? {state:payload.state} : {})};
      }
      return { ...row, payload, ...(conversation ? {conversation} : {}),
        ...(epoch ? {session_epoch:epoch, to_login_session_id:principal.loginSessionId} : {}) };
    });
  });
  function cleanup() {
    forwarding?.sweep.immediate();
    mailbox.cleanup();
    workstation?.sweep();
    db.prepare('DELETE FROM sync_envelopes WHERE expires_at<=? OR acked_at<=?')
      .run(now(), now() - 60_000);
    db.prepare('DELETE FROM maiim_session_receipts WHERE created_at<=?').run(now() - RECEIPT_LIFETIME_MS);
    db.prepare('DELETE FROM sync_message_receipts WHERE created_at<=?')
      .run(now() - RECEIPT_LIFETIME_MS);
  }
  const insertMessage = db.transaction((principal, body, payload, payloadHash) => {
    const inserted = db.prepare(`INSERT INTO sync_envelopes(account_id,to_slot,
      to_login_session_id,from_slot,from_login_session_id,client_message_id,session_id,
      kind,payload,created_at,expires_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)`).run(
      principal.accountId, body.to_slot, body.to_login_session_id, principal.slot,
      principal.loginSessionId, body.client_message_id, body.session_id, body.kind,
      payload, now(), now() +
        (body.kind === 'command' && ['prompt', 'steer'].includes(body.payload?.action) &&
         body.payload.attachments?.length ? ATTACHMENT_COMMAND_LIFETIME_MS :
         ENVELOPE_LIFETIME_MS));
    const id = Number(inserted.lastInsertRowid);
    db.prepare(`INSERT INTO sync_message_receipts(account_id,from_slot,
      from_login_session_id,client_message_id,to_slot,to_login_session_id,
      session_id,kind,payload_hash,envelope_id,created_at)
      VALUES(?,?,?,?,?,?,?,?,?,?,?)`).run(principal.accountId, principal.slot,
      principal.loginSessionId, body.client_message_id, body.to_slot,
      body.to_login_session_id, body.session_id, body.kind, payloadHash, id, now());
    return id;
  });
  const maiim = sessionReceipts({db, device, now, wake, validId, validWorkspacePath,
    onlineMs:ONLINE_TIMEOUT_MS, lifetimeMs:ENVELOPE_LIFETIME_MS, attachmentMs:ATTACHMENT_COMMAND_LIFETIME_MS, maxPending:MAX_PENDING});
  // The relay has no privileged session bypass. Its forwarder is a normal
  // signed-in owner, and admission reuses the same transaction and ledger.
  const forwarding=relay && require('./maiim-relay').createRelay({
    db,now,device,friendAccess:relay.friendAccess,maiim,isCurrent
  });
  const commitWithRelay=db.transaction((op,p,body)=>{
    const result=maiim.handle(op,p,body);
    if (result.statusCode===200) forwarding.committed(p,body);
    return result;
  });
  // Peer-routed catalogs are maintained by a separate directory. They use
  // explicit follows until the owner node can attest offline installations.
  const wantsInbox=(principal,body)=>!principal.peerSenders && body.maiim_version===1 &&
    body.maiim_sync===1 && body.maiim_local===1 && body.maiim_resume===1 &&
    body.maiim_mailbox===1 && body.maiim_all_rooms===1;
  const updatePresence = db.transaction((principal, body) => {
    const previous = device.get(principal.accountId, principal.slot);
    // Only keep an epoch across a continuous grant for the same installation.
    const epochs = new Map();
    const actionEpochs = new Map();
    const actions = body.maiim_actions===1 && body.maiim_version===1;
    const sameDevice = previous && previous.login_session_id===principal.loginSessionId &&
      previous.device_id===body.device_id;
    const deviceEpoch = actions ? (sameDevice && !principal.freshOwner && previous.invoke_epoch || randomUUID()) : null;
    if (previous && (!sameDevice || (previous.invoke_epoch && !actions))) {
      maiim.revoke(principal.accountId,principal.slot);
    } else if (previous && principal.freshOwner) {
      // Returning to an older SQLite file is not a continuous ownership
      // grant. Retire this host's inputs, not its requests to other hosts.
      maiim.revoke(principal.accountId,principal.slot,undefined,true);
    } else if (previous) {
      for (const row of db.prepare(`SELECT session_id,receipt_epoch,input_parts,controls,invoke_epoch FROM sync_sessions
        WHERE account_id=? AND slot=?`).all(principal.accountId,principal.slot)) {
        if ((row.input_parts && body.maiim_parts !== 1) || (row.controls && body.maiim_controls !== 1)) {
          maiim.revoke(principal.accountId,principal.slot,row.session_id);
          continue;
        }
        if (row.receipt_epoch) epochs.set(row.session_id,row.receipt_epoch);
        if (row.invoke_epoch) actionEpochs.set(row.session_id,row.invoke_epoch);
      }
    }
    if (previous && previous.login_session_id !== principal.loginSessionId) {
      db.prepare(`DELETE FROM sync_envelopes WHERE account_id=? AND to_slot=?
        AND to_login_session_id=?`).run(principal.accountId, principal.slot,
        previous.login_session_id);
    }
    db.prepare(`INSERT INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen,invoke_epoch,all_room_viewer)
      VALUES(?,?,?,?,?,?,?,?) ON CONFLICT(account_id,slot) DO UPDATE SET
      login_session_id=excluded.login_session_id,device_id=excluded.device_id,
      name=excluded.name,last_seen=excluded.last_seen,invoke_epoch=excluded.invoke_epoch,
      all_room_viewer=excluded.all_room_viewer`).run(principal.accountId,
      principal.slot, principal.loginSessionId, body.device_id, body.name, now(),deviceEpoch,
      wantsInbox(principal,body)?mailbox.viewer(principal,body):null);
    db.prepare('DELETE FROM sync_sessions WHERE account_id=? AND slot=?')
      .run(principal.accountId, principal.slot);
    const insert = db.prepare(`INSERT INTO sync_sessions(account_id,slot,login_session_id,
      session_id,title,updated_at,busy,turn_id,receipt_epoch,input_parts,controls,invoke_epoch) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)`);
    for (const session of body.sessions) {
      const enabled = body.maiim_version === 1 && !session.id.startsWith('hcx_');
      const epoch = enabled ? epochs.get(session.id) || randomUUID() : null;
      if (enabled) epochs.delete(session.id);
      insert.run(principal.accountId, principal.slot, principal.loginSessionId, session.id,
        session.title, session.updated_at, session.busy === true ? 1 : 0, session.turnId || '', epoch, enabled && body.maiim_parts === 1 ? 1 : 0,
        enabled && body.maiim_controls === 1 ? 1 : 0,
        actions ? actionEpochs.get(session.id) || randomUUID() : null);
      actionEpochs.delete(session.id);
    }
    for (const id of new Set([...epochs.keys(),...actionEpochs.keys()])) maiim.revoke(principal.accountId,principal.slot,id);
    return previous?.login_session_id;
  });

  // Only current control state is needed when a viewer opens a room. Keep
  // pending prompts in memory, never a transcript or a replay buffer.
  const pendingControls = new Map();
  const imageGrant = db.prepare(`SELECT payload FROM maiim_image_grants
    WHERE account_id=? AND owner_slot=? AND session_id=? AND message_id=?`);
  const saveGrant = db.prepare('INSERT OR REPLACE INTO maiim_image_grants VALUES(?,?,?,?,?)');
  const deleteGrant = db.prepare(`DELETE FROM maiim_image_grants
    WHERE account_id=? AND owner_slot=? AND session_id=? AND message_id=?`);
  const liveRoom = db.prepare(`SELECT login_session_id,receipt_epoch,invoke_epoch,busy,turn_id FROM sync_sessions
    WHERE account_id=? AND slot=? AND session_id=?`);
  function liveKey(account,slot,session,row) {
    return JSON.stringify([account,slot,row.login_session_id,session,row.receipt_epoch||row.invoke_epoch]);
  }
  function follow(principal,body) {
    const {accountId,slot,loginSessionId}=principal;
    const observer=observers.get(key(accountId,slot,loginSessionId));
    if (!observer?.forward || !isCurrent(principal) || !validId(body.session_id) ||
        !DEVICE_SLOTS.has(body.owner_slot) || body.owner_slot===slot) return reply(403,{error:'Invalid subscription'});
    const row=liveRoom.get(accountId,body.owner_slot,body.session_id);
    if (!row || !body.session_epoch || (row.receipt_epoch||row.invoke_epoch)!==body.session_epoch ||
        row.login_session_id!==body.owner_login) return reply(409,{error:'Session replaced'});
    const id=liveKey(accountId,body.owner_slot,body.session_id,row);
    // Negotiate explicitly. A live-only device must not accumulate mail.
    let queued;
    if (body.mailbox===1) {
      const deviceRow=principal.peerSource?principal.peerSenders.get(slot):device.get(accountId,slot);
      if (!deviceRow?.device_id) return reply(409,{error:'Viewer unavailable'});
      const target=mailbox.viewer(principal,deviceRow);
      queued=mailbox.follow(JSON.parse(id),slot,target,body);
      if (!queued) return reply(400,{error:'Invalid acknowledgement'});
      observer.viewer=target;
      if (body.received!==undefined) return reply(200,queued);
    }
    // Only a client with a local input cache can consume a compact live row.
    if (body.local_inputs===1 && body.mailbox===1) observer.inputs??=new Map();
    // Continue receiving the remainder of a turn after switching tabs.
    observer.following.delete(id);
    observer.following.add(id);
    if (observer.following.size>MAX_SESSIONS) observer.following.delete(observer.following.values().next().value);
    // A resume capability lives only on this connection and is bound to
    // this account, owner login and room incarnation. No transcript is kept.
    if (body.after!==undefined) {
      if (!Number.isSafeInteger(body.after) || body.after < -1)
        return reply(400,{error:'Invalid resume position'});
      const host=observers.get(key(accountId,body.owner_slot,row.login_session_id));
      if (!host?.forward || !isCurrent(host.principal)) return reply(409,{error:'Owner unavailable'});
      // The authenticated directory determines the installation; never
      // accept a client-selected receiver or a first-open cursor as proof.
      const recipient=principal.peerSource?principal.peerSenders.get(slot):device.get(accountId,slot);
      if (!recipient?.device_id) return reply(409,{error:'Viewer unavailable'});
      const viewer=createHash('sha256').update(JSON.stringify([accountId,slot,recipient.device_id])).digest('hex');
      const ticket=randomUUID();
      observer.resumes.delete(id);
      observer.resumes.set(id,{ticket,after:body.after,expires:now()+30000});
      if (observer.resumes.size>MAX_SESSIONS) observer.resumes.delete(observer.resumes.keys().next().value);
      host.forward({type:'room.resume',session_id:body.session_id,session_epoch:body.session_epoch,
        owner_login:row.login_session_id,ticket,viewer,after:body.after});
      return reply(200,{ok:true});
    }
    return reply(200,{ok:true,busy:!!row.busy,turnId:row.turn_id,
      ...((queued?.receipts?.length || queued?.historyDone)?{mail:queued}:{}),
      ...(pendingControls.get(id)||{permissions:[],questions:[],questionMessages:[]})});
  }
  // A replay cannot publish controls, change busy state, allocate command
  // receipts or broadcast to a different viewer. Consume exactly one page.
  function deliverPage(principal,body) {
    const {accountId,slot,loginSessionId}=principal;
    const row=liveRoom.get(accountId,slot,body.session_id);
    const {ticket,after,through,more}=body.resume||{};
    if (!row || row.login_session_id!==loginSessionId ||
        (row.receipt_epoch||row.invoke_epoch)!==body.session_epoch ||
        typeof ticket!=='string' || !Number.isSafeInteger(through) || through<0 ||
        typeof more!=='boolean' || (more && through<=after) ||
        !Array.isArray(body.deleted) || body.deleted.length>20 || body.deleted.some(id=>!validId(id)))
      return reply(400,{error:'Invalid resume page'});
    const id=liveKey(accountId,slot,body.session_id,row);
    for (const viewer of observers.values()) {
      const pending=viewer.resumes.get(id);
      if (!pending || pending.ticket!==ticket || pending.after!==after ||
          pending.expires<=now() || !viewer.following.has(id) || !isCurrent(viewer.principal)) continue;
      viewer.resumes.delete(id);
      viewer.forward({type:'room.live',owner_slot:slot,owner_login:loginSessionId,session_id:body.session_id,
        session_epoch:body.session_epoch,body:{ok:true,messages:body.messages,deleted:body.deleted,
          delivery:{after,through,more,replay:true}}});
      return reply(200,{ok:true});
    }
    return reply(409,{error:'Expired resume'});
  }
  // Match an authenticated command receipt, never a caption or the latest
  // turn. Keep only a bounded fingerprint on the submitting connection.
  const senderOf=db.prepare(`SELECT sender_slot,sender_login FROM maiim_session_receipts
    WHERE account_id=? AND envelope_id=?`);
  const inputDigest=(text,attachments)=>createHash('sha256')
    .update(JSON.stringify([text??'',attachments?.map(a=>a.attachment_id)??[]])).digest('hex');
  function trackInput(op,principal,body,result) {
    if (result.statusCode!==200 || result.body.duplicate) return;
    const {accountId,slot,loginSessionId}=principal;
    if (op==='session.submit' || op==='session.invoke') {
      const input=op==='session.submit'?body:body.operation;
      const inputs=observers.get(key(accountId,slot,loginSessionId))?.inputs;
      if (!inputs || (op==='session.invoke' && !['prompt','steer'].includes(input.action))) return;
      // Native steer uses the action epoch, but the visible room follows
      // the receipt epoch. Bind to the current authenticated directory row.
      const owner=liveRoom.get(accountId,body.to_slot,body.session_id);
      if (!owner || owner.login_session_id!==body.to_login_session_id) return;
      if (inputs.size>=128) inputs.delete(inputs.keys().next().value);
      inputs.set(result.body.id,{request:body.request_id,session:body.session_id,
        owner:body.to_slot,login:body.to_login_session_id,epoch:owner.receipt_epoch||owner.invoke_epoch,
        digest:inputDigest(input.text,input.attachments)});
    } else if (['session.commit','session.resolve'].includes(op) && result.body.state && body.result?.ok &&
               typeof body.result.user_message_id==='string') {
      const sender=senderOf.get(accountId,body.input_id);
      const entry=sender && observers.get(key(accountId,sender.sender_slot,sender.sender_login))?.inputs?.get(body.input_id);
      if (entry && entry.request===body.request_id && entry.owner===slot && entry.login===loginSessionId)
        entry.message=body.result.user_message_id;
    }
  }
  function forViewer(viewer,event) {
    if (!viewer.inputs?.size) return event;
    const inputRefs=[];
    const messages=event.body.messages.map((message,index)=>{
      if (message.role!=='user' || message.active===true || !Array.isArray(message.parts) ||
          !message.parts.every(p=>p && typeof p==='object')) return message;
      const entry=Array.from(viewer.inputs.values()).find(e=>e.message===message.id &&
        e.session===event.session_id && e.owner===event.owner_slot && e.login===event.owner_login &&
        e.epoch===event.session_epoch);
      if (!entry) return message;
      const text=message.parts.filter(p=>p.kind==='text');
      const files=message.parts.filter(p=>typeof p.attachment_id==='string');
      if (text.length>1 || inputDigest(text[0]?.text,files)!==entry.digest) return message;
      inputRefs.push({index,request:entry.request});
      const parts=message.parts.map(part=>{
        const copy={...part};
        if (copy.kind==='text') delete copy.text;
        delete copy.attachment_id;
        return copy;
      });
      return {...message,parts};
    });
    return inputRefs.length?{...event,body:{...event.body,messages,inputRefs}}:event;
  }
  function forwardLive(principal,body,changed,targets) {
    const {accountId,slot,loginSessionId}=principal;
    const row=liveRoom.get(accountId,slot,body.session_id);
    const id=liveKey(accountId,slot,body.session_id,row);
    const controls={permissions:body.permissions||[],questions:body.questions||[],
      questionMessages:body.questions?.length?body.questionMessages||[]:[]};
    pendingControls.delete(id);
    if (controls.permissions.length || controls.questions.length) {
      pendingControls.set(id,controls);
      if (pendingControls.size>1024) pendingControls.delete(pendingControls.keys().next().value);
    }
    const event={type:'room.live',owner_slot:slot,owner_login:loginSessionId,session_id:body.session_id,
      session_epoch:row.receipt_epoch||row.invoke_epoch,body:{ok:true,busy:!!row.busy,turnId:row.turn_id,
        ...controls,questionMessages:body.questionMessages||[],messages:changed,deleted:body.removed_ids||[]}};
    // Forward the application event for the current live room. Room state,
    // recipient filtering and delivery cursors remain owned by the relay.
    const header=body.conversation;
    if (header && header.turnId===(row.turn_id||''))
      event.body.conversation={...header,state:row.busy?'running':'idle'};
    // Idle can also mean reconnect or detach. Only explicit owner facts
    // carry a terminal outcome. Never forward an arbitrary status body.
    if (body.outcome) event.body.outcome=body.outcome;
    const version=body.delivery;
    if (Number.isSafeInteger(version?.after) && version.after>=0 &&
        Number.isSafeInteger(version.through) && version.through>version.after)
      event.body.delivery={after:version.after,through:version.through};
    for (const viewer of observers.values()) {
      if (viewer.principal.accountId!==accountId || viewer.principal.slot===slot || !isCurrent(viewer.principal)) continue;
      const target=targets.get(viewer.principal.slot);
      if (!viewer.following.has(id)) {
        // Deliver committed display rows only. Approval prompts and live
        // progress still require an explicit follow for this room.
        if (target && device.get(accountId,viewer.principal.slot)?.all_room_viewer===target.viewer)
          viewer.forward(forViewer(viewer,{...event,body:{ok:true,messages:changed.filter(m=>m.active!==true && ['user','assistant'].includes(m.role)),
            deleted:event.body.deleted,receipts:target.receipts,finalReply:target.finalReply,...(event.body.delivery?{delivery:event.body.delivery}:{})}}));
        continue;
      }
      if (target && target.viewer===viewer.viewer)
        viewer.forward(forViewer(viewer,{...event,body:{...event.body,receipts:target.receipts,finalReply:target.finalReply}}));
      else viewer.forward(event);
    }
  }

  const publishMessages = db.transaction((principal, sessionId, messages, permissions, questions, runtime, live) => {
    const previousRuntime = db.prepare(`SELECT busy,turn_id,receipt_epoch FROM sync_sessions
      WHERE account_id=? AND slot=? AND session_id=?`).get(principal.accountId, principal.slot, sessionId);
    const nextRuntime = {
      busy: runtime.busy === undefined ? previousRuntime.busy === 1 : runtime.busy,
      turnId: runtime.turnId === undefined ? previousRuntime.turn_id : runtime.turnId
    };
    const runtimeChanged = previousRuntime.busy !== (nextRuntime.busy ? 1 : 0) ||
      previousRuntime.turn_id !== nextRuntime.turnId;
    if (runtimeChanged) db.prepare(`UPDATE sync_sessions SET busy=?,turn_id=?
      WHERE account_id=? AND slot=? AND session_id=?`).run(nextRuntime.busy ? 1 : 0,
      nextRuntime.turnId, principal.accountId, principal.slot, sessionId);
    const upsert = db.prepare(`INSERT INTO sync_room_messages(account_id,owner_slot,session_id,
      message_id,payload,payload_hash,updated_at) VALUES(?,?,?,?,?,?,?)
      ON CONFLICT(account_id,owner_slot,session_id,message_id) DO UPDATE SET
      payload=excluded.payload,payload_hash=excluded.payload_hash,updated_at=excluded.updated_at`);
    const existing = db.prepare(`SELECT payload,payload_hash FROM sync_room_messages WHERE account_id=?
      AND owner_slot=? AND session_id=? AND message_id=?`);
    const members = live ? [] : db.prepare(`SELECT slot,login_session_id FROM sync_devices WHERE account_id=?
      AND last_seen>?`).all(principal.accountId, now() - ONLINE_TIMEOUT_MS)
      .filter(member => member.slot !== principal.slot && !(previousRuntime.receipt_epoch &&
        observers.has(key(principal.accountId,member.slot,member.login_session_id))));
    const inboxCount = db.prepare(`SELECT COUNT(*) AS count FROM sync_envelopes WHERE account_id=?
      AND to_slot=? AND to_login_session_id=? AND acked_at IS NULL AND publication NOT IN (2,3)`);
    const deliver = db.prepare(`INSERT INTO sync_envelopes(account_id,to_slot,to_login_session_id,
      from_slot,from_login_session_id,client_message_id,session_id,kind,payload,created_at,
      expires_at,publication) VALUES(?,?,?,?,?,?,?,?,?,?,?,1)`);
    // Persist only the exact IDs required to fence approval/answer requests.
    const encodedPermissions = JSON.stringify(live ? permissions.map(p=>({id:p?.id,
      allowForSession:p?.allowForSession===true,rememberOnApproval:p?.rememberOnApproval===true})) : permissions);
    const encodedQuestions = JSON.stringify(live ? questions.map(q=>({id:q?.id})) : questions);
    const questionMessages = live ? [] : runtime.questionMessages || [];
    const encodedQuestionMessages = JSON.stringify(questionMessages);
    const previousState = db.prepare(`SELECT permissions,questions,question_messages FROM sync_room_state
      WHERE account_id=? AND owner_slot=? AND session_id=?`).get(
      principal.accountId, principal.slot, sessionId);
    const stateChanged = runtimeChanged || previousState?.permissions !== encodedPermissions ||
      previousState?.questions !== encodedQuestions ||
      previousState?.question_messages !== encodedQuestionMessages;
    if (stateChanged) db.prepare(`INSERT INTO sync_room_state(account_id,owner_slot,session_id,
      permissions,questions,question_messages,updated_at) VALUES(?,?,?,?,?,?,?)
      ON CONFLICT(account_id,owner_slot,session_id) DO UPDATE SET
      permissions=excluded.permissions,questions=excluded.questions,
      question_messages=excluded.question_messages,updated_at=excluded.updated_at`).run(principal.accountId, principal.slot,
      sessionId, encodedPermissions, encodedQuestions, encodedQuestionMessages, now());
    const changed = [];
    for (const message of messages) {
      const previous = (live?imageGrant:existing).get(principal.accountId, principal.slot,
        sessionId, message.id);
      const byId = new Map(previous ? JSON.parse(previous.payload).parts.map(part => [part.id,part]) : []);
      let merged = { ...message,parts:message.parts.map(part =>
        mergeRemoteImage(byId.get(part.id),part,principal,sessionId,message.id,now())) };
      if (previous && message.role === 'user') {
        const retained = JSON.parse(previous.payload).parts.filter(part =>
          typeof part?.attachment_id === 'string');
        if (retained.length) {
          const byId = new Map(retained.map(part => [part.id,part]));
          const parts = merged.parts.map(part => byId.has(part.id)
            ? { ...part,attachment_id:byId.get(part.id).attachment_id,
              name:byId.get(part.id).name || part.name }
            : part);
          const ids = new Set(parts.map(part => part.id));
          parts.push(...retained.filter(part => !ids.has(part.id)));
          merged = { ...message,parts };
        }
      }
      if (live) {
        changed.push(merged);
        // Attachment authorization only needs the image lease. Never write
        // surrounding text, tool results or a serialized conversation.
        const leases=merged.parts.filter(part=>part?.remoteImage).map(part=>({
          id:part.id,kind:'image',remotePartId:part.id,remoteImage:part.remoteImage}));
        if (leases.length) saveGrant.run(principal.accountId,principal.slot,sessionId,message.id,
          JSON.stringify({parts:leases}));
        continue;
      }
      const serialized = JSON.stringify(merged);
      if (Buffer.byteLength(serialized) > MAX_ROOM_MESSAGE_BYTES) {
        const error = new Error('Room message is too large');
        error.code = 'ROOM_MESSAGE_TOO_LARGE';
        throw error;
      }
      const hash = createHash('sha256').update(serialized).digest('hex');
      if (previous?.payload_hash === hash) continue;
      upsert.run(principal.accountId, principal.slot, sessionId, message.id,
        serialized, hash, now());
      changed.push(merged);
    }
    // Only an explicitly bound owner can remove a projection. Do not infer
    // deletion from omissions in a partial publication or backfill.
    forwarding?.published(principal,sessionId,changed);
    const removed = runtime.removed_ids || [];
    for (const id of removed) deleteGrant.run(principal.accountId,principal.slot,sessionId,id);
    if (live) {
      // Reserve offline deliveries in the very same transaction as the
      // publication, before acknowledging the host or emitting live events.
      const row=liveRoom.get(principal.accountId,principal.slot,sessionId);
      const route=JSON.parse(liveKey(principal.accountId,principal.slot,sessionId,row));
      const targets=mailbox.publish(route,changed,removed,runtime.delivery,runtime.outcome);
      return {changed,members,stateChanged,targets};
    }
    for (const id of removed)
      db.prepare(`DELETE FROM sync_room_messages WHERE account_id=? AND owner_slot=? AND session_id=? AND message_id=?`)
        .run(principal.accountId,principal.slot,sessionId,id);
    const revision = history.record(principal.accountId,principal.slot,sessionId,
      previousRuntime.receipt_epoch,changed.map(row=>row.id).concat(removed),stateChanged);
    if (!members.length) return {changed,members,stateChanged,revision};
    const updates = changed.map(message => [message]);
    if (!updates.length && stateChanged) updates.push([]);
    for (const update of updates) {
      const bytes = Buffer.from(JSON.stringify({ ok: true, messages: update,
        permissions, questions, questionMessages, busy: nextRuntime.busy, turnId: nextRuntime.turnId }));
      const transferID = randomUUID().replaceAll('-', '');
      const digest = createHash('sha256').update(bytes).digest('hex');
      const chunks = Math.ceil(bytes.length / (24 * 1024));
      for (const member of members) {
        if (inboxCount.get(principal.accountId, member.slot,
          member.login_session_id).count + chunks > MAX_PENDING) continue;
        for (let index = 0; index < chunks; index++) {
          const chunk = bytes.subarray(index * 24 * 1024, (index + 1) * 24 * 1024);
          deliver.run(principal.accountId, member.slot, member.login_session_id,
            principal.slot, principal.loginSessionId, randomUUID().replaceAll('-', ''),
            sessionId, 'event', JSON.stringify({ transfer_id: transferID,
              chunk_index: index, chunk_count: chunks, sha256: digest,
              data_base64: chunk.toString('base64') }), now(), now() + ENVELOPE_LIFETIME_MS);
        }
      }
    }
    return { changed, members, stateChanged, revision };
  });

  async function poll(principal, waitMs) {
    if (!isCurrent(principal)) return reply(409, { error: 'Device login was replaced' });
    let messages = readPending(principal);
    if (messages.length || !waitMs) return reply(200, { messages });
    await new Promise(resolve => {
      const target = key(principal.accountId, principal.slot, principal.loginSessionId);
      const callbacks = waiters.get(target) || new Set();
      waiters.set(target, callbacks);
      const timer = setTimeout(() => {
        callbacks.delete(done);
        if (!callbacks.size) waiters.delete(target);
        resolve();
      }, waitMs);
      function done() { clearTimeout(timer); resolve(); }
      callbacks.add(done);
    });
    if (!isCurrent(principal)) return reply(409, { error: 'Device login was replaced' });
    messages = readPending(principal);
    return reply(200, { messages });
  }

  async function handle(request) {
    const prefix='/v1/session-sync/im/';
    if (request.method==='POST' && request.path.startsWith(prefix)) {
      const op=request.path.slice(prefix.length).split('?',1)[0];
      return logs.observe(logs.chat(op,request.body),event=>dispatch(request,event),chat?.diagnostic);
    }
    return dispatch(request);
  }
  async function dispatch({ method, path, body = {}, headers = {} },event) {
    if (method==='POST' && path.startsWith('/v1/auth/studio/maiim/')) {
      if (!workstation) return reply(404,{error:'Not found'});
      return workstation.handle(path.slice('/v1/auth/studio/maiim/'.length),body,headers);
    }
    const principal = await authorize(headers);
    if (!principal) return reply(401, { error: 'Authentication required' });
    if (!validId(principal.accountId, 64) || !DEVICE_SLOTS.has(principal.slot) ||
        !validId(principal.loginSessionId))
      return reply(403, { error: 'An updated device login is required' });
    const url = new URL(path, 'http://localhost');
    cleanup();
    if (url.pathname.startsWith('/v1/session-sync/im/') && trialAccounts && !trialAccounts.has(principal.accountId))
      return reply(404,{error:'IM lane unavailable'});
    if (method==='POST' && url.pathname.startsWith('/v1/session-sync/im/relay/')) {
      if (!forwarding || principal.peerSource) return reply(404,{error:'Session relay unavailable'});
      return forwarding.handle(url.pathname.slice('/v1/session-sync/im/relay/'.length),body,principal,headers);
    }
    if (method === 'POST' && url.pathname.startsWith('/v1/session-sync/im/')) {
      if (!ordinary) return reply(404,{error:'IM lane unavailable'});
      return ordinary(url.pathname.slice('/v1/session-sync/im/'.length),body,principal,headers,event);
    }
    if (method === 'POST' && url.pathname === '/v1/session-sync/authorize-attachment') {
      if (!['create','read','cleanup-room'].includes(body.operation) || !DEVICE_SLOTS.has(body.owner_slot) ||
          !validId(body.owner_login_session_id) || !validId(body.session_id) ||
          (body.operation !== 'cleanup-room' && (!validId(body.message_id) || !validId(body.part_id))))
        return reply(400,{ error:'Invalid image binding' });
      if (body.operation !== 'read' && (principal.slot !== body.owner_slot ||
          principal.loginSessionId !== body.owner_login_session_id || !isCurrent(principal)))
        return reply(403,{ error:'Only the current owner can publish the image' });
      if (body.operation === 'cleanup-room') {
        // A pending part must not lose its deduplication receipt merely because
        // a caller invokes attachment cleanup while the room still exists.
        const active = db.prepare(`SELECT 1 FROM sync_sessions WHERE account_id=? AND slot=? AND session_id=?`)
          .get(principal.accountId,body.owner_slot,body.session_id);
        const messages = db.prepare(`SELECT 1 FROM sync_room_messages WHERE account_id=? AND owner_slot=? AND session_id=? LIMIT 1`)
          .get(principal.accountId,body.owner_slot,body.session_id);
        return active || messages ? reply(409,{error:'Session room is still available'}) : reply(200,{ok:true});
      }
      if (body.operation === 'create' && !currentSession.get(principal.accountId,
          body.owner_slot,body.owner_login_session_id,body.session_id))
        return reply(404,{ error:'Session image not found' });
      const row = imageGrant.get(principal.accountId,body.owner_slot,body.session_id,body.message_id) ||
        db.prepare(`SELECT payload FROM sync_room_messages WHERE account_id=?
        AND owner_slot=? AND session_id=? AND message_id=?`).get(principal.accountId,
          body.owner_slot,body.session_id,body.message_id);
      const part = row ? JSON.parse(row.payload).parts.find(item => item.id === body.part_id) : null;
      const image = part?.remoteImage;
      if (part?.kind !== 'image' || image?.retention !== 'temporary')
        return reply(404,{ error:'Session image not found' });
      if (body.operation === 'create' && (image.generation ?? 0) > 0) {
        const capability = Object.entries(headers || {}).find(([name]) => name.toLowerCase() === 'x-maichat-image-generation')?.[1];
        // A legacy connector collapses a typed grant to bool. Refuse a renewed
        // generation unless the fixed loopback adapter preserves that grant.
        if (capability !== '1') return reply(409,{error:'Image generation connector is unsupported',errorCode:'image_generation_unsupported'});
      }
      if (body.operation === 'create') return image.state === 'pending' &&
          (image.owner_login_session_id === undefined || image.owner_login_session_id === principal.loginSessionId) ?
        reply(200,{ok:true,generation:image.generation ?? 0}) : reply(409,{error:'Image publication already settled'});
      if (image.attachment_id !== body.attachment_id || image.expires_at !== body.expires_at ||
          image.owner_login_session_id !== body.owner_login_session_id)
        return reply(404,{error:'Session image not found'});
      if (image.expires_at <= now()) return reply(410,{error:'Image expired',error_code:'image_expired'});
      return image.state === 'ready' ? reply(200,{ok:true}) : reply(404,{error:'Session image not found'});
    }
    if (method === 'POST' && url.pathname === '/v1/session-sync/friend-session')
      return reply(404, {error:'Friend sessions are disabled'});
    if (method==='POST' && url.pathname==='/v1/session-sync/room.sync') {
      if (!isCurrent(principal)) return reply(409,{error:'Device login was replaced'});
      return history.read(principal,body);
    }
    if (method==='POST' && url.pathname==='/v1/session-sync/heartbeat') {
      const row = device.get(principal.accountId,principal.slot);
      if (row?.login_session_id!==principal.loginSessionId || row.device_id!==body.device_id)
        return reply(409,{error:'Device login was replaced'});
      db.prepare('UPDATE sync_devices SET last_seen=? WHERE account_id=? AND slot=?')
        .run(now(),principal.accountId,principal.slot);
      if (row.last_seen<=now()-ONLINE_TIMEOUT_MS) publishCatalog(principal.accountId);
      return reply(200,{online:true,login_session_id:principal.loginSessionId});
    }
    if (method === 'POST' && url.pathname === '/v1/session-sync/presence') {
      if (!validId(body.device_id, 64) || !validTitle(body.name) ||
          !body.name || !Array.isArray(body.sessions) ||
          body.sessions.length > MAX_SESSIONS ||
          body.sessions.some(session => !validId(session?.id) ||
            session.id === SESSION_LIFECYCLE_ID ||
            !validTitle(session?.title) || !Number.isSafeInteger(session?.updated_at) ||
            session.updated_at < 0 ||
            (session.busy !== undefined && typeof session.busy !== 'boolean') ||
            (session.turnId !== undefined && session.turnId !== '' && !validId(session.turnId))))
        return reply(400, { error: 'Invalid device presence' });
      if (new Set(body.sessions.map(session => session.id)).size !== body.sessions.length)
        return reply(400, { error: 'Duplicate Session ID' });
      const previousLogin = updatePresence(principal, body);
      if (previousLogin && previousLogin !== principal.loginSessionId)
        wake(principal.accountId, principal.slot, previousLogin);
      publishCatalog(principal.accountId);
      return reply(200, { online: true, login_session_id: principal.loginSessionId,
        ...(body.maiim_version === 1 ? {maiim_version:1} : {}),
        ...(wantsInbox(principal,body)?{maiim_all_rooms:1}:{}),
        ...(body.maiim_actions===1 && body.maiim_version===1 ? {maiim_actions:1}:{}) });
    }
    if (method === 'GET' && url.pathname === '/v1/session-sync/sessions') {
      const pending=mailbox.pendingRooms(principal);
      const devices = db.prepare(`SELECT slot AS device_slot,name AS device_name,
        device_id,login_session_id,last_seen,invoke_epoch FROM sync_devices WHERE account_id=?
        ORDER BY slot`).all(principal.accountId);
      const rows = db.prepare(`SELECT sessions.session_id AS id,sessions.title,
        sessions.updated_at,sessions.busy,sessions.turn_id AS turnId, sessions.receipt_epoch,sessions.input_parts,sessions.controls,sessions.invoke_epoch,
        (SELECT MAX(c.seq) FROM maiim_room_changes c WHERE c.account_id=sessions.account_id
          AND c.owner_slot=sessions.slot AND c.session_id=sessions.session_id
          AND c.epoch=sessions.receipt_epoch) AS change_seq,
        EXISTS(SELECT 1 FROM sync_room_state r WHERE r.account_id=sessions.account_id
          AND r.owner_slot=sessions.slot AND r.session_id=sessions.session_id
          AND (r.permissions<>'[]' OR r.questions<>'[]')) AS attention,
        sessions.slot AS device_slot,devices.name AS device_name,
        devices.device_id,devices.login_session_id,devices.last_seen
        FROM sync_sessions AS sessions JOIN sync_devices AS devices
        ON devices.account_id=sessions.account_id AND devices.slot=sessions.slot
        WHERE sessions.account_id=? ORDER BY sessions.updated_at DESC`)
        .all(principal.accountId);
      return reply(200, {
        ...(workstation && body.studio_catalog===1 ? {studios:workstation.directory(principal.accountId)} : {}),
        sessions: rows.map(({ last_seen, receipt_epoch, input_parts, controls, change_seq, attention, invoke_epoch, ...row }) => ({ ...row,
        ...(invoke_epoch ? {invoke_epoch}:{}),
        ...(receipt_epoch || invoke_epoch ? {notification_route:mailbox.roomKey([
          principal.accountId,row.device_slot,row.login_session_id,row.id,receipt_epoch||invoke_epoch])} : {}),
        ...(pending([principal.accountId,row.device_slot,row.login_session_id,row.id,receipt_epoch||invoke_epoch])
          ? {pending_mail:true}:{}),
        ...(input_parts ? {maiim_parts:1} : {}),
        ...(controls ? {maiim_controls:1} : {}),
        ...(receipt_epoch ? {session_epoch:receipt_epoch, change_seq:String(change_seq || 0), attention:!!attention} : {}),
        busy: row.busy === 1, online: last_seen > now() - ONLINE_TIMEOUT_MS })),
      devices: devices.map(({ last_seen, invoke_epoch, ...row }) => ({ ...row,
        ...(invoke_epoch ? {invoke_epoch}:{}),
        online: last_seen > now() - ONLINE_TIMEOUT_MS })) });
    }
    if (method === 'GET' && url.pathname === '/v1/session-sync/history') {
      const slot = url.searchParams.get('owner_slot');
      const sessionId = url.searchParams.get('session_id');
      const before = url.searchParams.get('before') || '';
      const limit = Number(url.searchParams.get('limit') || 10);
      if (!DEVICE_SLOTS.has(slot) || !validId(sessionId) ||
          (before && !validId(before)) || !Number.isSafeInteger(limit) ||
          limit < 1 || limit > 20)
        return reply(400, { error: 'Invalid history page' });
      const owner = db.prepare(`SELECT busy,turn_id FROM sync_sessions WHERE account_id=? AND slot=?
        AND session_id=?`).get(principal.accountId, slot, sessionId);
      if (!owner) return reply(404, { error: 'Session is unavailable' });
      const rows = db.prepare(`SELECT payload FROM sync_room_messages WHERE account_id=?
        AND owner_slot=? AND session_id=? AND message_id<?
        ORDER BY message_id DESC LIMIT ?`).all(principal.accountId, slot,
        sessionId, before || '\uffff', limit);
      const state = db.prepare(`SELECT permissions,questions,question_messages FROM sync_room_state WHERE
        account_id=? AND owner_slot=? AND session_id=?`).get(principal.accountId, slot, sessionId);
      return reply(200, { ok: true, busy: owner.busy === 1, turnId: owner.turn_id,
        messages: rows.map(row => JSON.parse(row.payload)),
        permissions: state ? JSON.parse(state.permissions) : [],
        questions: state ? JSON.parse(state.questions) : [],
        questionMessages: state ? JSON.parse(state.question_messages) : [] });
    }
    if (method==='POST' && url.pathname==='/v1/session-sync/room.follow') return follow(principal,body);
    const live=url.pathname==='/v1/session-sync/room.live';
    if (method === 'POST' && (live || url.pathname === '/v1/session-sync/publish')) {
      if (!isCurrent(principal)) return reply(409, { error: 'Device login was replaced' });
      if (!validId(body.session_id) || !Array.isArray(body.messages) ||
          body.messages.length > 20 ||
          (body.permissions !== undefined && !Array.isArray(body.permissions)) ||
          (body.questions !== undefined && !Array.isArray(body.questions)) ||
          !validQuestionMessages(body.questionMessages) ||
          (body.busy !== undefined && typeof body.busy !== 'boolean') ||
          (body.turnId !== undefined && body.turnId !== '' && !validId(body.turnId)) ||
          Buffer.byteLength(JSON.stringify(body.permissions || [])) > 16 * 1024 ||
          Buffer.byteLength(JSON.stringify(body.questions || [])) > 16 * 1024 ||
          body.messages.some(message => !message || typeof message !== 'object' ||
            Array.isArray(message) || !validId(message.id) ||
            !['user', 'assistant', 'system'].includes(message.role) ||
            !Array.isArray(message.parts) ||
            message.parts.some(part => !validRemoteImage(part,principal.slot,body.session_id)) ||
            Buffer.byteLength(JSON.stringify(message)) > MAX_ROOM_MESSAGE_BYTES) ||
          new Set(body.messages.map(message => message.id)).size !== body.messages.length ||
          !matchesConversation(body, validId))
        return reply(400, { error: 'Invalid room messages' });
      if (!currentSession.get(principal.accountId, principal.slot,
        principal.loginSessionId, body.session_id))
        return reply(404, { error: 'Session is unavailable' });
      if (live && body.resume!==undefined) return deliverPage(principal,body);
      if (body.removed_ids !== undefined) {
        const ids = body.removed_ids;
        if (!Array.isArray(ids) || !ids.length || ids.length>20 || new Set(ids).size!==ids.length ||
            ids.some(id=>!validId(id) || body.messages.some(m=>m.id===id)) || !validId(body.session_epoch) ||
            !db.prepare(`SELECT 1 FROM sync_sessions WHERE account_id=? AND slot=? AND login_session_id=?
              AND session_id=? AND receipt_epoch=?`).get(principal.accountId,principal.slot,
              principal.loginSessionId,body.session_id,body.session_epoch))
          return reply(400,{error:'Invalid removal'});
      }
      let changed, members, stateChanged, revision, targets;
      try {
        ({ changed, members, stateChanged, revision, targets } = publishMessages(principal,
          body.session_id, body.messages, body.permissions || [], body.questions || [], body,live));
      } catch (error) {
        if (error.code === 'IMAGE_PUBLICATION_CONFLICT')
          return reply(409,{ error:'Image publication identity changed' });
        if (error.code === 'ROOM_MESSAGE_TOO_LARGE')
          return reply(413, { error:'Room message is too large' });
        throw error;
      }
      if (live) forwardLive(principal,body,changed,targets);
      if (live && stateChanged) onRoomChange?.(principal);
      for (const member of members)
        if (changed.length || stateChanged)
          wake(principal.accountId, member.slot, member.login_session_id);
      if (revision) publishCatalog(principal.accountId,{slot:principal.slot,session:body.session_id,revision,stateChanged});
      else if (stateChanged) publishCatalog(principal.accountId);
      return reply(200, { published: changed.length });
    }
    if (method === 'POST' && url.pathname === '/v1/session-sync/room-delete') {
      if (!isCurrent(principal)) return reply(409, { error: 'Device login was replaced' });
      if (!validId(body.session_id)) return reply(400, { error: 'Invalid Session ID' });
      const removed = db.transaction(() => {
        const prior=liveRoom.get(principal.accountId,principal.slot,body.session_id);
        if (prior) mailbox.revoke(JSON.parse(liveKey(principal.accountId,principal.slot,body.session_id,prior)));
        maiim.revoke(principal.accountId,principal.slot,body.session_id);
        db.prepare(`UPDATE sync_sessions SET receipt_epoch=NULL,invoke_epoch=NULL WHERE account_id=? AND slot=?
          AND session_id=?`).run(principal.accountId,principal.slot,body.session_id);
        db.prepare(`DELETE FROM maiim_image_grants WHERE account_id=? AND owner_slot=? AND session_id=?`)
          .run(principal.accountId,principal.slot,body.session_id);
        const messages = db.prepare(`DELETE FROM sync_room_messages WHERE account_id=?
          AND owner_slot=? AND session_id=?`).run(principal.accountId, principal.slot,
          body.session_id).changes;
        db.prepare(`DELETE FROM sync_room_state WHERE account_id=? AND owner_slot=?
          AND session_id=?`).run(principal.accountId, principal.slot, body.session_id);
        db.prepare(`DELETE FROM sync_envelopes WHERE account_id=? AND from_slot=?
          AND session_id=?`).run(principal.accountId, principal.slot, body.session_id);
        return messages;
      })();
      publishCatalog(principal.accountId);
      return reply(200, { removed });
    }
    if (method === 'GET' && url.pathname === '/v1/session-sync/poll') {
      const waitMs = Number(url.searchParams.get('wait_ms') || 0);
      if (!Number.isSafeInteger(waitMs) || waitMs < 0 || waitMs > 20_000)
        return reply(400, { error: 'Invalid wait time' });
      // A replicated transaction must not hold up other accounts while a
      // legacy HTTP client waits. WebSocket wake-ups remain immediate.
      return poll(principal, shortPoll ? 0 : waitMs);
    }
    if (method === 'POST' && ['/v1/session-sync/session.invoke','/v1/session-sync/session.resolve',
        '/v1/session-sync/session.lookup','/v1/session-sync/session.submit','/v1/session-sync/session.control','/v1/session-sync/session.commit',
        '/v1/session-sync/session.query'].includes(url.pathname)) {
      if (!isCurrent(principal)) return reply(409, { error:'Device login was replaced' });
      const operation=url.pathname.split('/').pop();
      const result=forwarding && ['session.commit','session.resolve'].includes(operation)
        ? commitWithRelay.immediate(operation,principal,body) : maiim.handle(operation,principal,body);
      trackInput(operation,principal,body,result);
      return result;
    }
    if (method === 'POST' && url.pathname === '/v1/session-sync/send') {
      if (!isCurrent(principal)) return reply(409, { error: 'Device login was replaced' });
      if (!DEVICE_SLOTS.has(body.to_slot) || !validId(body.to_login_session_id) ||
          !validId(body.client_message_id, 96) || !validId(body.session_id) ||
          !['command', 'event'].includes(body.kind) ||
          !body.payload || typeof body.payload !== 'object' || Array.isArray(body.payload))
        return reply(400, { error: 'Invalid device message' });
      const payload = JSON.stringify(body.payload);
      if (Buffer.byteLength(payload) > MAX_PAYLOAD_BYTES)
        return reply(413, { error: 'Device message is too large' });
      const payloadHash = createHash('sha256').update(payload).digest('hex');
      const previous = db.prepare(`SELECT envelope_id,payload_hash,kind,session_id,to_slot,
        to_login_session_id FROM sync_message_receipts WHERE account_id=? AND from_slot=?
        AND from_login_session_id=? AND client_message_id=?`).get(principal.accountId,
        principal.slot, principal.loginSessionId, body.client_message_id);
      if (previous) {
        if (previous.payload_hash !== payloadHash || previous.kind !== body.kind ||
            previous.session_id !== body.session_id || previous.to_slot !== body.to_slot ||
            previous.to_login_session_id !== body.to_login_session_id)
          return reply(409, { error: 'Message ID was reused for different content' });
        return reply(200, { id: previous.envelope_id, duplicate: true });
      }
      const recipient = device.get(principal.accountId, body.to_slot);
      if (!recipient || recipient.login_session_id !== body.to_login_session_id ||
          recipient.last_seen <= now() - ONLINE_TIMEOUT_MS)
        return reply(409, { error: 'Target device is offline or was replaced' });
      // A negotiated operation is never reissued as a legacy command.
      // Keep old peers interoperable until both ends advertise the adapter.
      if (body.kind==='command' && recipient.invoke_epoch &&
          device.get(principal.accountId,principal.slot)?.invoke_epoch &&
          (body.payload.action!=='prompt' || body.session_id.startsWith('hcx_')))
        return reply(409,{error:'Use MaiIM for this operation',errorCode:'INVOCATION_REQUIRED'});
      if (body.session_id === SESSION_LIFECYCLE_ID) {
        if (body.kind === 'command') {
          if (body.payload.action === 'session_create') {
            const workspace = body.payload.workspace_path;
            if (workspace !== undefined && !validWorkspacePath(workspace))
              return reply(400, { error: 'Invalid workspace path' });
          } else if (body.payload.action === 'session_delete' ||
              body.payload.action === 'session_set_workspace') {
            if (!validId(body.payload.target_session_id))
              return reply(400, { error: 'Invalid target Session ID' });
            if (body.payload.action === 'session_set_workspace' &&
                !validWorkspacePath(body.payload.workspace_path))
              return reply(400, { error: 'Invalid workspace path' });
            if (!currentSession.get(principal.accountId, body.to_slot,
              body.to_login_session_id, body.payload.target_session_id))
              return reply(404, { error: 'Session is unavailable' });
          } else return reply(400, { error: 'Invalid Session lifecycle command' });
        } else {
          const result = body.payload.result;
          if (body.payload.type !== 'command_result' ||
              !validId(body.payload.command_id, 96) ||
              !result || typeof result !== 'object' || Array.isArray(result) ||
              typeof result.ok !== 'boolean' ||
              (result.ok && !validId(result.session_id)) ||
              (!result.ok && (!validTitle(result.error) || !result.error)) ||
              (result.session_id !== undefined && !validId(result.session_id)) ||
              (result.error !== undefined && !validTitle(result.error)))
            return reply(400, { error: 'Invalid Session lifecycle result' });
          const command = db.prepare(`SELECT 1 FROM sync_message_receipts
            WHERE account_id=? AND from_slot=? AND from_login_session_id=?
              AND client_message_id=? AND to_slot=? AND to_login_session_id=?
              AND session_id=? AND kind='command'`).get(principal.accountId,
            body.to_slot, body.to_login_session_id, body.payload.command_id,
            principal.slot, principal.loginSessionId, SESSION_LIFECYCLE_ID);
          if (!command) return reply(404, { error: 'Session command is unavailable' });
        }
      } else {
        if (body.kind === 'command' &&
            ['session_create', 'session_delete', 'session_set_workspace']
              .includes(body.payload.action))
          return reply(400, { error: 'Invalid Session lifecycle command' });
        const ownerSlot = body.kind === 'command'
          ? body.to_slot : principal.slot;
        const ownerLogin = body.kind === 'command'
          ? body.to_login_session_id : principal.loginSessionId;
        const destination = currentSession.get(principal.accountId, ownerSlot, ownerLogin, body.session_id);
        if (!destination) return reply(404, { error: 'Session is unavailable' });
        // Once a native owner advertises controls, an older sender cannot
        // bypass target validation or create a second execution via send.
        if (destination.controls && body.kind==='command' &&
            ['stop','permission','answer'].includes(body.payload.action))
          return reply(409,{error:'Update the viewer to control this Session',errorCode:'CONTROL_REQUIRED'});
        if (body.kind === 'command' && body.payload.action === 'steer' &&
            (!validId(body.payload.turnId) || !validId(body.payload.requestId, 96) ||
             typeof body.payload.text !== 'string' || Buffer.byteLength(body.payload.text) > 16 * 1024 ||
             (!body.payload.text.trim() && !body.payload.attachments?.length)))
          return reply(400, { error: 'Invalid current-task supplement' });
        if (body.kind === 'command' && ['prompt', 'steer'].includes(body.payload.action) &&
            body.payload.attachments !== undefined) {
          const attachments = body.payload.attachments;
          if (!Array.isArray(attachments) || attachments.length > 10 ||
              attachments.some(item => !item || typeof item !== 'object' ||
                !/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(
                  item.attachment_id || '')))
            return reply(400, { error:'Invalid Session attachments' });
        }
      }
      const count = db.prepare(`SELECT COUNT(*) AS count FROM sync_envelopes
        WHERE account_id=? AND to_slot=? AND to_login_session_id=? AND acked_at IS NULL AND publication NOT IN (2,3)`)
        .get(principal.accountId, body.to_slot, body.to_login_session_id).count;
      if (count >= MAX_PENDING) return reply(429, { error: 'Device inbox is full' });
      const id = insertMessage(principal, body, payload, payloadHash);
      wake(principal.accountId, body.to_slot, body.to_login_session_id);
      return reply(200, { id, duplicate: false });
    }
    if (method === 'POST' && url.pathname === '/v1/session-sync/ack') {
      if (!isCurrent(principal)) return reply(409, { error: 'Device login was replaced' });
      if (!Array.isArray(body.ids) || body.ids.length > 32 ||
          body.ids.some(id => !Number.isSafeInteger(id) || id <= 0))
        return reply(400, { error: 'Invalid acknowledgement' });
      // Only session.commit can settle a MaiIM input. A generic mailbox
      // ACK carries no proof that the owner accepted or rejected this prompt.
      const ack = db.prepare(`UPDATE sync_envelopes SET acked_at=? WHERE id=? AND kind NOT IN ('session.input','session.control','session.invoke','peer.checkout')
        AND account_id=? AND to_slot=? AND to_login_session_id=?`);
      let acknowledged = 0;
      for (const id of body.ids) acknowledged += ack.run(now(), id, principal.accountId,
        principal.slot, principal.loginSessionId).changes;
      if (acknowledged) wake(principal.accountId, principal.slot, principal.loginSessionId);
      return reply(200, { acknowledged: true });
    }
    return reply(404, { error: 'Not found' });
  }

  // The recipient's own mailbox allocates its ACK id. Reusing a remote
  // SQLite rowid could acknowledge an unrelated local message.
  function acceptPeerResult(target,source,row) {
    if (!isCurrent(target) || !['session.receipt','session.result'].includes(row.kind) ||
        !validId(row.client_message_id) || !validId(row.session_id) || typeof row.payload!=='string' ||
        !Number.isSafeInteger(row.expires_at) || row.expires_at<=now()) return false;
    if (Buffer.byteLength(row.payload)>MAX_ROOM_MESSAGE_BYTES*9 ||
        !validId(JSON.parse(row.payload)?.request_id,96)) return false;
    const saved=db.prepare(`INSERT INTO sync_envelopes(account_id,to_slot,to_login_session_id,
      from_slot,from_login_session_id,client_message_id,session_id,kind,payload,created_at,expires_at,publication)
      VALUES(?,?,?,?,?,?,?,?,?,?,?,2) ON CONFLICT(account_id,from_slot,from_login_session_id,client_message_id)
      DO NOTHING`).run(target.accountId,target.slot,target.loginSessionId,source.slot,source.loginSessionId,
        row.client_message_id,row.session_id,row.kind,row.payload,now(),Math.min(row.expires_at,now()+ENVELOPE_LIFETIME_MS));
    if (saved.changes) wake(target.accountId,target.slot,target.loginSessionId);
    return true;
  }
  return { observe, handle, cleanup, cleanupChatFiles, subscribe, markDisconnected, acceptPeerResult,
    studioStream:workstation && {
      identify:workstation.stream.identify,
      rosterChanged:workstation.stream.rosterChanged,
      connect:(socket,headers,principal,send,closed,observe)=>
        workstation.stream.connect(socket,headers,principal,send,workstation.handle,closed,observe)
    }
  };
}

module.exports = { createSessionSyncService, DEVICE_SLOTS, ONLINE_TIMEOUT_MS };
