// An owner can read a snapshot after a workstation disconnects. Only an
// authenticated, current workstation can replace its own complete snapshot.
'use strict';
const {randomUUID}=require('node:crypto');
const DAY=86400000;
function studioDirectory(db,now,queue,changed,archive) {
  db.exec(`
    CREATE TABLE IF NOT EXISTS studio_directory(
      account_id TEXT, device TEXT, installation TEXT NOT NULL, human TEXT NOT NULL,
      name TEXT NOT NULL, platform TEXT NOT NULL, titles TEXT NOT NULL, revision INTEGER NOT NULL,
      PRIMARY KEY(account_id,device));
    CREATE TABLE IF NOT EXISTS studio_directory_agents(
      account_id TEXT, device TEXT, revision INTEGER NOT NULL, agents TEXT NOT NULL,
      PRIMARY KEY(account_id,device),
      FOREIGN KEY(account_id,device) REFERENCES studio_directory(account_id,device) ON DELETE CASCADE);
    CREATE TABLE IF NOT EXISTS studio_catalog_build(
      account_id TEXT, device TEXT, grant_id TEXT NOT NULL, request TEXT NOT NULL,
      entries TEXT NOT NULL, expires INTEGER NOT NULL, PRIMARY KEY(account_id,device));
    CREATE TABLE IF NOT EXISTS studio_waiting(
      account_id TEXT, device TEXT, installation TEXT NOT NULL, session TEXT NOT NULL, copies TEXT NOT NULL,
      receipt TEXT PRIMARY KEY REFERENCES maiim_pending(receipt) ON DELETE CASCADE);
    CREATE INDEX IF NOT EXISTS studio_waiting_target ON studio_waiting(account_id,device);`);
  // Keep the legacy titles column and enqueue membership checks untouched.
  // A rolling upgrade may read a snapshot published by a pre-agent workstation.
  const directory=db.prepare(`SELECT d.*,a.agents FROM studio_directory d
    LEFT JOIN studio_directory_agents a USING(account_id,device,revision)
    WHERE d.account_id=? ORDER BY d.device`);
  const saveAgents=db.prepare('INSERT OR REPLACE INTO studio_directory_agents VALUES(?,?,?,?)');
  const previous=db.prepare('SELECT * FROM studio_directory WHERE account_id=? AND device=?');
  const known=db.prepare('SELECT * FROM studio_catalog_build WHERE account_id=? AND device=?');
  const begin=db.prepare('INSERT OR REPLACE INTO studio_catalog_build VALUES(?,?,?,?,?,?)');
  const append=db.prepare('UPDATE studio_catalog_build SET entries=? WHERE account_id=? AND device=?');
  const finish=db.prepare('DELETE FROM studio_catalog_build WHERE account_id=? AND device=?');
  const save=db.prepare('INSERT OR REPLACE INTO studio_directory VALUES(?,?,?,?,?,?,?,?)');
  const waiting=db.prepare(`SELECT w.*,m.payload FROM studio_waiting w JOIN maiim_pending m USING(receipt)
    WHERE w.account_id=? AND w.device=? AND m.viewer='studio-wait' AND m.expires>? ORDER BY m.rowid`);
  const release=db.prepare(`UPDATE maiim_pending SET viewer=?,expires=MIN(expires,?) WHERE receipt=? AND viewer='studio-wait'`);
  const cancel=db.prepare("DELETE FROM maiim_pending WHERE viewer='studio-wait' AND receipt=?");
  const forget=db.prepare('DELETE FROM studio_waiting WHERE receipt=?');
  const record=db.prepare('INSERT INTO studio_waiting VALUES(?,?,?,?,?,?)');
  const quota=db.prepare('SELECT COUNT(*) FROM studio_waiting WHERE account_id=?').pluck();
  const copy=db.prepare('INSERT OR IGNORE INTO maiim_copies(receipt,receiver) VALUES(?,?)');
  const sweep=db.prepare('DELETE FROM studio_catalog_build WHERE expires<=?');
  function read(account) {
    return directory.all(account).map(r=>({deviceId:r.device,imUserId:r.installation,
      deviceName:r.name,platform:r.platform,titles:JSON.parse(r.titles),revision:r.revision,
      ...(r.agents?{agents:JSON.parse(r.agents)}:{})}));
  }
  // Never retarget an ordinary input from an expired grant. Only explicitly
  // queued owner messages can be released once, inside the end transaction.
  function enqueue(who,frame,installation,payload,fileExpiry) {
    const {account}=who, {device,session}=frame.to;
    const saved=previous.get(account,device);
    if (!saved || saved.installation!==installation || saved.human!==who.human ||
        !Object.hasOwn(JSON.parse(saved.titles),session) || quota.get(account)>=128) return;
    const expires=Math.min(now()+DAY,fileExpiry ?? Infinity);
    if (expires<=now()) return;
    const receipt=queue.publish({account,viewer:'studio-wait',room:'studio:owner',
      message:frame.id,payload,expires});
    record.run(account,device,installation,session,JSON.stringify(who.copies),receipt);
    return {id:receipt,expires};
  }
  function observe(who,frame) {
    const {account,device,sender,human,grant_id:grant}=who;
    if (!grant || frame.to.device!=='owner') return;
    const self=who.devices.find(d=>d.device_id===device && d.im_user_id===sender &&
      d.grant_id===grant && d.transport==='maiim' && d.expires>now());
    if (!self) return;
    if (frame.kind==='changed') {
      // Every existing MaiStudio announces its catalog on connect and edit.
      // This read-only request works even when all phones are suspended.
      const id='directory-'+randomUUID();
      const expires=Math.min(who.expires,now()+300000);
      begin.run(account,device,grant,id,'{}',expires);
      const list={ns:'maistudio.session',v:1,id,kind:'list',text:'sessions',
        from:{device:'owner',session:'inbox'},to:{device,session:'catalog'}};
      queue.publish({account,viewer:'studio:'+grant,room:'studio:owner',message:id,
        payload:JSON.stringify({sender:human,frame:list}),expires});
      return;
    }
    if (!['session','end'].includes(frame.kind)) return;
    const building=known.get(account,device);
    if (!building || building.request!==frame.replyTo || building.grant_id!==grant || building.expires<=now()) return;
    const entries=JSON.parse(building.entries);
    if (frame.kind==='session') {
      const title=Array.from(frame.text).slice(0,100).join('');
      const agent=frame.agent;
      entries[frame.from.session]=agent==='codex'||agent==='antigravity'?{title,agent}:title;
      const bytes=JSON.stringify(entries);
      if (Buffer.byteLength(bytes)>256*1024) finish.run(account,device);
      else append.run(bytes,account,device);
      return;
    }
    finish.run(account,device);
    const old=previous.get(account,device);
    const revision=(old?.revision||0)+1;
    // Publish the complete matching catalog atomically. Legacy entries are strings.
    const titles=Object.create(null),agents=Object.create(null);
    for (const [id,value] of Object.entries(entries)) {
      if (typeof value==='string') titles[id]=value;
      else { titles[id]=value.title; agents[id]=value.agent; }
    }
    save.run(account,device,sender,human,self.device_name,self.platform,JSON.stringify(titles),revision);
    if (Object.keys(agents).length) saveAgents.run(account,device,revision,JSON.stringify(agents));
    for (const row of waiting.all(account,device,now())) {
      if (row.installation===sender && JSON.parse(row.payload).sender===human &&
          Object.hasOwn(titles,row.session)) {
        release.run('studio:'+grant,Math.min(who.expires,now()+3600000),row.receipt);
        archive?.(account,self,row);
        // Projection login IDs were fixed at submission. Do not expose a waiting
        // row to another owner until the destination grant has been validated.
        for (const receiver of JSON.parse(row.copies)) copy.run(row.receipt,receiver);
      } else {
        // A removed session must not receive a stale input if its ID later returns.
        cancel.run(row.receipt);
      }
      forget.run(row.receipt);
    }
    changed?.(account);
  }
  return {read,enqueue,observe,cleanup:()=>sweep.run(now())};
}
module.exports={studioDirectory};
