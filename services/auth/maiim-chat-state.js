'use strict';
const {createHash}=require('node:crypto');

// Ephemeral liveness belongs to the authenticated installation. Preferences
// and avatars belong to the account and survive a device or process restart.
function chatState(db,now,friendAccess,valid,blocked) {
  const ok=body=>({statusCode:200,body});
  const bad=()=>({statusCode:400,body:{error:'Invalid chat setting'}});
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_chat_profiles(
      account_id TEXT PRIMARY KEY,owner TEXT UNIQUE NOT NULL,url TEXT NOT NULL);
    CREATE TABLE IF NOT EXISTS maiim_chat_settings(
      account_id TEXT NOT NULL,owner TEXT NOT NULL,room TEXT NOT NULL,
      pinned INTEGER NOT NULL,muted INTEGER NOT NULL,PRIMARY KEY(owner,room));`);
  const save=db.prepare(`INSERT INTO maiim_chat_profiles VALUES(?,?,?)
    ON CONFLICT(account_id) DO UPDATE SET owner=excluded.owner,url=excluded.url`);
  const avatar=db.prepare('SELECT url FROM maiim_chat_profiles WHERE owner=?');
  const all=db.prepare('SELECT * FROM maiim_chat_settings WHERE owner=? ORDER BY room');
  const get=db.prepare('SELECT * FROM maiim_chat_settings WHERE owner=? AND room=?');
  const set=db.prepare('INSERT OR REPLACE INTO maiim_chat_settings VALUES(?,?,?,?,?)');
  const active=new Map(),listeners=new Set();
  function notify(user) {
    for (const watcher of listeners) if (watcher.ids.has(user)) watcher.finish();
  }
  function expire() {
    for(const [login,entry] of active) {
      if (entry.until>now()) break;
      active.delete(login);
      notify(entry.user);
    }
  }
  function online(id) {
    for (const entry of active.values()) if (entry.user===id) return true;
    return false;
  }
  function heartbeat(p,connected=true) {
    expire();
    const user=p.imUserId,key=JSON.stringify([user,p.loginSessionId]);
    const was=online(user);
    active.delete(key);
    if (connected) active.set(key,{user,until:now()+45000});
    if (was!==online(user)) notify(user);
    return ok({ok:true,user_id:user});
  }
  function setAvatar(p,url) {
    // Match the stable, account-owned URL issued by the avatar upload service.
    if (typeof url!=='string'||url.length>300) return bad();
    const m=/^https:\/\/ichat\.life\/maichat\/avatars\/([a-z][a-z0-9_-]{2,31})\/\d{4}-\d{2}-\d{2}\/[a-f0-9-]{36}\.(jpg|jpeg|png)$/.exec(url);
    if (!m||m[1]!==p.accountId) return bad();
    save.run(p.accountId,p.imUserId,url);
    notify(p.imUserId);
    return ok({ok:true});
  }
  async function snapshot(users,user,headers) {
    const friends=await friendAccess(headers,{action:'chat-users'});
    if (!Array.isArray(friends)) throw Error('Friend list unavailable');
    const accepted=new Set(friends.map(row=>row.imUserId));
    expire();
    const peers=users.filter(peer=>peer===user || (accepted.has(peer) &&
      !blocked.get(user,peer) && !blocked.get(peer,user)));
    const status=Object.fromEntries(peers.map(peer=>[peer,online(peer)?'online':'offline']));
    const profiles=Object.fromEntries(peers.map(peer=>[peer,avatar.get(peer)?.url||'']));
    const cursor=createHash('sha256').update(JSON.stringify([status,profiles])).digest('hex');
    return {status,profiles,cursor};
  }
  async function watch(action,p,body,headers) {
    const {users,after,wait_ms:ms=0}=body;
    if (!Array.isArray(users)||users.length>100||!users.every(valid)||
        !Number.isInteger(ms)||ms<0||ms>10000) return bad();
    const result=await snapshot(users,p.imUserId,headers);
    if (action==='user-status') return ok({status:result.status});
    if (action!=='watch'||!ms||after!==result.cursor) return ok(result);
    if (listeners.size>=2048) return {statusCode:429,body:{error:'Too many subscriptions'}};
    await new Promise(resolve=>{
      const watcher={ids:new Set([...users,p.imUserId]),finish(){
        clearTimeout(timer);listeners.delete(watcher);resolve();
      }};
      const timer=setTimeout(watcher.finish,ms);
      listeners.add(watcher);
    });
    // A relationship may have changed while this request was suspended.
    return ok(await snapshot(users,p.imUserId,headers));
  }
  const update=db.transaction((p,room,body)=>{
    const prior=get.get(p.imUserId,room);
    if ((body.pinned===undefined && body.muted===undefined) ||
        [body.pinned,body.muted].some(v=>v!==undefined && typeof v!=='boolean')) return bad();
    const pinned=Number(body.pinned??prior?.pinned??0),muted=Number(body.muted??prior?.muted??0);
    if (!pinned && !muted) db.prepare('DELETE FROM maiim_chat_settings WHERE owner=? AND room=?').run(p.imUserId,room);
    else set.run(p.accountId,p.imUserId,room,pinned,muted);
    return ok({ok:true});
  });
  function preferences(user) {
    return ok({rooms:all.all(user).map(row=>({room:row.room,pinned:!!row.pinned,muted:!!row.muted}))});
  }
  return {heartbeat,watch,setAvatar,notify,preferences,update,muted:(id,room)=>!!get.get(id,room)?.muted};
}
module.exports={chatState};
