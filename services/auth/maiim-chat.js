'use strict';

// The ordinary IM lane uses the same durable inbox, cursor and per-login
// confirmations as Studio. Never trust a sender ID or group list in a POST.
const { randomUUID, createHash } = require('node:crypto');
const { installDelivery, deliveryQueue } = require('./maiim-delivery');
const valid = value => typeof value === 'string' && /^[A-Za-z0-9_@.:-]{1,128}$/.test(value);
const reply = (statusCode,body) => ({statusCode,body});
const bad = () => reply(400,{error:'Invalid message'});
const denied = () => reply(403,{error:'Conversation unavailable'});
const lifetime = 7 * 86400 * 1000;

// The trial directory is operator-supplied. No inference from an existing
// group ID, a list posted by a client, or a participant's friendship.
function chatDirectory(groups = {}) {
  const directory = new Map();
  for (const [id,members] of Object.entries(groups)) {
    if (!valid(id) || !Array.isArray(members) || !members.every(valid) ||
        members.length < 2 || members.length > 256 || new Set(members).size !== members.length)
      throw Error('Invalid MaiIM trial group');
    directory.set(id, members.slice());
  }
  return id => directory.get(id);
}

function createChat({db,now,friendAccess,groupMembers}) {
  installDelivery(db,{fanout:true});
  const queue = deliveryQueue(db,now,{fanout:true});
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_chat_receipts(
    owner TEXT, operation TEXT, digest TEXT NOT NULL, message TEXT NOT NULL, created INTEGER NOT NULL,
    PRIMARY KEY(owner,operation));
    CREATE INDEX IF NOT EXISTS maiim_chat_expiry ON maiim_chat_receipts(created)`);
  const find = db.prepare('SELECT * FROM maiim_chat_receipts WHERE owner=? AND operation=?');
  const save = db.prepare('INSERT INTO maiim_chat_receipts VALUES (?,?,?,?,?)');
  const expire = db.prepare('DELETE FROM maiim_chat_receipts WHERE created<=?');
  const account = id => 'chat:' + id;
  const viewer = 'ordinary';
  const receipt = row => reply(200,{ok:true,id:row.message,created:row.created});
  const publish = db.transaction((record,targets) => {
    const {sender,operation,group_id:group,receiver} = record;
    const digest = createHash('sha256').update(JSON.stringify(record)).digest('hex');
    const prior = find.get(sender,operation);
    if (prior) return prior.digest===digest ? receipt(prior) : reply(409,{error:'Operation conflicts'});
    const message = 'mi_' + randomUUID(), created = now();
    const payload = JSON.stringify({...record,id:message,created});
    save.run(sender,operation,digest,message,created);
    for (const id of targets) {
      queue.publish({account:account(id),viewer,room:group?'group:'+group:'direct:'+sender,
        message,payload,created,expires:created+lifetime});
    }
    return receipt({message,created});
  });
  return async function handle(action,body,principal,headers) {
    const sender = principal.imUserId;
    if (!valid(sender)) return denied();
    if (!body || typeof body !== 'object' || Array.isArray(body)) return bad();
    const address = {account:account(sender),viewer,receiver:'chat-login:'+principal.loginSessionId};
    expire.run(now()-lifetime);
    if (action==='send') {
      const {operation,receiver='',group_id:group='',kind,content} = body;
      if (!valid(operation) || typeof receiver!=='string' || typeof group!=='string' ||
          (!!receiver===!!group) || !valid(receiver||group) || receiver===sender ||
          !['text','custom'].includes(kind) || (group && kind!=='text') ||
          typeof content!=='string' || !content.trim() || Buffer.byteLength(content)>10000) return bad();
      let targets;
      if (group) {
        const members = await groupMembers(group);
        if (!members?.includes(sender)) return denied();
        targets = members.filter(id=>id!==sender);
      } else {
        if (!await friendAccess(headers,{action:'chat',peer_im_id:receiver})) return denied();
        targets = [receiver];
      }
      return publish.immediate({sender,operation,receiver,group_id:group,kind,content},targets);
    }
    if (action==='poll') {
      if (body.after!==undefined && !valid(body.after)) return bad();
      const page = queue.page(address,{after:body.after,limit:32,maxBytes:60000});
      const messages = [];
      for (const row of page.rows) {
        const item = JSON.parse(row.payload);
        if (item.group_id && !(await groupMembers(item.group_id))?.includes(sender)) {
          queue.confirm(address,[row.receipt]);
          continue;
        }
        messages.push({...item,delivery_id:row.receipt});
      }
      return reply(200,{messages,more:page.more,...(page.more?{next_cursor:page.next}:{})});
    }
    if (action==='ack' || action==='defer') {
      if (!Array.isArray(body.ids) || !body.ids.length || body.ids.length>32 || !body.ids.every(valid)) return bad();
      queue.confirm(address,body.ids,action==='ack'?0:3000);
      return reply(200,{ok:true});
    }
    return reply(404,{error:'Unknown IM operation'});
  };
}

module.exports = {chatDirectory,createChat};
