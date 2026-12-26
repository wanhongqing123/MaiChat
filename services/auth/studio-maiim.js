// Studio grants are independent of ordinary login slots. Only a digest of
// each installation token is stored. No caller can select its own principal.
'use strict';
const {createHash,randomBytes,randomUUID}=require('node:crypto');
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
    studio_devices:{transport:"TEXT NOT NULL DEFAULT 'tencent'",token_hash:'TEXT',provisioned:'INTEGER NOT NULL DEFAULT 1'}
  })) {
    const present=new Set(db.pragma('table_info('+table+')').map(row=>row.name));
    for (const [column,type] of Object.entries(columns))
      if (!present.has(column)) db.exec('ALTER TABLE '+table+' ADD COLUMN '+column+' '+type);
  }
  db.exec(`
    CREATE UNIQUE INDEX IF NOT EXISTS studio_grant ON studio_devices(token_hash);
    CREATE TABLE IF NOT EXISTS studio_mail(
      seq INTEGER PRIMARY KEY, id TEXT NOT NULL UNIQUE, owner TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
      source TEXT NOT NULL, dest TEXT NOT NULL, sender TEXT NOT NULL, message TEXT NOT NULL, payload TEXT NOT NULL,
      file_id TEXT UNIQUE, expires INTEGER NOT NULL, UNIQUE(owner,source,message));
    CREATE INDEX IF NOT EXISTS studio_inbox ON studio_mail(owner,dest,seq);
    CREATE INDEX IF NOT EXISTS studio_expiry ON studio_mail(expires);
    CREATE TABLE IF NOT EXISTS studio_ack(
      id TEXT REFERENCES studio_mail(id) ON DELETE CASCADE, receiver TEXT, PRIMARY KEY(id,receiver));
    CREATE TABLE IF NOT EXISTS studio_files(
      id TEXT PRIMARY KEY, owner TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
      source TEXT NOT NULL, metadata TEXT NOT NULL, bytes INTEGER NOT NULL, expires INTEGER NOT NULL);
    CREATE INDEX IF NOT EXISTS studio_files_owner ON studio_files(owner,expires);
  `);
  const grant=db.prepare(`SELECT d.owner,d.device,d.im,d.expires,u.account_id,u.im_user_id,u.nickname
    FROM studio_devices d JOIN users u ON d.owner=u.id WHERE token_hash=? AND d.transport='maiim'
    AND d.expires>? AND u.disabled_at IS NULL`);
  const destination=db.prepare("SELECT expires FROM studio_devices WHERE owner=? AND app='maistudio' AND device=? AND transport='maiim' AND expires>?");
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
      nickname:d.nickname,receiver:'studio:'+d.device,expires:d.expires};
  }
  const mail=db.prepare('SELECT * FROM studio_mail WHERE owner=? AND source=? AND message=?');
  const pending=db.prepare(`SELECT id,sender,payload FROM studio_mail m WHERE m.owner=? AND m.dest=? AND m.expires>?
    AND NOT EXISTS(SELECT 1 FROM studio_ack a WHERE a.id=m.id AND receiver=?) ORDER BY seq LIMIT 33`);
  const confirm=db.prepare(`INSERT OR IGNORE INTO studio_ack SELECT id,? FROM studio_mail
    WHERE owner=? AND dest=? AND id=? AND expires>?`);
  const stored=db.prepare('SELECT * FROM studio_files WHERE id=? AND owner=? AND expires>?');
  const sweep=db.transaction(()=>{
    db.prepare('DELETE FROM studio_mail WHERE expires<=?').run(now());
    db.prepare('DELETE FROM studio_files WHERE expires<=?').run(now());
  });
  let nextSweep=0;
  function deliver(who,frame,payload,fileId) {
    const {owner,device,sender}=who;
    const prior=mail.get(owner,device,frame.id);
    if (prior) return prior.payload===payload ? ok({id:prior.id}):conflict();
    const target=frame.to.device==='owner'?who:destination.get(owner,frame.to.device,now());
    if (!target || target.expires<=now() || who.expires<=now()) return forbidden();
    const expires=Math.min(who.expires,target.expires,now()+3600000);
    const id=randomUUID();
    if (fileId && db.prepare('SELECT 1 FROM studio_mail WHERE file_id=?').get(fileId)) return conflict();
    db.prepare(`INSERT INTO studio_mail(id,owner,source,dest,sender,message,payload,file_id,expires)
      VALUES(?,?,?,?,?,?,?,?,?)`).run(id,owner,device,frame.to.device,sender,frame.id,payload,fileId,expires);
    return ok({id});
  }
  async function handle(op,b,session,token) {
    const who=actor(session,token);
    if (!who) return json(401,{error:'Studio authorization required'});
    if (nextSweep<=now()) { sweep(); nextSweep=now()+60000; }
    const {owner,device,receiver,account}=who;
    if (op==='roster') {
      const devices=roster(owner).filter(d=>device==='owner'||d.transport==='maiim');
      return json(200,{...(mock && device==='owner'?{mock:true}:{}),app_id:'maistudio',owner_id:account,self:who.sender,human:who.human,nickname:who.nickname||'',
        expires:who.expires,devices,peers:Object.fromEntries(devices.filter(d=>d.device_id!==device && d.transport==='maiim')
          .map(d=>[d.device_id,d.im_user_id]))});
    }
    if (op==='poll') {
      const rows=pending.all(owner,device,now(),receiver);
      return json(200,{messages:rows.slice(0,32).map(r=>({id:r.id,sender:r.sender,...JSON.parse(r.payload)})),more:rows.length>32});
    }
    if (op==='ack') {
      if (!Array.isArray(b.ids)||b.ids.length>32||!b.ids.every(key)) return invalid();
      db.transaction(()=>{for (const id of b.ids) confirm.run(receiver,owner,device,id,now());})();
      return ok();
    }
    if (op==='upload') {
      if (!validFile(b.attachment)) return invalid();
      if (!storage) return unavailable();
      const {size}=b.attachment;
      const total=db.prepare('SELECT sum(bytes) AS n FROM studio_files WHERE owner=? AND expires>?').get(owner,now()).n||0;
      if (total+size>512*1024*1024) return json(429,{error:'Studio upload quota'});
      const id=randomUUID();
      db.prepare('INSERT INTO studio_files VALUES(?,?,?,?,?,?)').run(id,owner,device,JSON.stringify(b.attachment,wireOrder),size,now()+3600000);
      try { return ok({file_id:id,...await storage.upload(account,id,size)}); }
      catch { db.prepare('DELETE FROM studio_files WHERE id=?').run(id); return unavailable(); }
    }
    if (op==='download') {
      if (!key(b.file_id)) return invalid();
      const file=stored.get(b.file_id,owner,now());
      if (!file || !db.prepare('SELECT 1 FROM studio_mail WHERE owner=? AND dest=? AND file_id=? AND expires>?')
        .get(owner,device,b.file_id,now())) return forbidden();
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
      if (!file || file.source!==device || file.metadata!==JSON.stringify(attachment,wireOrder)) return forbidden();
      try { if (!await storage.verify(account,file.id,file.bytes)) return conflict(); }
      catch { return unavailable(); }
      if (actor(session,token)?.receiver!==receiver) return forbidden();
    }
    const payload=JSON.stringify({frame,attachment,file_id:fileId},wireOrder);
    return db.transaction(()=>deliver(who,frame,payload,fileId||null)).immediate();
  }
  function issue() {
    const token='mi1_'+randomBytes(32).toString('base64url');
    return {token,digest:hash(token)};
  }
  return {issue,handle};
}
module.exports={createStudioMaiIM};
