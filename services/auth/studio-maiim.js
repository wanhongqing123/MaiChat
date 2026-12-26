// Studio grants are independent of ordinary login slots. Only a digest of
// each installation token is stored. No caller can select its own principal.
'use strict';
const {createHash,randomBytes,randomUUID}=require('node:crypto');
const {installDelivery,deliveryQueue}=require('./maiim-delivery');
const hash=value=>createHash('sha256').update(value).digest('hex');
const key=value=>typeof value==='string' && /^[A-Za-z0-9_:@.-]{1,96}$/.test(value) &&
  !['.','..','__proto__','prototype','constructor'].includes(value);
const address=value=>value && Object.keys(value).length===2 && key(value.device) && key(value.session);
const human=a=>a.device==='owner' && a.session==='inbox';
const installation=a=>!['owner','inbox','catalog'].includes(a.device);
const wireOrder=(k,v)=>v && typeof v==='object' && !Array.isArray(v)
  ? Object.fromEntries(Object.keys(v).sort().map(name=>[name,v[name]])):v;

function validFrame(f,attachment) {
  if (!f || !address(f.from) || !address(f.to) || f.ns!=='maistudio.session' || f.v!==1 ||
      !key(f.id) || typeof f.text!=='string' || !f.text.trim() || Buffer.byteLength(f.text)>8000 ||
      Buffer.byteLength(JSON.stringify(f))>10000 || (f.replyTo!==undefined && !key(f.replyTo)) ||
      ![f.from,f.to].every(a=>human(a)||installation(a))) return false;
  if (attachment && !['attachment','input'].includes(f.kind)) return false;
  if (['input','list'].includes(f.kind))
    return !human(f.to) && !f.replyTo && (f.kind==='list')===(f.to.session==='catalog');
  if (human(f.from)) return false;
  if (f.kind==='changed') return f.from.session==='catalog' && !f.replyTo;
  if (f.kind==='attachment') return !!attachment && f.from.session!=='catalog';
  if (!f.replyTo) return false;
  return f.kind==='end'?f.from.session==='catalog':
    f.from.session!=='catalog' && ['session','receipt','progress','result','error'].includes(f.kind);
}

function validFile(a) {
  return a && Object.keys(a).length===3 && ['image','file'].includes(a.kind) &&
    typeof a.name==='string' && a.name.trim()===a.name && a.name && Buffer.byteLength(a.name)<=180 &&
    !/[\\/:*?"<>|\p{Cc}\p{Cf}\u2028\u2029]/u.test(a.name) && !a.name.endsWith('.') &&
    !/^(con|aux|nul|prn|com[1-9]|lpt[1-9])(\.|$)/i.test(a.name) &&
    (a.kind!=='image' || /\.(png|jpe?g|gif|webp)$/i.test(a.name)) &&
    Number.isSafeInteger(a.size) && a.size>0 && a.size<=20*1024*1024;
}

function createStudioMaiIM({db,now,json,roster,storage,mock}) {
  // Migrate existing logins as legacy. A native grant must never be
  // mistaken for a provisioned Tencent account when switching back.
  for (const [table,columns] of Object.entries({
    studio_requests:{maiim_version:'INTEGER NOT NULL DEFAULT 0',maiim_required:'INTEGER NOT NULL DEFAULT 0'},
    studio_devices:{grant_id:'TEXT',transport:"TEXT NOT NULL DEFAULT 'tencent'",token_hash:'TEXT',provisioned:'INTEGER NOT NULL DEFAULT 1'}
  })) {
    const present=new Set(db.pragma('table_info('+table+')').map(row=>row.name));
    for (const [column,type] of Object.entries(columns))
      if (!present.has(column)) db.exec('ALTER TABLE '+table+' ADD COLUMN '+column+' '+type);
  }
  db.exec(`
    CREATE UNIQUE INDEX IF NOT EXISTS studio_grant ON studio_devices(token_hash);
    CREATE TABLE IF NOT EXISTS studio_files(
      id TEXT PRIMARY KEY, owner TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
      source TEXT NOT NULL, metadata TEXT NOT NULL, bytes INTEGER NOT NULL, expires INTEGER NOT NULL);
    CREATE INDEX IF NOT EXISTS studio_files_owner ON studio_files(owner,expires);
  `);
  // An updated login never inherits an earlier installation's command queue.
  // Keep the old source + frame ID index until expiry to answer retries.
  installDelivery(db,{fanout:true});
  const queue=deliveryQueue(db,now,{fanout:true});
  db.exec(`CREATE UNIQUE INDEX IF NOT EXISTS maiim_operation ON maiim_pending(account_id,room,message_id);
    CREATE UNIQUE INDEX IF NOT EXISTS maiim_object ON maiim_pending(json_extract(payload,'$.file_id'))
      WHERE json_extract(payload,'$.file_id') IS NOT NULL;
    UPDATE studio_devices SET grant_id=lower(hex(randomblob(16))) WHERE grant_id IS NULL;`);
  const grants=(devices,self)=>Object.fromEntries(devices.filter(d=>d.transport==='maiim' && d.device_id!==self)
    .map(d=>[d.device_id,d.grant_id]));
  const grant=db.prepare(`SELECT d.owner,d.device,d.im,d.expires,d.grant_id,u.account_id,u.im_user_id,u.nickname
    FROM studio_devices d JOIN users u ON d.owner=u.id WHERE token_hash=? AND d.transport='maiim'
    AND d.expires>? AND u.disabled_at IS NULL`);
  const destination=db.prepare("SELECT expires,grant_id FROM studio_devices WHERE owner=? AND app='maistudio' AND device=? AND transport='maiim' AND expires>?");
  const invalid=()=>json(400,{error:'Invalid Studio delivery'});
  const forbidden=()=>json(403,{error:'Studio route unavailable'});
  const unavailable=()=>json(503,{error:'Studio storage unavailable'});
  const conflict=()=>json(409,{error:'Studio delivery conflict'});
  const ok=body=>json(200,{ok:true,...body});
  function actor(session,token) {
    if (session && ['ios_phone','android_phone','tablet','mac','windows'].includes(session.device_slot))
      return {owner:session.user_id,account:session.account_id,device:'owner',sender:session.im_user_id,
        human:session.im_user_id,nickname:session.nickname,receiver:'login:'+session.id,expires:session.refresh_expires_at};
    if (!/^mi1_[a-zA-Z0-9_-]{43}$/.test(token)) return;
    const d=grant.get(hash(token),now());
    if (d) return {owner:d.owner,account:d.account_id,device:d.device,sender:d.im,human:d.im_user_id,
      nickname:d.nickname,receiver:'studio:'+d.grant_id,grant_id:d.grant_id,expires:d.expires};
  }
  const mail=db.prepare('SELECT receipt,payload FROM maiim_pending WHERE account_id=? AND room=? AND message_id=?');
  const fileUse=db.prepare("SELECT account_id,viewer,expires,receipt FROM maiim_pending WHERE json_extract(payload,'$.file_id')=?");
  const addCopies=db.prepare(`INSERT OR IGNORE INTO maiim_copies(receipt,receiver)
    SELECT ?, 'login:'||id FROM sessions WHERE user_id=? AND revoked_at IS NULL
    AND refresh_expires_at>? AND device_slot IN ('ios_phone','android_phone','tablet','mac','windows')
    AND 'login:'||id<>?`);
  // Keep the original operation key until expiry. Rotation removes access
  // to both directions, including copies, without releasing the dedup key.
  function retire(owner,device) {
    const prior=db.prepare("SELECT grant_id FROM studio_devices WHERE owner=? AND device=? AND app='maistudio'").get(owner,device);
    if (!prior?.grant_id) return;
    const viewer=inboxId(prior.grant_id);
    db.prepare(`DELETE FROM maiim_copies WHERE receipt IN
      (SELECT receipt FROM maiim_pending WHERE account_id=? AND (viewer=? OR room=?))`).run(owner,viewer,device);
    db.prepare(`UPDATE maiim_pending SET viewer='retired:'||receipt
      WHERE account_id=? AND (viewer=? OR room=?)`).run(owner,viewer,device);
  }
  const inboxId=generation=>generation?'studio:'+generation:'owner';
  // Existing installations predate grant IDs. Never execute an unversioned
  // command under a newly issued grant. Keep its immutable receipt for lookup.
  if (db.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name='studio_mail'").get()) {
    db.transaction(()=>{
      const rows=db.prepare('SELECT * FROM studio_mail WHERE expires>? ORDER BY seq').all(now());
      for (const row of rows) {
        const viewer=row.dest==='owner'?'owner':'retired:'+row.id;
        queue.publish({account:row.owner,viewer,room:row.source,message:row.message,
          payload:JSON.stringify({...JSON.parse(row.payload),sender:row.sender}),expires:row.expires,receipt:row.id});
      }
      db.exec(`INSERT OR IGNORE INTO maiim_delivery_marks(receipt,receiver,retry_at)
        SELECT a.id,a.receiver,NULL FROM studio_ack a JOIN maiim_pending p ON p.receipt=a.id;
        DELETE FROM studio_ack;
        DELETE FROM studio_mail;`);
    }).immediate();
  }
  const stored=db.prepare('SELECT * FROM studio_files WHERE id=? AND owner=? AND expires>?');
  const sweep=db.transaction(()=>{
    queue.cleanup();
    db.prepare('DELETE FROM studio_files WHERE expires<=?').run(now());
  });
  let nextSweep=0;
  function deliver(who,frame,body) {
    const {owner,device,sender}=who;
    const {attachment,file_id:fileId,target_grant:expected}=body;
    const prior=mail.get(owner,device,frame.id);
    const payload=JSON.stringify({sender,frame,attachment,file_id:fileId},wireOrder);
    if (prior) return JSON.stringify(JSON.parse(prior.payload),wireOrder)===payload ?
      ok({id:prior.receipt}):conflict();
    const target=frame.to.device==='owner'?{expires:who.expires}:destination.get(owner,frame.to.device,now());
    if (!target || target.expires<=now() || who.expires<=now()) return forbidden();
    if (expected!==undefined && expected!==target.grant_id) return conflict();
    if (fileId && fileUse.get(fileId)) return conflict();
    const expires=Math.min(who.expires,target.expires,now()+3600000);
    const id=queue.publish({account:owner,viewer:inboxId(target.grant_id),room:device,
      message:frame.id,payload,expires});
    if (device==='owner' && frame.kind==='input') addCopies.run(id,owner,now(),who.receiver);
    return ok({id});
  }
  async function handle(op,b,session,token) {
    const who=actor(session,token);
    if (!who) return json(401,{error:'Studio authorization required'});
    if (nextSweep<=now()) { sweep(); nextSweep=now()+60000; }
    const {owner,device,receiver,account}=who;
    const address={account:owner,viewer:inboxId(who.grant_id),receiver};
    if (op==='roster') {
      const devices=roster(owner).filter(d=>device==='owner'||d.transport==='maiim');
      return json(200,{...(mock && device==='owner'?{mock:true}:{}),app_id:'maistudio',owner_id:account,self:who.sender,human:who.human,nickname:who.nickname||'',
        expires:who.expires,delivery_version:2,grant_id:who.grant_id,grants:grants(devices,device),devices,peers:Object.fromEntries(devices.filter(d=>d.device_id!==device && d.transport==='maiim')
          .map(d=>[d.device_id,d.im_user_id]))});
    }
    if (op==='poll') {
      if (b.after!==undefined && !key(b.after)) return invalid();
      const {rows,more,next}=queue.page(address,{after:b.after,limit:32,copies:device==='owner' && b.sync_inputs===true});
      return json(200,{messages:rows.map(row=>{
        const item={id:row.receipt,...JSON.parse(row.payload)};
        if (row.viewer!==address.viewer) {
          item.projection=true;
          item.target_grant=row.viewer.slice('studio:'.length);
        } else if (device==='owner') {
          item.source_grant=destination.get(owner,item.frame.from.device,now())?.grant_id;
        }
        return item;
      }),more,
        ...(next?{next_cursor:next}:{}),delivery_version:2});
    }
    if (op==='ack' || op==='defer') {
      if (!Array.isArray(b.ids)||b.ids.length>32||!b.ids.every(key)) return invalid();
      const delay=op==='defer'?b.delay_ms:0;
      if (op==='defer' && (!Number.isSafeInteger(delay)||delay<1000||delay>60000)) return invalid();
      queue.confirm(address,b.ids,delay);
      return ok();
    }
    if (op==='upload') {
      if (!validFile(b.attachment)) return invalid();
      // An immutable frame ID survives an app restart. Resolve an accepted
      // retry before allocating a second object or charging quota again.
      if (b.frame!==undefined) {
        const frame=b.frame;
        if (!validFrame(frame,b.attachment) || frame.from.device!==device || frame.to.device===device)
          return invalid();
        const prior=mail.get(owner,device,frame.id);
        if (prior) {
          const sent=JSON.parse(prior.payload);
          if (!sent.file_id || JSON.stringify([frame,b.attachment],wireOrder)!==
              JSON.stringify([sent.frame,sent.attachment],wireOrder)) return conflict();
          return ok({accepted_id:prior.receipt});
        }
        if (frame.to.device!=='owner') {
          const target=destination.get(owner,frame.to.device,now());
          if (!target) return forbidden();
          if (b.target_grant!==undefined && b.target_grant!==target.grant_id) return conflict();
        }
      }
      if (!storage) return unavailable();
      const {size}=b.attachment;
      const total=db.prepare('SELECT sum(bytes) AS n FROM studio_files WHERE owner=? AND expires>?').get(owner,now()).n||0;
      if (total+size>512*1024*1024) return json(429,{error:'Studio upload quota'});
      const id=randomUUID();
      db.prepare('INSERT INTO studio_files VALUES(?,?,?,?,?,?)').run(id,owner,who.grant_id?receiver:device,JSON.stringify(b.attachment,wireOrder),size,now()+3600000);
      try { return ok({file_id:id,...await storage.upload(account,id,size)}); }
      catch { db.prepare('DELETE FROM studio_files WHERE id=?').run(id); return unavailable(); }
    }
    if (op==='download') {
      if (!key(b.file_id)) return invalid();
      const file=stored.get(b.file_id,owner,now());
      const use=fileUse.get(b.file_id);
      if (!file || !use || use.account_id!==owner || use.expires<=now()) return forbidden();
      if (use.viewer!==address.viewer && !db.prepare('SELECT 1 FROM maiim_copies WHERE receipt=? AND receiver=?')
          .get(use.receipt,receiver)) return forbidden();
      try { return ok({attachment:JSON.parse(file.metadata),read_url:await storage.read(account,file.id)}); }
      catch { return unavailable(); }
    }
    if (op!=='send') return json(404,{error:'Not found'});
    const {frame,attachment,file_id:fileId}=b;
    if (!validFrame(frame,attachment) || (attachment!==undefined)!==(fileId!==undefined)) return invalid();
    if (frame.from.device!==device || frame.to.device===device) return forbidden();
    if (attachment!==undefined) {
      if (!validFile(attachment)||!key(fileId)) return invalid();
      const file=stored.get(fileId,owner,now());
      if (!file || file.source!==(who.grant_id?receiver:device) || file.metadata!==JSON.stringify(attachment,wireOrder)) return forbidden();
      try { if (!await storage.verify(account,file.id,file.bytes)) return conflict(); }
      catch { return unavailable(); }
      if (actor(session,token)?.receiver!==receiver) return forbidden();
    }
    return db.transaction(()=>deliver(who,frame,b)).immediate();
  }
  function issue() {
    const token='mi1_'+randomBytes(32).toString('base64url');
    return {token,digest:hash(token)};
  }
  return {issue,handle,grants,retire};
}
module.exports={createStudioMaiIM};
