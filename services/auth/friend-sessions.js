'use strict';

const { createHash, randomUUID } = require('node:crypto');

// Accepted friends can access each other’s published directories. This path
// binds each WebSocket command to a room and both current logins. Only its owner
// resolves the opaque room to a backend session and validates live controls.
function friendSessions({db, access, now, current, onlineMs, notify}) {
  const reply = (statusCode, body) => ({statusCode, body});
  const missing = () => reply(404, {error:'好友关系或会话已失效'});
  const expired = () => reply(409, {error:'会话或设备已变化，请刷新'});
  const receivers = new Map();
  const tickets = new Map();
  const deviceKey = p => JSON.stringify([p.accountId, p.slot, p.loginSessionId]);
  const sessionRows = db.prepare(`SELECT s.session_id,s.slot,s.login_session_id,s.title,s.updated_at,s.busy,s.turn_id,
    d.name,d.last_seen FROM sync_sessions s JOIN sync_devices d
    ON d.account_id=s.account_id AND d.slot=s.slot AND d.login_session_id=s.login_session_id
    WHERE s.account_id=? ORDER BY s.updated_at DESC`);
  const state = db.prepare(`SELECT permissions,questions FROM sync_room_state
    WHERE account_id=? AND owner_slot=? AND session_id=?`);
  const history = db.prepare(`SELECT message_id,payload FROM sync_room_messages WHERE account_id=?
    AND owner_slot=? AND session_id=? AND message_id<? ORDER BY message_id DESC LIMIT 9`);
  const digest = value => createHash('sha256').update(JSON.stringify(value)).digest('hex');
  function directory(account, friendship) {
    return sessionRows.all(account).map(row => {
      const device = {accountId:account,slot:row.slot,loginSessionId:row.login_session_id};
      const online = row.last_seen > now() - onlineMs;
      return {id:row.session_id, device, turn:row.turn_id, public:{
        room:digest([friendship, deviceKey(device), row.session_id]), title:row.title, device:row.name,
        slot:row.slot, updated_at:row.updated_at, busy:!!row.busy, online,
        writable:online && receivers.has(deviceKey(device))
      }};
    });
  }

  function presence(principal, enabled, controls) {
    const key = deviceKey(principal);
    if (enabled) receivers.set(key, controls);
    else receivers.delete(key);
  }

  function cleanup() {
    const timestamp = now();
    for (const [key,item] of tickets) if (item.until <= timestamp) tickets.delete(key);
  }

  // An accepted delete removes its own catalog entry before the receipt
  // arrives. Verify terminal receipts against the original owner login.
  // The WSS inbox carries a single-use reference. The command lives only
  // until the authenticated owner claims it. Never parse chat text as JSON.
  async function handle(principal, headers, body) {
    if (!access || !current(principal)) return expired();
    if (!body || typeof body !== 'object' || Array.isArray(body)) return missing();
    const {action, peer_im_id:peer} = body;
    if (!['catalog','history','send','claim','receipt','result'].includes(action) ||
        typeof peer !== 'string' || !peer || peer.length > 128)
      return reply(400, {error:'无效的好友会话请求'});
    let rights;
    try {
      rights = await access(headers, {peer_im_id:peer, action:'status'});
    } catch {
      return reply(503, {error:'暂时无法核实好友权限'});
    }
    if (!current(principal) || !rights || rights.account !== principal.accountId || !rights.peer ||
        rights.peer === principal.accountId) return missing();
    const friendship = rights.friendship;
    if (typeof friendship !== 'string' || !friendship) return missing();
    if (action === 'catalog')
      return reply(200, {sessions:directory(rights.peer, friendship).map(row => row.public)});
    const receiving = action === 'claim' || action === 'receipt';
    const owner = receiving ? principal.accountId : rights.peer;
    const viewer = receiving ? rights.peer : principal.accountId;
    cleanup();
    const item = tickets.get(body.ticket);
    if (action === 'result' || action === 'receipt') {
      if (!item || item.owner !== owner || item.viewer !== viewer || item.friendship !== friendship ||
          item.room !== body.room || !current(item.sender) || !current(item.receiver)) return expired();
      if (action === 'result') {
        if (deviceKey(item.sender) !== deviceKey(principal)) return expired();
        return reply(200, {state:item.state, settings:item.settings});
      }
      if (deviceKey(item.receiver) !== deviceKey(principal) || item.state !== 'claimed' ||
          typeof body.accepted !== 'boolean') return expired();
      item.state = body.accepted ? 'accepted' : 'rejected';
      if (body.accepted && body.settings && typeof body.settings.model === 'string') {
        const {model,reasoningEffort,models,policy} = body.settings;
        const settings = {model,reasoningEffort,models,policy};
        if (Buffer.byteLength(JSON.stringify(settings)) <= 32768) item.settings = settings;
      }
      // Wake only the requesting login. Reading the result checks the
      // current friendship again, including for a deleted conversation.
      if (!notify(item.sender, 'friend_result', {ticket:body.ticket, room:item.room,
          request_id:item.requestId}, item.until)) return reply(429, {error:'回执队列已满'});
      return reply(200, {ok:true});
    }
    const room = directory(owner, friendship).find(row => row.public.room === body.room);
    if (!room) return missing();
    if (action === 'history') {
      const before = body.before ?? '';
      if (typeof before !== 'string' || before.length > 128) return expired();
      const rows = history.all(owner, room.device.slot, room.id, before || '\uffff');
      // Project only the fields used by the session controls. Never send
      // account credentials, raw device identifiers or attachment URLs.
      const controls = room.public.writable && receivers.get(deviceKey(room.device));
      const live = controls && state.get(owner,room.device.slot,room.id);
      const permissions = live ? JSON.parse(live.permissions).filter(p => p?.id && p.tool)
        .map(({id,tool,input,allowForSession,choices}) => ({id,tool,input,allowForSession,choices})) : [];
      const questions = live ? JSON.parse(live.questions).filter(q => q?.id && q.question)
        .map(({id,question,options}) => ({id,question,options})) : [];
      const messages = [];
      for (const {message_id, payload} of rows.slice(0,8)) {
        const m = JSON.parse(payload);
        if (!['user','assistant'].includes(m.role)) continue;
        const text = m.parts.filter(p => p.kind === 'text' && typeof p.text === 'string')
          .map(p => p.text).join('\n');
        if (text) messages.push({id:message_id,role:m.role,text});
      }
      return reply(200, {messages, permissions, questions, controls:controls || '', connector:room.id.startsWith('hcx_'),
        turnId:controls ? room.turn : '', writable:room.public.writable, before:rows.length > 8 ? rows[7].message_id : '', busy:room.public.busy});
    }

    if (action === 'send') {
      if (!room.public.writable || !rights.actor) return expired();
      const {operation, request_id:requestId} = body;
      if (typeof requestId !== 'string' || !/^[a-zA-Z0-9_-]{1,96}$/.test(requestId) ||
          !operation || typeof operation !== 'object' || Array.isArray(operation) ||
          !['prompt','steer','stop','permission','answer','get_session','set_model','set_permission',
            'rename','session_set_workspace','session_delete'].includes(operation.action) ||
          Object.entries(operation).some(([key,value]) => typeof value !== 'string' ||
            !['action','text','turnId','id','decision','model','reasoningEffort','policy','title',
              'workspace_path','choice'].includes(key)) ||
          (['prompt','steer','answer'].includes(operation.action) &&
            (!operation.text?.trim() || operation.text.includes('\0'))) ||
          Buffer.byteLength(JSON.stringify(operation)) > 64 * 1024)
        return reply(400, {error:'无效的会话操作'});
      const fingerprint = digest([body.room, Object.entries(operation).sort()]);
      let count = 0;
      for (const [ticket, prior] of tickets) {
        if (prior.viewer !== viewer) continue;
        ++count;
        if (deviceKey(prior.sender) !== deviceKey(principal) || prior.requestId !== requestId) continue;
        if (prior.friendship !== friendship || prior.owner !== owner || prior.fingerprint !== fingerprint)
          return expired();
        return reply(200, {ticket, state:prior.state});
      }
      if (tickets.size >= 4096 || count >= 64) return reply(429, {error:'请稍后再发送'});
      const ticket = randomUUID();
      const until = now() + 60000;
      tickets.set(ticket, {owner,viewer,friendship,receiver:room.device,room:body.room,requestId,
        sender:{accountId:viewer,slot:principal.slot,loginSessionId:principal.loginSessionId},
        fingerprint,operation,state:'waiting',until});
      if (!notify(room.device, 'friend_command', {ticket, room:body.room, peer_im_id:rights.actor}, until)) {
        tickets.delete(ticket);
        return reply(429, {error:'目标设备队列已满'});
      }
      return reply(200, {ticket, state:'waiting'});
    }
    if (!item || item.owner !== owner || item.viewer !== viewer || item.friendship !== friendship ||
        item.room !== body.room || !current(item.sender) || deviceKey(room.device) !== deviceKey(principal) ||
        item.state !== 'waiting' || !room.public.writable) return expired();
    item.state = 'claimed';
    const operation = item.operation;
    delete item.operation;
    return reply(200, {session_id:room.id, operation});
  }
  return {presence,handle,cleanup};
}

module.exports = {friendSessions};
