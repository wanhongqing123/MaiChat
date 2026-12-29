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
    if (!valid(id) || id.startsWith('mig_') || !Array.isArray(members) || !members.every(valid) ||
        members.length < 2 || members.length > 256 || new Set(members).size !== members.length)
      throw Error('Invalid MaiIM trial group');
    directory.set(id, members.slice());
  }
  const members=id=>directory.get(id);
  members.joined=user=>[...directory].filter(([,ids])=>ids.includes(user))
    .map(([id,ids])=>({group_id:id,name:id,member_count:ids.length}));
  return members;
}

function createChat({db,now,friendAccess,groupMembers:trial=chatDirectory(),storage,relayTarget}) {
  const groups=require('./maiim-groups').groupDirectory(db,now,trial,friendAccess);
  const groupMembers=groups.members;
  installDelivery(db,{fanout:true});
  const {attachment,chatMedia}=require('./maiim-chat-media');
  const media=chatMedia(db,now,storage,lifetime,groupMembers);

  const queue = deliveryQueue(db,now,{fanout:true,includeOwnRecalls:true});
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_chat_receipts(
    owner TEXT, operation TEXT, digest TEXT NOT NULL, message TEXT NOT NULL, created INTEGER NOT NULL,
    PRIMARY KEY(owner,operation));
    CREATE INDEX IF NOT EXISTS maiim_chat_expiry ON maiim_chat_receipts(created)`);
  const find = db.prepare('SELECT * FROM maiim_chat_receipts WHERE owner=? AND operation=?');
  const save = db.prepare('INSERT INTO maiim_chat_receipts VALUES (?,?,?,?,?)');
  const expire = db.prepare('DELETE FROM maiim_chat_receipts WHERE created<=?');
  const account = id => 'chat:' + id;
  // Account-wide settings survive a login replacement. Keep the public IM
  // address separate from the account used by the deletion workflow.
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_chat_blocks(
      account_id TEXT NOT NULL,owner TEXT NOT NULL,peer TEXT NOT NULL,PRIMARY KEY(owner,peer));
    CREATE TABLE IF NOT EXISTS maiim_chat_clears(
      account_id TEXT NOT NULL,operation TEXT NOT NULL,room TEXT NOT NULL,expires INTEGER NOT NULL,
      PRIMARY KEY(account_id,operation));
    CREATE INDEX IF NOT EXISTS maiim_clear_expiry ON maiim_chat_clears(expires)`);
  const block=db.prepare('INSERT OR IGNORE INTO maiim_chat_blocks VALUES(?,?,?)');
  const unblock=db.prepare('DELETE FROM maiim_chat_blocks WHERE owner=? AND peer=?');
  const blocked=db.prepare('SELECT 1 FROM maiim_chat_blocks WHERE owner=? AND peer=?');
  const state=require('./maiim-chat-state').chatState(db,now,friendAccess,valid,blocked);
  const history=require('./maiim-chat-history').chatHistory(db,now,groupMembers);
  const listBlocks=db.prepare('SELECT peer FROM maiim_chat_blocks WHERE owner=? ORDER BY peer');
  const clearOnce=db.prepare('INSERT OR IGNORE INTO maiim_chat_clears VALUES(?,?,?,?)');
  const cleared=db.prepare('SELECT room FROM maiim_chat_clears WHERE account_id=? AND operation=?');
  const expireClears=db.prepare('DELETE FROM maiim_chat_clears WHERE expires<=?');
  const removeHistory=db.prepare(`DELETE FROM maiim_pending WHERE account_id=? AND room=?
    AND viewer IN ('ordinary','sent')`);
  const clear=db.transaction((principal,room,operation)=>{
    // Keep peers' copies, read receipts and original send idempotency keys.
    // A lost response must not clear newer messages when the client retries.
    const user=principal.accountId;
    if (clearOnce.run(user,operation,room,now()+lifetime).changes)
      removeHistory.run(account(principal.imUserId),room);
    else if (cleared.get(user,operation).room!==room) return conflict();
    return reply(200,{ok:true});
  });
  const viewer = 'ordinary';
  const receipt = row => reply(200,{ok:true,id:row.message,created:row.created});
  const conflict=()=>reply(409,{error:'Operation conflicts'});
  const deliverTo=db.prepare('INSERT INTO maiim_copies(receipt,receiver) VALUES(?,?)');
  const publish = db.transaction((record,targets,digest,principal,reject) => {
    const {sender,operation,group_id:group,receiver} = record;
    const prior = find.get(sender,operation);
    if (prior) return prior.digest===digest ? receipt(prior) : reply(409,{error:'Operation conflicts'});
    if (!group && blocked.get(receiver,sender)) return reject('blocked',denied());
    if (group && !groups.canPost(group,sender)) return reject('group_post_denied',denied());
    const message = 'mi_' + randomUUID(), created = now();
    const payload = JSON.stringify({...record,id:message,created});
    if (record.file_id && !media.bind(record.file_id,digest,message,created+lifetime)) return reject('attachment_binding',conflict());
    // Session protocol packets have an explicit recipient login. Keep them
    // out of ordinary conversation previews, history and unread accounting.
    if (record.kind==='custom') {
      let frame;
      try { frame=JSON.parse(record.content); } catch { /* opaque custom data */ }
      if (frame?.ns==='maichat.session.relay') {
        const destination=relayTarget?.(principal,record,frame);
        if (!destination) return denied();
        save.run(sender,operation,digest,message,created);
        const ticket=queue.publish({account:account(receiver),viewer:'relay-control',room:frame.share,
          message,payload,created,expires:destination.expires});
        deliverTo.run(ticket,'chat-login:'+destination.login);
        return receipt({message,created});
      }
    }
    save.run(sender,operation,digest,message,created);
    // Keep the sender's history visible without delivering its message as input.
    queue.publish({account:account(sender),viewer:'sent',room:group?'group:'+group:'direct:'+receiver,
      message,payload,created,expires:created+lifetime});
    for (const id of targets) {
      queue.publish({account:account(id),viewer,room:group?'group:'+group:'direct:'+sender,
        message,payload,created,expires:created+lifetime});
    }
    return receipt({message,created});
  });
  return async function handle(action,body,principal,headers,event={}) {
    // Keep access-control decisions out of error responses. Only the
    // internal event distinguishes a stale membership from a blocked DM.
    const reject=(reason,result)=>{event.reason=reason;return result;};
    const sender = principal.imUserId;
    if (!valid(sender)) return denied();
    if (!body || typeof body !== 'object' || Array.isArray(body)) return bad();
    const address = {account:account(sender),viewer,receiver:'chat-login:'+principal.loginSessionId};
    expire.run(now()-lifetime);
    expireClears.run(now());
    history.sweep();
    media.sweep();
    if (action==='connect'||action==='disconnect') return state.heartbeat(principal,action==='connect');
    if (['profiles','watch','user-status'].includes(action)) return state.watch(action,principal,body,headers);
    if (action==='set-avatar') return state.setAvatar(principal,body.avatar_url);
    if (action==='preferences') return state.preferences(sender);
    if (action==='recall') return valid(body.id) ? history.recall(address.account,body.id,sender) : bad();
    if (action==='blocked') return reply(200,{users:listBlocks.all(sender).map(r=>r.peer)});
    if (action==='block' || action==='unblock') {
      if (!valid(body.peer) || body.peer===sender) return bad();
      if (action==='block') {
        if (!await friendAccess(headers,{action:'chat',peer_im_id:body.peer})) return denied();
        block.run(principal.accountId,sender,body.peer);
      } else unblock.run(sender,body.peer);
      state.notify(sender);
      return reply(200,{ok:true});
    }
    if (action==='groups') return groups.list(sender);
    if (action==='create-group') return groups.create(sender,body,headers);
    if (['group-members','remove-member','leave-group','invite-members','dismiss-group','mute-member'].includes(action))
      return groups.manage(sender,action,body,headers);
    if (action==='download') return valid(body.file_id) ? media.download(body.file_id,address.account,sender) : bad();
    if (action==='unread') return history.unread(address.account,sender);
    if (action==='conversations') return history.conversations(body,address.account,sender);
    if (action==='group-readers') return valid(body.id) ? history.groupReaders(body.id,address.account,sender) : bad();
    if (action==='find-messages' || action==='receipts') {
      if (!Array.isArray(body.ids)||!body.ids.length||body.ids.length>100||!body.ids.every(valid)) return bad();
      if (action==='find-messages') return history.findMessages(body.ids,address.account,sender);
      return history.receipts(body.ids,address.account,sender);
    }
    if (['send','upload','history','mark-read','clear-history','set-preferences'].includes(action)) {
      const {operation,receiver='',group_id:group='',kind,content='',quote}=body;
      if (typeof receiver!=='string' || typeof group!=='string' ||
          (!!receiver===!!group) || !valid(receiver||group) || receiver===sender) return bad();
      let targets;
      if (group) {
        const members = await groupMembers(group);
        if (!members?.includes(sender)) return reject('group_membership',denied());
        targets = members.filter(id=>id!==sender);
      } else {
        if (!await friendAccess(headers,{action:'chat',peer_im_id:receiver})) return reject('friend_access',denied());
        targets = [receiver];
      }
      if (action==='set-preferences')
        return state.update.immediate(principal,group?'group:'+group:'direct:'+receiver,body);
      if (action==='clear-history') return valid(operation) ?
        clear.immediate(principal,group?'group:'+group:'direct:'+receiver,operation) : bad();
      if (action==='history'||action==='mark-read')
        return history.room(action,body,address.account,group?'group:'+group:'direct:'+receiver);

      const file=['image','file','voice','video'].includes(kind);
      if (!valid(operation) || (!file && !['text','custom'].includes(kind)) || (group && kind==='custom') ||
          typeof content!=='string' || (!file && !content.trim()) || Buffer.byteLength(content)>10000 ||
          (!file && (body.attachment!==undefined || body.file_id!==undefined || action==='upload'))) return bad();
      const record={sender,operation,receiver,group_id:group,kind,content};
      if (quote!==undefined) {
        if (kind!=='text'||!quote||typeof quote.messageID!=='string'||quote.messageID.length>256||
            !valid(quote.senderID)||(!group && ![sender,receiver].includes(quote.senderID))||
            !['text','image','file','voice','video'].includes(quote.kind)||
            typeof quote.digest!=='string'||!quote.digest.trim()||Buffer.byteLength(quote.digest)>2048) return bad();
        const {messageID,senderID,digest,kind:type}=quote;
        record.quote={messageID,senderID,digest,kind:type};
      }
      if (file) {
        record.attachment=attachment(body);
        if (!record.attachment || (body.caption_above!==undefined && typeof body.caption_above!=='boolean')) return bad();
        record.caption_above=body.caption_above===true;
      }
      const digest=createHash('sha256').update(JSON.stringify(record)).digest('hex');
      const prior=find.get(sender,operation);
      if (prior) {
        if (prior.digest!==digest) return reject('operation_conflict',conflict());
        event.reason='replay';
        return action==='upload'?reply(200,{accepted_id:prior.message,created:prior.created}):receipt(prior);
      }
      if (!group && blocked.get(receiver,sender)) return reject('blocked',denied());
      if (group && !groups.canPost(group,sender)) return reject('group_post_denied',denied());
      // A retry of a committed operation still succeeds if the quoted
      // original has since expired. New group quotes require a visible row.
      if (group && quote && !history.matchesQuote(address.account,'group:'+group,quote)) return bad();
      if (file) {
        if (action==='send' && !valid(body.file_id)) return bad();
        const result=await media.prepare(action,record,digest,principal.accountId,body.file_id);
        if (result) return result;
        record.file_id=body.file_id;
        // Verification can suspend across a membership change.
        if (group) {
          const members=await groupMembers(group);
          if (!members?.includes(sender)) return reject('group_membership',denied());
          targets=members.filter(id=>id!==sender);
        }
      }
      return publish.immediate(record,targets,digest,principal,reject);
    }
    if (action==='poll') {
      if (body.after!==undefined && !valid(body.after)) return bad();
      state.heartbeat(principal);
      const page = queue.page(address,{after:body.after,limit:32,maxBytes:60000,copies:true});
      const messages = [];
      for (const row of page.rows) {
        const item = JSON.parse(row.payload);
        if (item.group_id && !(await groupMembers(item.group_id))?.includes(sender)) {
          event.filtered=(event.filtered||0)+1;
          queue.confirm(address,[row.receipt]);
          continue;
        }
        const room=item.group_id?'group:'+item.group_id:'direct:'+(item.sender===sender?item.receiver:item.sender);
        messages.push({...item,delivery_id:row.receipt,...(state.muted(sender,room)?{muted:true}:{})});
      }
      return reply(200,{messages,more:page.more,...(page.more?{next_cursor:page.next}:{})});
    }
    if (action==='ack' || action==='defer') {
      if (!Array.isArray(body.ids) || !body.ids.length || body.ids.length>32 || !body.ids.every(valid)) return bad();
      event.applied=queue.confirm(address,body.ids,action==='ack'?0:3000);
      return reply(200,{ok:true});
    }
    return reply(404,{error:'Unknown IM operation'});
  };
}

module.exports = {chatDirectory,createChat};
