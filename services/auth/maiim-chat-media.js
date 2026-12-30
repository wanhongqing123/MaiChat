'use strict';
const {randomUUID}=require('node:crypto');
const {validFile}=require('./studio-maiim');

// Bind bytes and metadata to a single immutable operation. Only the message
// service resolves object ownership. Signed URLs never enter history.
function attachment(body) {
  const a=body.attachment;
  if (!a || a.kind!==body.kind || typeof a.sha256!=='string' || !/^[a-f0-9]{64}$/.test(a.sha256)) return null;
  const {kind,name,size,sha256}=a;
  if (!validFile({kind:kind==='image'?'image':'file',name,size},kind)) return null;
  const info={kind,name,size,sha256};
  if (kind==='video'||kind==='voice') {
    if (!Number.isInteger(a.duration)||a.duration<0||a.duration>86400) return null;
    info.duration=a.duration;
    if (kind==='video' && !/\.(mp4|mov|m4v)$/i.test(name)) return null;
    if (kind==='voice' && !/\.(amr|m4a|mp3|aac|wav|ogg|opus)$/i.test(name)) return null;
  }
  return info;
}

function chatMedia(db,now,storage,lifetime,groupMembers) {
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_chat_media(
    owner TEXT NOT NULL, sender TEXT NOT NULL, operation TEXT NOT NULL, digest TEXT NOT NULL,
    file TEXT UNIQUE NOT NULL, expires INTEGER NOT NULL, message TEXT, PRIMARY KEY(sender,operation));
    CREATE INDEX IF NOT EXISTS maiim_chat_media_expiry ON maiim_chat_media(expires)`);
  const insert=db.prepare('INSERT INTO maiim_chat_media VALUES(?,?,?,?,?,?,NULL)');
  const lookup=db.prepare('SELECT * FROM maiim_chat_media WHERE sender=? AND operation=?');
  const attach=db.prepare(`UPDATE maiim_chat_media SET message=?,expires=?
    WHERE file=? AND digest=? AND expires>? AND message IS NULL`);
  const read=db.prepare(`SELECT m.owner,p.payload,min(m.expires,p.expires) AS deadline FROM maiim_chat_media m JOIN maiim_pending p
    ON m.message=p.message_id WHERE m.file=? AND p.account_id=? AND p.viewer IN ('ordinary','sent')
    AND m.expires>? AND p.expires>?`);
  const expire=db.prepare('DELETE FROM maiim_chat_media WHERE expires<=?');
  const conflict=()=>({statusCode:409,body:{error:'Attachment conflict'}});
  const unavailable=()=>({statusCode:503,body:{error:'Attachment storage unavailable'}});
  return {
    sweep:()=>expire.run(now()),
    bind(file,digest,message,expires) {
      return attach.run(message,expires,file,digest,now()).changes===1;
    },
    async prepare(action,record,digest,owner,file) {
      if (!storage) return unavailable();
      const {operation,sender,attachment:info}=record;
      let slot=lookup.get(sender,operation);
      const existing=!!slot;
      if (!slot && action==='upload') {
        insert.run(owner,sender,operation,digest,randomUUID(),now()+3600000);
        slot=lookup.get(sender,operation);
      }
      if (!slot || slot.owner!==owner || slot.digest!==digest || slot.expires<=now() ||
          (action==='send' && slot.file!==file)) return conflict();
      try {
        if (action==='upload') {
          // A PUT may have completed even when its reply was lost.
          if (existing && await Promise.resolve(storage.verify(owner,slot.file,info.size)).catch(()=>false))
            return {statusCode:200,body:{file_id:slot.file,uploaded:true}};
          return {statusCode:200,body:{file_id:slot.file,...await storage.upload(owner,slot.file,info.size)}};
        }
        if (!await storage.verify(owner,file,info.size)) return conflict();
        return null;
      } catch {return unavailable();}
    },
    async download(file,account,user) {
      const row=read.get(file,account,now(),now());
      const item=row && JSON.parse(row.payload);
      // A retained history copy alone does not authorize a fresh read URL.
      if (!item || item.recalled || !item.attachment || (item.group_id && !(await groupMembers(item.group_id))?.includes(user)))
        return {statusCode:403,body:{error:'Attachment unavailable'}};
      if (!storage) return unavailable();
      try {
        const url=await storage.read(row.owner,file,row.deadline);
        if (row.deadline<=now()) return {statusCode:403,body:{error:'Attachment unavailable'}};
        return {statusCode:200,body:{attachment:item.attachment,read_url:url}};
      } catch {return unavailable();}
    }
  };
}
module.exports={attachment,chatMedia};
