'use strict';

// Both inbox and sender copy use the shared delivery store. A transport ACK
// only suppresses redelivery for one login. Read markers belong to the user.
// Opaque message IDs always resolve inside the current account and room.
const {randomUUID}=require('node:crypto');
function chatHistory(db, now, groups) {
  db.exec(`CREATE INDEX IF NOT EXISTS maiim_chat_history ON maiim_pending(account_id,room,viewer);
    CREATE TABLE IF NOT EXISTS maiim_chat_reads(
      reader TEXT NOT NULL, message TEXT NOT NULL, at INTEGER NOT NULL, expires INTEGER NOT NULL,
      PRIMARY KEY(reader,message));
    CREATE INDEX IF NOT EXISTS maiim_chat_seen ON maiim_chat_reads(message,expires);
    CREATE INDEX IF NOT EXISTS maiim_chat_old_reads ON maiim_chat_reads(expires)`);
  const scope = "account_id=@account AND viewer IN ('ordinary','sent') AND expires>@at";
  const locate=db.prepare(`SELECT rowid AS pos,payload FROM maiim_pending WHERE ${scope}
    AND room=@room AND message_id=@id`);
  const page=db.prepare(`SELECT payload FROM maiim_pending WHERE ${scope} AND room=@room
    AND (@pos IS NULL OR rowid<@pos) ORDER BY rowid DESC LIMIT @limit`);
  const seen=db.prepare(`INSERT OR IGNORE INTO maiim_chat_reads(reader,message,at,expires)
    SELECT account_id,message_id,@at,expires FROM maiim_pending WHERE ${scope}
    AND viewer='ordinary' AND room=@room AND rowid<=@pos`);
  const unread=db.prepare(`SELECT room,COUNT(*) AS n FROM maiim_pending WHERE ${scope}
    AND viewer='ordinary' AND revision>=0 AND NOT EXISTS (SELECT 1 FROM maiim_chat_reads
    WHERE reader=@account AND message=message_id) GROUP BY room`);
  const list=db.prepare(`WITH threads AS (SELECT room,MAX(rowid) AS last,
    SUM(CASE WHEN viewer='ordinary' AND revision>=0 AND NOT EXISTS (SELECT 1 FROM maiim_chat_reads
      WHERE reader=@account AND message=message_id) THEN 1 ELSE 0 END) AS unread
    FROM maiim_pending WHERE ${scope} GROUP BY room)
    SELECT p.payload,t.room,t.unread,COALESCE(s.pinned,0) AS pinned,COALESCE(s.muted,0) AS muted
    FROM threads t JOIN maiim_pending p ON p.rowid=t.last
    LEFT JOIN maiim_chat_settings s ON s.owner=@user AND s.room=t.room
    WHERE (@pos IS NULL OR COALESCE(s.pinned,0)<@pin OR (COALESCE(s.pinned,0)=@pin AND t.last<@pos))
    ORDER BY pinned DESC,t.last DESC LIMIT @limit`);
  const anchor=db.prepare(`SELECT rowid AS pos,room FROM maiim_pending WHERE ${scope} AND message_id=@id`);
  const setting=db.prepare('SELECT pinned FROM maiim_chat_settings WHERE owner=? AND room=?');
  const count=db.prepare(`SELECT count(*) AS read_count,MAX(at) AS read_at FROM maiim_chat_reads
    WHERE message=? AND expires>?`);
  const sent=db.prepare(`SELECT room FROM maiim_pending WHERE ${scope} AND viewer='sent' AND message_id=@id`);
  const find=db.prepare(`SELECT room,payload FROM maiim_pending WHERE ${scope} AND message_id=@id`);
  // Only recipients who actually received this message can be listed. A
  // later addition to the group must not appear as an unread recipient.
  const audience=db.prepare(`SELECT p.account_id AS recipient,r.at AS read_at FROM maiim_pending p
    LEFT JOIN maiim_chat_reads r ON r.reader=p.account_id AND r.message=p.message_id AND r.expires>@at
    WHERE p.viewer='ordinary' AND p.room=@room AND p.message_id=@id AND p.expires>@at ORDER BY p.account_id`);
  const expire=db.prepare('DELETE FROM maiim_chat_reads WHERE expires<=?');
  const ok=body=>({statusCode:200,body});
  const bad=()=>({statusCode:400,body:{error:'Invalid conversation cursor'}});
  const allowed=async (row,user)=>!row.room.startsWith('group:') || (await groups(row.room.slice(6)))?.includes(user);
  // Preserve IDs and timeline positions, but replace each delivery ticket.
  // A delayed acknowledgement of the previous payload cannot swallow recall.
  const copies=db.prepare(`SELECT receipt,payload FROM maiim_pending
    WHERE viewer IN ('ordinary','sent') AND message_id=? AND expires>?`);
  const forget=db.prepare('DELETE FROM maiim_delivery_marks WHERE receipt=?');
  const redact=db.prepare('UPDATE maiim_pending SET payload=?,receipt=?,alert=0,revision=-1 WHERE receipt=?');
  const revoke=db.transaction((account,id,user)=>{
    if (!sent.get({account,id,at:now()})) return bad();
    const rows=copies.all(id,now());
    for (const row of rows) {
      const {sender,receiver,group_id,operation,created,kind,recalled}=JSON.parse(row.payload);
      if (sender!==user || kind==='custom') return bad();
      if (recalled) return ok({ok:true});
      if (now()-created>120000) return {statusCode:409,body:{error:'Recall expired'}};
    }
    for (const row of rows) {
      const {sender,receiver,group_id,operation,created}=JSON.parse(row.payload);
      const payload=JSON.stringify({sender,receiver,group_id,operation,id,created,
        kind:'text',content:'消息已撤回',recalled:true});
      forget.run(row.receipt);
      redact.run(payload,randomUUID(),row.receipt);
    }
    return ok({ok:true});
  });
  return {
    async recall(account,id,user) {
      const own=sent.get({account,id,at:now()});
      if (!own || !await allowed(own,user)) return {statusCode:403,body:{error:'Recall unavailable'}};
      return revoke.immediate(account,id,user);
    },
    sweep:()=>expire.run(now()),
    // Lookup is a history operation. Never return an inbox receipt, register
    // a delivery, or grant a fresh media URL just because an ID is known.
    async findMessages(ids,account,user) {
      const messages=[];
      let bytes=0;
      for (const id of ids) {
        const row=find.get({account,id,at:now()});
        if (!row || !await allowed(row,user)) continue;
        bytes+=Buffer.byteLength(row.payload);
        if (bytes>60000) return {statusCode:413,body:{error:'Request fewer messages'}};
        messages.push(JSON.parse(row.payload));
      }
      return ok({messages});
    },
    matchesQuote(account,room,quote) {
      const row=locate.get({account,room,id:quote.messageID,at:now()});
      if (!row) return false;
      const item=JSON.parse(row.payload);
      return item.sender===quote.senderID && item.kind===quote.kind;
    },
    room(action,body,account,room) {
      const args={account,room,at:now()};
      if (action==='mark-read') {
        if (typeof body.through!=='string') return bad();
        const cursor=locate.get({...args,id:body.through});
        if (!cursor) return bad();
        seen.run({...args,pos:cursor.pos});
        return ok({ok:true});
      }
      const limit=body.count ?? 20;
      if (!Number.isInteger(limit)||limit<1||limit>100) return bad();
      let pos=null;
      if (body.before!==undefined) {
        if (typeof body.before!=='string') return bad();
        pos=locate.get({...args,id:body.before})?.pos;
        if (!pos) return bad();
      }
      const messages=[];
      let total=0,more=false;
      for(const {payload} of page.iterate({...args,pos,limit:limit+1})) {
        total+=Buffer.byteLength(payload);
        if (messages.length===limit || (messages.length && total>60000)) {more=true;break;}
        messages.push(JSON.parse(payload));
      }
      return ok({messages,more,...(more?{next_cursor:messages.at(-1).id}:{})});
    },
    async unread(account,user) {
      let total=0;
      for (const row of unread.all({account,at:now()})) if (await allowed(row,user)) total+=row.n;
      return ok({unread:total});
    },
    async conversations(body,account,user) {
      const args={account,at:now()};
      const limit=body.count ?? 20;
      if (!Number.isInteger(limit)||limit<1||limit>100) return bad();
      let pos=null;
      if (body.before!==undefined) {
        if (typeof body.before!=='string') return bad();
        pos=anchor.get({...args,id:body.before})?.pos;
        if (!pos) return bad();
      }
      const pin=pos ? (setting.get(user,anchor.get({...args,id:body.before}).room)?.pinned||0) : 0;
      const rows=list.all({...args,user,pin,pos,limit:limit+1});
      const conversations=[];
      let total=0,next;
      for (const row of rows) {
        total+=Buffer.byteLength(row.payload);
        if (next && (conversations.length===limit || total>60000)) break;
        const last=JSON.parse(row.payload);
        next=last.id;
        if (!await allowed(row,user)) continue;
        conversations.push({room:row.room,unread:row.unread,last,pinned:!!row.pinned,muted:!!row.muted});
      }
      const more=!!next && next!==JSON.parse(rows.at(-1).payload).id;
      return ok({conversations,more,...(more?{next_cursor:next}:{})});
    },
    async groupReaders(id,account,user) {
      const args={account,at:now(),id};
      const source=sent.get(args);
      if (!source?.room.startsWith('group:')) return bad();
      const members=new Set(await groups(source.room.slice(6)));
      if (!members.has(user)) return bad();
      const read=[],unread=[];
      for (const row of audience.all({at:args.at,id,room:source.room})) {
        const recipient=row.recipient.slice('chat:'.length);
        if (members.has(recipient)) (row.read_at===null?unread:read).push(recipient);
      }
      return ok({id,read,unread});
    },
    async receipts(ids,account,user) {
      const at=now(),receipts=[];
      for (const id of ids) {
        const row=sent.get({account,at,id});
        if (!row || !await allowed(row,user)) return bad();
        receipts.push({id,...count.get(id,at)});
      }
      return ok({receipts});
    }
  };
}
module.exports={chatHistory};
