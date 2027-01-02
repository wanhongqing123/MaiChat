// Both kinds of owner history share one cursor and retention policy. Desktop
// turns allow text and explicit FC1 cards. Chat turns require the exact accepted owner input.
// Neither projection is an executable frame or a delivery acknowledgement.
'use strict';
const {createHash,randomUUID}=require('node:crypto');
const {historyLifetime}=require('./maiim-delivery');
const {matchesStudio}=require('./maiim-conversation');
const desktop=/^desktop-[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/;
const only=(obj,keys)=>Object.keys(obj).every(key=>keys.includes(key));
// FC1 paths are display labels only. Never open them on the server, accept
// absolute paths, or let an input smuggle snapshot bytes into live progress.
function relative(path) {
  return typeof path==='string' && path.isWellFormed() && Buffer.byteLength(path)<=1024 &&
    !/[\\:\p{Cc}\u2028\u2029]/u.test(path) && path.split('/').every(s=>s.trim() && s!=='.' && s!=='..');
}
function validChange(p) {
  const f=p.file;
  return p.tool==='fileChange' && /^[a-f0-9]{64}$/.test(p.id) &&
    only(p,['id','kind','tool','state','created','file']) && f &&
    only(f,['path','action','additions','deletions','oldPath']) && relative(f.path) &&
    (f.oldPath===undefined || relative(f.oldPath)) &&
    ['add','update','delete','rename'].includes(f.action) &&
    [f.additions,f.deletions].every(n=>Number.isSafeInteger(n) && n>=0);
}
// Even when the optional conversation header is absent, malformed FC1 must
// not fall through to the old opaque progress forwarding path.
function claimsChange(frame) {
  if (frame.kind!=='progress') return false;
  let step;
  try { step=JSON.parse(frame.text); } catch { return false; }
  return Array.isArray(step?.parts) && step.parts.some(p=>p?.file!==undefined);
}
function paragraph(frame,key,chat=false) {
  const {from,to,kind,id,replyTo,text}=frame;
  if ((!chat && !desktop.test(replyTo)) || to.device!=='owner' || to.session!=='inbox' ||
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
  if ([step.created,step.completed,part?.created].some(v=>v!==undefined && !Number.isSafeInteger(v))) return;
  if (part?.kind==='tool' && key(part.tool)) {
    const change=part.file!==undefined;
    if (change ? !validChange(part) : !chat) return;
    const header={ns:'mai.conversation',v:1,kind:'tool',id:step.id,sessionId:from.session,
      turnId:replyTo,seq:step.seq,state:part.state};
    if (!matchesStudio({...frame,conversation:header})) return;
    // Only the display summary belongs in history. Private fields require
    // a separately authorized detail response, never arbitrary tool JSON.
    const {kind,id,tool,state,created,durationMs,exitCode}=part;
    const summary={kind,id,tool,state};
    if (change) summary.file=part.file;
    for (const [name,value] of Object.entries({created,durationMs,exitCode}))
      if (Number.isFinite(value)) summary[name]=value;
    return {item:id,seq:step.seq,index:1,count:1,kind:'tool',change,state,text:JSON.stringify({...step,parts:[summary]})};
  }
  if (part?.kind!=='text' || !only(part,['kind','id','text','created']) ||
      typeof part.text!=='string' || !part.text || part.text.includes('\0')) return;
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
  const columns=new Set(db.pragma('table_info(studio_public)').map(c=>c.name));
  for (const name of ['kind','file_id','detail','notice']) if (!columns.has(name))
    db.exec('ALTER TABLE studio_public ADD COLUMN '+name+' TEXT');
  db.exec(`CREATE UNIQUE INDEX IF NOT EXISTS studio_history_object ON studio_public(file_id) WHERE file_id IS NOT NULL;
    CREATE INDEX IF NOT EXISTS studio_history_input ON studio_public(account_id,turn) WHERE kind='input';`);
  const scope='account_id=? AND device=? AND grant_id=? AND session=? AND turn=?';
  const previous=db.prepare('SELECT receipt,digest FROM studio_public WHERE account_id=? AND device=? AND grant_id=? AND message=?');
  // The seven-day deadline belongs to the turn. Each displayed step still
  // carries its own server acceptance time.
  const first=db.prepare('SELECT n,expires FROM studio_public WHERE '+scope+' ORDER BY n LIMIT 1');
  const known=db.prepare('SELECT item,seq,part,total,body,receipt,kind FROM studio_public WHERE '+scope+' AND (seq=? OR item=?)');
  const insert=db.prepare(`INSERT INTO studio_public(account_id,device,grant_id,session,turn,im,item,seq,part,total,
    body,message,digest,receipt,created,expires,position,kind,file_id) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)`);
  const sweep=db.prepare('DELETE FROM studio_public WHERE expires<=?');
  const page=db.prepare('SELECT * FROM studio_public WHERE account_id=? AND n>? AND expires>? ORDER BY n LIMIT 33');
  // The ordinary cursor still visits every position. A cold phone can display
  // recent desktop text while thousands of older tool steps are in flight.
  db.exec('CREATE INDEX IF NOT EXISTS studio_recent_desktop ON studio_public(account_id,n) WHERE kind IS NULL');
  // Include archived FC1 text in the bounded history page, never command
  // output. project() still checks the current grant before exposing detail.
  // Only file cards can be desktop tools. Keep them in recent previews even
  // without an input row, so text cannot outrun its file changes on cold open.
  const summaryColumns=`n,device,im,grant_id,session,turn,item,seq,total,body,created,expires,position,kind,file_id,
    CASE WHEN kind='tool' AND detail IS NOT NULL THEN
      CASE WHEN json_extract(body,'$.parts[0].tool')='fileChange' THEN detail END
    END AS detail`;
  const recent=db.prepare(`SELECT ${summaryColumns} FROM studio_public
    WHERE account_id=? AND n>? AND expires>? AND (kind IS NULL OR kind!='tool' OR turn GLOB 'desktop-*')
    ORDER BY n DESC LIMIT 24`);
  const batch=db.prepare(`SELECT ${summaryColumns} FROM studio_public
    WHERE account_id=? AND n>? AND expires>? ORDER BY n LIMIT 10001`);
  const parts=db.prepare('SELECT body FROM studio_public WHERE '+scope+' AND seq=? AND n<=? AND expires>? ORDER BY part');
  function append(who,f,p,encoded,received=now(),ticket=randomUUID(),event={}) {
    // Preserve the original null contract while distinguishing a changed
    // retry from two different terminal replies sharing the same sequence.
    const reject=reason=>{ event.reason=reason;return null; };
    const route=[who.account,who.device,who.grant_id];
    const digest=createHash('sha256').update(encoded).digest('hex');
    const prior=previous.get(...route,f.id);
    if (prior) return prior.digest===digest ? prior.receipt : reject('history_id_conflict');
    const group=[...route,f.from.session,f.replyTo];
    for (const old of known.all(...group,p.seq,p.item)) {
      if (old.kind!==(p.kind??null) || old.item!==p.item || old.seq!==p.seq || old.total!==p.count)
        return reject('history_sequence_conflict');
      if (old.part===p.index) return old.body===p.text ? old.receipt : reject('history_part_conflict');
    }
    // Only order and expiry belong to the whole turn. Keep the actual
    // acceptance time of each reply, including desktop-only paragraphs.
    // A multipart reply becomes visible at the arrival of its last missing part.
    const start=first.get(...group);
    insert.run(...group,who.sender,p.item,p.seq,p.index,p.count,p.text,f.id,digest,ticket,
      received,start?.expires??(received+historyLifetime),start?.n??0,p.kind??null,p.fileId??null);
    return ticket;
  }
  // Bind to the authenticated destination at acceptance (or release from
  // the offline outbox), not to the device's current grant at read time.
  const input=db.prepare("SELECT * FROM studio_public WHERE "+scope+" AND kind='input' AND expires>?");
  const duplicate=db.prepare("SELECT receipt,digest,expires FROM studio_public WHERE account_id=? AND turn=? AND kind='input' AND expires>?");
  const object=db.prepare('SELECT * FROM studio_public WHERE account_id=? AND file_id=? AND expires>?');
  const metadata=db.prepare('SELECT metadata FROM studio_files WHERE owner=? AND id=? AND expires>?');
  const extend=db.prepare('UPDATE studio_files SET expires=? WHERE owner=? AND id=?');
  const tool=" WHERE "+scope+" AND kind='tool' AND item=? AND expires>?";
  // A live read can race the archive request. The first verified snapshot
  // wins, and the recorded summary fixes which reply schema can be stored.
  const cached=db.prepare('SELECT body,detail FROM studio_public'+tool);
  const cache=db.prepare('UPDATE studio_public SET detail=?'+tool+' AND detail IS NULL');
  function snapshot(account,q,value) {
    const args=[account,q.device,q.grant,q.session,q.turn,q.item,now()];
    const row=cached.get(...args);
    if (!row) return;
    const part=JSON.parse(row.body).parts[0];
    const change=part.tool==='fileChange' && !!part.file;
    // A declined or unsuccessful card describes intent only. Keep this
    // distinct from a missing record, which legacy command reads can have.
    if (change && part.state!=='completed') return {denied:true};
    if (!change && part.tool!=='commandExecution') return;
    if (value && !row.detail && change===(value.content!==undefined)) {
      const encoded=JSON.stringify(value);
      if (cache.run(encoded,...args).changes) row.detail=encoded;
    }
    return {change,detail:row.detail && JSON.parse(row.detail)};
  }
  function hasInput(who,frame) {
    const root=input.get(who.account,who.device,who.grant_id,frame.from.session,frame.replyTo,now());
    return !!root && root.im===who.sender;
  }
  function priorInput(account,frame,payload) {
    if (frame.kind!=='input') return;
    const old=duplicate.get(account,frame.id,now());
    if (old) return {...old,match:old.digest===createHash('sha256').update(payload).digest('hex')};
  }
  function file(account,id) { return object.get(account,id,now()); }
  function readable(who,r) {
    return who.device==='owner' && who.history_sources?.some(d=>d.expires>0 && d.grant_id===r.grant_id &&
      d.im_user_id===r.im && d.device_id===r.device);
  }
  // A desktop image has no phone input. Its own operation ID is both
  // turn and item, so it cannot become a command or attach to a nearby task.
  // Keep the original receipt beyond the lifetime of the live queue.
  const sentImage=db.prepare("SELECT receipt,digest,file_id FROM studio_public WHERE account_id=? AND device=? "+
    "AND grant_id=? AND message=? AND kind='attachment' AND turn=item AND expires>?");
  function priorImage(who,id) {
    if (!who.grant_id) return;
    return sentImage.get(who.account,who.device,who.grant_id,id,now());
  }
  const attachmentCount=db.prepare("SELECT count(*) FROM studio_public WHERE "+scope+" AND kind='attachment'").pluck();
  function record(account,target,envelope,encoded,receipt,key) {
    const {frame:f,file_id:fileId}=envelope;
    const isInput=f.kind==='input';
    const image=f.kind==='attachment' && !f.replyTo && f.to.device==='owner' &&
      f.to.session==='inbox' && envelope.attachment?.kind==='image' && key(fileId) &&
      envelope.source_grant===target?.grant_id && envelope.sender===target?.im_user_id &&
      f.from.device===target?.device_id;
    if (!target?.grant_id || !target.im_user_id || (!isInput && !image && !f.replyTo)) return;
    const device=target.device_id, session=(isInput?f.to:f.from).session;
    const turn=isInput||image?f.id:f.replyTo;
    if (session==='catalog'||turn.startsWith('desktop-')) return;
    const route=[account,device,target.grant_id,session,turn];
    const root=isInput||image?null:input.get(...route,now());
    if (!isInput && !image && root?.im!==target.im_user_id) return;
    let p={index:1,count:1,item:f.id,text:f.text,kind:f.kind,fileId};
    if (isInput) p.seq=0;
    else if (f.kind==='attachment') {
      p.seq=1000002+attachmentCount.get(...route);
    } else if (f.kind==='error') p.seq=1000001;
    else {
      const part=paragraph(f,key,true);
      if (!part || !part.text) return;
      p={...part,kind:part.kind || (f.kind==='result'?'result':'message')};
    }
    const at=now();
    const saved=append({account,device,grant_id:target.grant_id,sender:target.im_user_id},
      {from:{session},replyTo:turn,id:f.id},p,encoded,at,receipt);
    if (saved!==receipt) return;
    if (fileId) extend.run(root?.expires??at+historyLifetime,account,fileId);
    if (p.kind==='tool' && /^[a-f0-9]{64}$/.test(p.item) &&
        JSON.parse(p.text).parts[0].tool==='commandExecution')
      return {device,grant:target.grant_id,session,turn,item:p.item};
  }
  // Terminal and fragments can arrive in either order. Mark the original
  // terminal exactly once in the insertion transaction, never on history read.
  const terminal=db.prepare('SELECT n,message,receipt,body FROM studio_public WHERE '+scope+
    ' AND kind IS NULL AND seq=1000001 AND notice IS NULL AND expires>?');
  const assembled=db.prepare('SELECT total,COUNT(*) AS received FROM studio_public WHERE '+scope+
    ' AND item=? AND kind IS NULL AND expires>? GROUP BY total');
  const claimed=db.prepare("UPDATE studio_public SET notice='reserved' WHERE n=? AND notice IS NULL");
  function takeDesktopFinal(who,frame) {
    const group=[who.account,who.device,who.grant_id,frame.from.session,frame.replyTo],at=now();
    const end=terminal.get(...group,at);
    if (!end) return;
    if (!end.body) {
      const body=assembled.get(...group,end.message.slice(4),at);
      if (!body || body.total!==body.received) return;
    }
    if (claimed.run(end.n).changes) return end.receipt;
  }
  function read(who,after,chat=false,recentDesktop=false,bulk=false) {
    const time=now();
    // No substitution by device ID. The original IM identity and the
    // original generation must still be attested by the account process.
    const sources=(who.history_sources||[]).filter(d=>d.grant_id && d.im_user_id && d.expires>0)
      .map(d=>({deviceId:d.device_id,imUserId:d.im_user_id,grantId:d.grant_id,deviceName:d.device_name,platform:d.platform,persistent:d.persistent===1}));
    const pending=bulk?null:page.all(who.account,after,time),rows=[];
    let next=after,bytes=0;
    function project(r) {
      const source=sources.find(d=>d.deviceId===r.device && d.grantId===r.grant_id && d.imUserId===r.im);
      if (!source || (!r.body && !(r.kind==='input' && r.file_id)) || (r.kind && !chat)) return;
      // Only the final arriving piece yields a row, even across page
      // boundaries. Never send incomplete text or raw workstation payloads.
      let text=r.body;
      if (r.total!==1) {
        const pieces=parts.all(who.account,r.device,r.grant_id,r.session,r.turn,r.seq,r.n,time);
        if (pieces.length!==r.total) return;
        text=pieces.map(p=>p.body).join('');
      }
      const extra=r.kind?{kind:r.kind}:{};
      if (r.file_id) {
        const info=metadata.get(who.account,r.file_id,time);
        if (info) Object.assign(extra,{fileId:r.file_id,attachment:JSON.parse(info.metadata)});
      }
      if (r.detail && who.devices.some(d=>d.device_id===r.device && d.grant_id===r.grant_id &&
          d.im_user_id===r.im && d.expires>time)) {
        extra.detail={ok:true,device:r.device,grant:r.grant_id,session:r.session,turn:r.turn,item:r.item,...JSON.parse(r.detail)};
      }
      return {...extra,deviceId:r.device,imUserId:r.im,grantId:r.grant_id,session:r.session,turnId:r.turn,
        itemId:r.item,seq:r.seq,text,created:r.created,expires:r.expires,position:r.position||r.n};
    }
    // The cursor covers only the contiguous prefix, including filtered
    // records. Stop before the first unconsumed row so retries cannot skip it.
    const result={ownerId:who.account,human:who.human,sources,rows,next,more:false,now:time};
    const preview=recentDesktop && chat;
    if (bulk) {
      // Reserve room for the envelope and a possible out-of-order preview.
      const limit=12*1024*1024-96*1024-Buffer.byteLength(JSON.stringify(result));
      let visited=0, previewBoundary=after;
      for (const r of batch.iterate(who.account,after,time)) {
        if (++visited>10000) { result.more=true; break; }
        const row=project(r);
        if (row) {
          bytes+=Buffer.byteLength(JSON.stringify(row))+1;
          if (bytes>limit && rows.length) { result.more=true; break; }
          rows.push(row);
          if (rows.length===9988) previewBoundary=r.n;
        }
        next=r.n;
      }
      // Reserve preview slots only when the batch really overflowed.
      // The displaced tail will be visited by the next contiguous read.
      if (preview && result.more && rows.length>9988) {
        rows.length=9988;
        next=previewBoundary;
      }
    } else {
      for (const r of pending.slice(0,preview && pending.length>32?20:32)) {
        if (bytes>=192*1024) break;
        next=r.n;
        const row=project(r);
        if (!row) continue;
        bytes+=Buffer.byteLength(row.text)+(row.detail?Buffer.byteLength(r.detail):0);
        rows.push(row);
      }
      result.more=pending.length>0 && next<pending.at(-1).n;
    }
    result.next=next;
    if (preview && result.more) {
      // A reply without its original input cannot be rendered on a cold
      // device. Include the pair together, rechecking both grants and expiry.
      const extra=new Map();
      let remaining=64*1024;
      const slots=bulk?Math.min(12,10000-rows.length):Math.min(12,32-rows.length);
      for (const r of recent.all(who.account,next,time)) {
        if (extra.size>=slots) break;
        if (extra.has(r.n)) continue;
        const projected=project(r);
        if (!projected) continue;
        const additions=[[r.n,projected]];
        if (r.kind && r.kind!=='input' && !(r.kind==='attachment' && r.turn===r.item) &&
            !(r.kind==='tool' && desktop.test(r.turn))) {
          const root=input.get(who.account,r.device,r.grant_id,r.session,r.turn,time);
          if (!root || root.im!==r.im) continue;
          // A resume hint can start in the middle of a turn on a cold phone.
          if ((root.n>next || root.n<=after) && !extra.has(root.n)) {
            const original=project(root);
            if (!original) continue;
            additions.push([root.n,original]);
          }
        }
        const size=additions.reduce((n,[,row])=>n+Buffer.byteLength(JSON.stringify(row))+1,0);
        if (size>remaining || extra.size+additions.length>slots) continue;
        remaining-=size;
        for (const [n,row] of additions) extra.set(n,row);
      }
      for (const [,row] of [...extra].sort(([a],[b])=>a-b)) rows.push(row);
    }
    return result;
  }
  return {append,read,record,file,readable,priorInput,priorImage,snapshot,hasInput,takeDesktopFinal,cleanup:()=>sweep.run(now())};
}
module.exports={paragraph,claimsChange,publicHistory};
