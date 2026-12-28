// A workstation-originated answer has no executable input. Project only
// authenticated text into an account read model, never the delivery queue.
'use strict';
const {createHash,randomUUID}=require('node:crypto');
const {matchesStudio}=require('./maiim-conversation');
const desktop=/^desktop-[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/;
const only=(obj,keys)=>Object.keys(obj).every(key=>keys.includes(key));
function paragraph(frame,key) {
  const {from,to,kind,id,replyTo,text}=frame;
  if (!desktop.test(replyTo) || to.device!=='owner' || to.session!=='inbox' ||
      from.session==='catalog' || from.device==='owner' || text.includes('\0') ||
      !only(frame,['ns','v','from','to','kind','id','replyTo','text','conversation'])) return;
  if (kind==='result') {
    const marker=/^end-final-[a-f0-9]{64}$/.test(id);
    if (id.startsWith('end-final-') && !marker) return;
    // The long result is already a paragraph. Never display its sentinel.
    return {item:id,seq:1000001,index:1,count:1,text:marker?'':text};
  }
  if (kind!=='progress') return;
  let step;
  try { step=JSON.parse(text); } catch { return; }
  if (step?.messageVersion!==1 || !key(step.id) || !only(step,
    ['messageVersion','id','sessionId','turnId','seq','created','completed','active','role','parts','fragment'])) return;
  const part=step.parts?.[0];
  if (part?.kind!=='text' || !only(part,['kind','id','text','created']) ||
      typeof part.text!=='string' || !part.text || part.text.includes('\0') ||
      [step.created,step.completed,part.created].some(v=>v!==undefined && !Number.isSafeInteger(v))) return;
  // Legacy frames may omit the optional header. Apply the exact same
  // session, turn, part, role, seq and fragment checks in either case.
  const header={ns:'mai.conversation',v:1,kind:'message',id:step.id,sessionId:from.session,
    turnId:replyTo,seq:step.seq,...(step.fragment!==undefined?{fragment:step.fragment}:{})};
  if (!matchesStudio({...frame,conversation:header})) return;
  return {item:step.id,seq:step.seq,index:step.fragment?.index??1,count:step.fragment?.count??1,text:part.text};
}

function publicHistory(db,now) {
  db.exec(`CREATE TABLE IF NOT EXISTS studio_public(
    n INTEGER PRIMARY KEY AUTOINCREMENT,account_id TEXT NOT NULL,device TEXT NOT NULL,
    im TEXT NOT NULL,grant_id TEXT NOT NULL,session TEXT NOT NULL,turn TEXT NOT NULL,
    item TEXT NOT NULL,seq INTEGER NOT NULL,part INTEGER NOT NULL,total INTEGER NOT NULL,
    body TEXT NOT NULL,message TEXT NOT NULL,digest TEXT NOT NULL,receipt TEXT NOT NULL,
    created INTEGER NOT NULL,expires INTEGER NOT NULL,position INTEGER NOT NULL,
    UNIQUE(account_id,device,grant_id,message),
    UNIQUE(account_id,device,grant_id,session,turn,seq,part));
    CREATE INDEX IF NOT EXISTS studio_public_page ON studio_public(account_id,n);
    CREATE INDEX IF NOT EXISTS studio_public_expiry ON studio_public(expires);`);
  const scope='account_id=? AND device=? AND grant_id=? AND session=? AND turn=?';
  const previous=db.prepare('SELECT receipt,digest FROM studio_public WHERE account_id=? AND device=? AND grant_id=? AND message=?');
  const first=db.prepare('SELECT n,created,expires FROM studio_public WHERE '+scope+' ORDER BY n LIMIT 1');
  const known=db.prepare('SELECT item,seq,part,total,body,receipt FROM studio_public WHERE '+scope+' AND (seq=? OR item=?)');
  const insert=db.prepare(`INSERT INTO studio_public(account_id,device,grant_id,session,turn,im,item,seq,part,total,
    body,message,digest,receipt,created,expires,position) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)`);
  const sweep=db.prepare('DELETE FROM studio_public WHERE expires<=?');
  const page=db.prepare('SELECT * FROM studio_public WHERE account_id=? AND n>? AND expires>? ORDER BY n LIMIT 33');
  const parts=db.prepare('SELECT body FROM studio_public WHERE '+scope+' AND seq=? AND n<=? AND expires>? ORDER BY part');
  function append(who,f,p,encoded,received=now(),ticket=randomUUID()) {
    const route=[who.account,who.device,who.grant_id];
    const digest=createHash('sha256').update(encoded).digest('hex');
    const prior=previous.get(...route,f.id);
    if (prior) return prior.digest===digest ? prior.receipt : null;
    const group=[...route,f.from.session,f.replyTo];
    for (const old of known.all(...group,p.seq,p.item)) {
      if (old.item!==p.item || old.seq!==p.seq || old.total!==p.count) return null;
      if (old.part===p.index) return old.body===p.text ? old.receipt : null;
    }
    // Anchor retention and turn ordering to the first arrival. A replay,
    // terminal marker or renewed grant cannot refresh the seven-day clock.
    const start=first.get(...group),created=start?.created??received,receipt=ticket;
    insert.run(...group,who.sender,p.item,p.seq,p.index,p.count,p.text,f.id,digest,receipt,
      created,created+7*86400000,start?.n??0);
    return receipt;
  }
  function read(who,after) {
    const time=now();
    // No substitution by device ID. The original IM identity and the
    // original generation must still be attested by the account process.
    const sources=(who.history_sources||[]).filter(d=>d.grant_id && d.im_user_id && d.expires>0)
      .map(d=>({deviceId:d.device_id,imUserId:d.im_user_id,grantId:d.grant_id,deviceName:d.device_name,platform:d.platform,persistent:d.persistent===1}));
    const pending=page.all(who.account,after,time),rows=[];
    let next=after,bytes=0;
    for (const r of pending.slice(0,32)) {
      if (bytes>=192*1024) break;
      next=r.n;
      const source=sources.find(d=>d.deviceId===r.device && d.grantId===r.grant_id && d.imUserId===r.im);
      if (!source || !r.body) continue;
      // Only the final arriving piece yields a row, even across page
      // boundaries. Never send incomplete text or raw workstation payloads.
      const pieces=parts.all(who.account,r.device,r.grant_id,r.session,r.turn,r.seq,r.n,time);
      if (pieces.length!==r.total) continue;
      const text=pieces.map(p=>p.body).join('');
      bytes+=Buffer.byteLength(text);
      rows.push({deviceId:r.device,imUserId:r.im,grantId:r.grant_id,session:r.session,turnId:r.turn,
        itemId:r.item,seq:r.seq,text,created:r.created,expires:r.expires,position:r.position||r.n});
    }
    return {ownerId:who.account,human:who.human,sources,rows,next,more:pending.length>0 && next<pending.at(-1).n,now:time};
  }
  return {append,read,cleanup:()=>sweep.run(now())};
}
module.exports={paragraph,publicHistory};
