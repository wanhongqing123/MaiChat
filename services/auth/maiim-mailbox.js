'use strict';

const {installDelivery,deliveryQueue}=require('./maiim-delivery');
const {createHash}=require('node:crypto');
const lifetime=7*24*60*60*1000;

// New installations opt into account delivery on authenticated presence.
// Older clients retain per-room subscriptions until they upgrade.
// Queue payloads are transient, never a user-searchable transcript. Epochs
// prevent a reused session ID from acquiring an older installation’s backlog.
function installMailbox(db) {
  if (!db.pragma('table_info(sync_devices)').some(column=>column.name==='all_room_viewer'))
    db.exec('ALTER TABLE sync_devices ADD COLUMN all_room_viewer TEXT');
  db.exec(`
    CREATE TABLE IF NOT EXISTS maiim_followers(
      account_id TEXT, owner_slot TEXT, owner_login TEXT, session_id TEXT, epoch TEXT,
      viewer_slot TEXT, viewer TEXT, touched INTEGER NOT NULL,
      PRIMARY KEY(account_id,owner_slot,owner_login,session_id,epoch,viewer_slot));
    CREATE INDEX IF NOT EXISTS maiim_follow_expiry ON maiim_followers(touched);
    CREATE TABLE IF NOT EXISTS maiim_push(
      account_id TEXT,viewer TEXT,slot TEXT,login TEXT,token TEXT,until_at INTEGER,retry_at INTEGER,
      PRIMARY KEY(account_id,viewer));
    CREATE UNIQUE INDEX IF NOT EXISTS maiim_push_token ON maiim_push(token);
  `);
  installDelivery(db);
}

const digest=value=>createHash('sha256').update(JSON.stringify(value)).digest('hex');

function createMailbox(db,now) {
  const register=db.prepare('INSERT OR REPLACE INTO maiim_followers VALUES(?,?,?,?,?,?,?,?)');
  const subscribers=db.prepare(`SELECT viewer,viewer_slot FROM maiim_followers WHERE account_id=? AND
    owner_slot=? AND owner_login=? AND session_id=? AND epoch=? AND touched>?`);
  // Use the current installation in each slot, including a disconnected one.
  // Never derive recipients from an owner-supplied message or catalog.
  const installations=db.prepare(`SELECT slot,all_room_viewer FROM sync_devices
    WHERE account_id=? AND slot<>? AND all_room_viewer IS NOT NULL`);
  const waiting=db.prepare(`SELECT DISTINCT room FROM maiim_pending WHERE account_id=? AND viewer=? AND expires>?`);
  const currentInbox=db.prepare(`SELECT all_room_viewer FROM sync_devices
    WHERE account_id=? AND slot=? AND login_session_id=?`);
  // Directory metadata is scoped to this exact login. Never put another
  // installation's delivery state or the queued transcript in a catalog.
  function pendingRooms(principal) {
    const current=currentInbox.get(principal.accountId,principal.slot,principal.loginSessionId);
    if (!current?.all_room_viewer) return ()=>false;
    const rooms=new Set(waiting.all(principal.accountId,current.all_room_viewer,now()).map(row=>row.room));
    return route=>rooms.size>0 && rooms.has(digest(route));
  }
  const queue=deliveryQueue(db,now);
  const clearOld=db.prepare('DELETE FROM maiim_followers WHERE touched<=?');
  const removeRoom=db.prepare('DELETE FROM maiim_pending WHERE account_id=? AND room=?');
  const unregister=db.prepare(`DELETE FROM maiim_followers WHERE account_id=? AND owner_slot=? AND
    owner_login=? AND session_id=? AND epoch=?`);
  const viewer=(principal,device)=>digest([principal.accountId,principal.slot,device.device_id]);
  const follow=db.transaction((route,slot,target,body)=>{
    const room=digest(route);
    const address={account:route[0],viewer:target,room};
    if (body.received!==undefined) {
      if (!Array.isArray(body.received) || body.received.length>40 ||
          body.received.some(id=>typeof id!=='string'||id.length!==36)) return null;
      // A delayed ACK cannot erase a newer edit: every replacement carries
      // a fresh receipt, checked against the device and room on every call.
      queue.confirm(address,body.received);
      if (!body.next) return {ok:true};
    }
    register.run(...route,slot,target,now());
    const result={ok:true,messages:[],deleted:[],receipts:[],more:false};
    let through=0;
    const page=queue.page(address,{limit:20,maxBytes:86*1024});
    result.more=page.more;
    for (const entry of page.rows) {
      if (entry.payload===null) result.deleted.push(entry.message_id);
      else result.messages.push(JSON.parse(entry.payload));
      result.receipts.push(entry.receipt);
      through=Math.max(through,entry.revision);
    }
    // Do not advance the owner's separate recovery cursor while draining
    // the mailbox. The owner may have changes that never reached this relay.
    result.delivery={replay:true,through};
    return result;
  });

  function publish(route,changed,deleted,delivery) {
    const targets=new Map();
    const at=now(),room=digest(route);
    // Progress, commands, questions and permissions are never offline mail.
    const rows=changed.filter(m=>m.active!==true && ['user','assistant'].includes(m.role))
      .map(m=>[m.id,JSON.stringify(m),m.role==='assistant' && m.parts.some(p=>
        (p.kind==='text' && p.text) || ['image','file'].includes(p.kind))?1:0]);
    for (const id of deleted) rows.push([id,null,0]);
    if (!rows.length) return targets;
    const revision=Number.isSafeInteger(delivery?.through) && delivery.through>0?delivery.through:0;
    const recipients=new Map(subscribers.all(...route,at-lifetime).map(row=>[row.viewer_slot,row.viewer]));
    // A new installation in the same slot supersedes any old room follow.
    for (const row of installations.all(route[0],route[1])) recipients.set(row.slot,row.all_room_viewer);
    for (const [viewer_slot,viewer] of recipients) {
      const receipts=[];
      for (const [id,payload,alert] of rows) {
        const receipt=queue.publish({account:route[0],viewer,room,message:id,payload,revision,
          created:at,expires:at+lifetime,alert});
        receipts.push(receipt);
      }
      targets.set(viewer_slot,{viewer,receipts});
    }
    return targets;
  }
  function revoke(route) {
    removeRoom.run(route[0],digest(route));
    unregister.run(...route);
  }
  function cleanup() {
    queue.cleanup();
    clearOld.run(now()-lifetime*4);
  }
  // The same opaque key identifies queued mail and the owner's current
  // directory entry. It grants no access to history or commands.
  return {publish,follow,viewer,revoke,cleanup,pendingRooms,roomKey:digest};
}
module.exports={installMailbox,createMailbox};
