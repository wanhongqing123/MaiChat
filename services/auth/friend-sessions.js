'use strict';

const { createHash, randomUUID } = require('node:crypto');

// One user grants another access to their published directory. This path
// never accepts the same-account command envelope or returns action handles.
function friendSessions({db, access, now, current, onlineMs}) {
  const reply = (statusCode, body) => ({statusCode, body});
  const missing = () => reply(404, {error:'好友会话不可用或授权已撤销'});
  const expired = () => reply(409, {error:'会话或设备已变化，请刷新'});
  const receivers = new Set();
  const tickets = new Map();
  const deviceKey = p => JSON.stringify([p.accountId, p.slot, p.loginSessionId]);
  const sessionRows = db.prepare(`SELECT s.session_id,s.slot,s.login_session_id,s.title,s.updated_at,s.busy,
    d.name,d.last_seen FROM sync_sessions s JOIN sync_devices d
    ON d.account_id=s.account_id AND d.slot=s.slot AND d.login_session_id=s.login_session_id
    WHERE s.account_id=? ORDER BY s.updated_at DESC`);
  const history = db.prepare(`SELECT message_id,payload FROM sync_room_messages WHERE account_id=?
    AND owner_slot=? AND session_id=? AND message_id<? ORDER BY message_id DESC LIMIT 9`);
  const digest = value => createHash('sha256').update(JSON.stringify(value)).digest('hex');
  function directory(account, grant) {
    return sessionRows.all(account).map(row => {
      const device = {accountId:account,slot:row.slot,loginSessionId:row.login_session_id};
      const online = row.last_seen > now() - onlineMs;
      return {id:row.session_id, device, public:{
        room:digest([grant, deviceKey(device), row.session_id]), title:row.title, device:row.name,
        slot:row.slot, updated_at:row.updated_at, busy:!!row.busy, online,
        writable:online && receivers.has(deviceKey(device))
      }};
    });
  }

  function presence(principal, enabled) {
    const key = deviceKey(principal);
    if (enabled) receivers.add(key);
    else receivers.delete(key);
  }

  // Text travels exclusively in an IM custom element. Only a short-lived
  // proof is kept in memory. Restart, re-login and re-grant invalidate it.
  async function handle(principal, headers, body) {
    if (!access || !current(principal)) return expired();
    if (!body || typeof body !== 'object' || Array.isArray(body)) return missing();
    const {action, peer_im_id:peer} = body;
    if (!['catalog','grant','revoke','history','prepare','claim','receipt','result'].includes(action) ||
        typeof peer !== 'string' || !peer || peer.length > 128)
      return reply(400, {error:'无效的好友会话请求'});
    let rights;
    try {
      rights = await access(headers, {peer_im_id:peer, action:
        action === 'grant' || action === 'revoke' ? action : 'status'});
    } catch {
      return reply(503, {error:'暂时无法核实好友权限'});
    }
    if (!current(principal) || !rights || rights.account !== principal.accountId || !rights.peer ||
        rights.peer === principal.accountId) return missing();
    if (['catalog','grant','revoke'].includes(action)) {
      const sessions = rights.incoming ? directory(rights.peer, rights.incoming).map(row => row.public) : [];
      return reply(200, {sharing:!!rights.outgoing, allowed:!!rights.incoming, sessions});
    }
    const receiving = action === 'claim' || action === 'receipt';
    const grant = receiving ? rights.outgoing : rights.incoming;
    if (!grant) return missing();
    const owner = receiving ? principal.accountId : rights.peer;
    const viewer = receiving ? rights.peer : principal.accountId;
    const room = directory(owner, grant).find(row => row.public.room === body.room);
    if (!room) return missing();
    if (action === 'history') {
      const before = body.before ?? '';
      if (typeof before !== 'string' || before.length > 128) return expired();
      const rows = history.all(owner, room.device.slot, room.id, before || '\uffff');
      // Only user-visible text is shared. Never export attachment URLs,
      // model settings, private tool data, questions or pending approvals.
      const messages = [];
      for (const {message_id, payload} of rows.slice(0,8)) {
        const m = JSON.parse(payload);
        if (!['user','assistant'].includes(m.role)) continue;
        const text = m.parts.filter(p => p.kind === 'text' && typeof p.text === 'string')
          .map(p => p.text).join('\n');
        if (text) messages.push({id:message_id,role:m.role,text});
      }
      return reply(200, {messages, writable:room.public.writable, before:rows.length > 8 ? rows[7].message_id : '', busy:room.public.busy});
    }

    for (const [key,item] of tickets) if (item.until <= now()) tickets.delete(key);
    if (action === 'prepare') {
      if (!room.public.writable || room.public.busy) return expired();
      if (typeof body.sha256 !== 'string' || !/^[0-9a-f]{64}$/.test(body.sha256))
        return reply(400, {error:'输入校验失败'});
      if (tickets.size >= 4096 || [...tickets.values()].filter(t => t.viewer === viewer).length >= 64)
        return reply(429, {error:'请稍后再发送'});
      const ticket = randomUUID();
      tickets.set(ticket, {owner,viewer,grant,room:body.room,sender:{accountId:viewer,slot:principal.slot,loginSessionId:principal.loginSessionId},sha256:body.sha256,
        state:'waiting',until:now()+60000});
      return reply(200, {ticket,slot:room.device.slot});
    }
    const item = tickets.get(body.ticket);
    if (!item || item.owner !== owner || item.viewer !== viewer || item.grant !== grant ||
        item.room !== body.room || !current(item.sender)) return expired();
    if (action === 'result') {
      if (deviceKey(item.sender) !== deviceKey(principal)) return expired();
      return reply(200, {state:item.state});
    }
    if (deviceKey(room.device) !== deviceKey(principal)) return expired();
    if (action === 'claim') {
      if (item.state !== 'waiting' || body.sha256 !== item.sha256 || !room.public.writable) return expired();
      item.state = 'claimed';
      return reply(200, {session_id:room.id});
    }
    if (item.state !== 'claimed' || typeof body.accepted !== 'boolean') return expired();
    item.state = body.accepted ? 'accepted' : 'rejected';
    return reply(200, {ok:true});
  }
  return {presence,handle};
}

module.exports = {friendSessions};
