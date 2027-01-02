// Message-side adapter for the Studio wire format. All account and grant
// data comes from the account service, never from caller-supplied addresses.
'use strict';
const logs=require('./maiim-diagnostics');
const {randomUUID,createHash}=require('node:crypto');
const {paragraph,claimsChange,publicHistory}=require('./studio-public');
const {matchesStudio}=require('./maiim-conversation');
const {installDelivery,deliveryQueue}=require('./maiim-delivery');
const key=value=>typeof value==='string' && /^[A-Za-z0-9_:@.-]{1,96}$/.test(value) &&
  !['.','..','__proto__','prototype','constructor'].includes(value);
const address=value=>value && Object.keys(value).length===2 && key(value.device) && key(value.session);
const human=a=>a.device==='owner' && a.session==='inbox';
const installation=a=>!['owner','inbox','catalog'].includes(a.device);
const wireOrder=(k,v)=>v && typeof v==='object' && !Array.isArray(v)
  ? Object.fromEntries(Object.keys(v).sort().map(name=>[name,v[name]])):v;

function validFrame(f,attachment) {
  // Only an authenticated input with verified attachment metadata may omit
  // its caption. Send/enqueue also verify the uploaded object before delivery.
  const bare=f?.kind==='input' && f.text==='' && f.from && human(f.from) && validFile(attachment);
  if (!f || !address(f.from) || !address(f.to) || f.ns!=='maistudio.session' || f.v!==1 ||
      !key(f.id) || typeof f.text!=='string' || (!bare && !f.text.trim()) || Buffer.byteLength(f.text)>8000 ||
      Buffer.byteLength(JSON.stringify(f))>10000 || (f.replyTo!==undefined && !key(f.replyTo)) ||
      ![f.from,f.to].every(a=>human(a)||installation(a))) return false;
  // A decision is a typed owner control, never an input, history entry,
  // attachment, model prompt or offline outbox item.
  if (f.kind==='approval_decision') return !attachment && human(f.from) && installation(f.to) &&
    f.to.session!=='catalog' && key(f.replyTo) && !f.replyTo.startsWith('desktop-') &&
    typeof f.approvalId==='string' && /^[a-f0-9]{8}-(?:[a-f0-9]{4}-){3}[a-f0-9]{12}$/.test(f.approvalId) &&
    ['allow_once','deny'].includes(f.text) && Object.keys(f).length===9;
  if (f.approvalId!==undefined || !matchesStudio(f)) return false;
  // A reserved reply cannot be paired to a user-created task, even offline.
  if (f.kind==='input' && f.id.startsWith('desktop-')) return false;
  if (f.replyTo?.startsWith('desktop-')) return !attachment && !!paragraph(f,key);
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

// Mail and APNs have separate eligibility. Only a final AI reply
// is an alert. Receipts, controls, errors, attachments and steps are silent.
function studioAlert(frame) {
  return frame.to.device==='owner' && frame.kind==='result';
}

// The signer sees only a private binary object. Enforce the tighter
// image/voice limit before issuing a ticket, including Studio v1 recordings.
function validFile(a, messageKind) {
  return a && Object.keys(a).length===3 && ['image','file'].includes(a.kind) &&
    typeof a.name==='string' && a.name.trim()===a.name && a.name && Buffer.byteLength(a.name)<=180 &&
    !/[\\/:*?"<>|\p{Cc}\p{Cf}\u2028\u2029]/u.test(a.name) && !a.name.endsWith('.') &&
    !/^(con|aux|nul|prn|com[1-9]|lpt[1-9])(\.|$)/i.test(a.name) &&
    (a.kind!=='image' || /\.(png|jpe?g|gif|webp)$/i.test(a.name)) &&
    Number.isSafeInteger(a.size) && a.size>0 && a.size<=(a.kind==='image'||messageKind==='voice'||
      /^studio-voice-[1-9][0-9]{0,3}s[.]m4a$/.test(a.name)?28:100)*1024*1024;
}

function createStudioMaiIM({db,now,json,authorize,storage,onDirectory,diagnostic}) {
  db.exec(`
    CREATE TABLE IF NOT EXISTS studio_files(
      id TEXT PRIMARY KEY, owner TEXT NOT NULL,
      source TEXT NOT NULL, metadata TEXT NOT NULL, bytes INTEGER NOT NULL, expires INTEGER NOT NULL);
    CREATE INDEX IF NOT EXISTS studio_files_expiry ON studio_files(expires);
    CREATE INDEX IF NOT EXISTS studio_files_owner ON studio_files(owner,expires);
  `);
  // An updated login never inherits an earlier installation's command queue.
  // Keep the old source + frame ID index until expiry to answer retries.
  installDelivery(db,{fanout:true});
  const queue=deliveryQueue(db,now,{fanout:true});
  const history=publicHistory(db,now);
  const channel=require('./studio-stream').studioStream({authorize,now,db,diagnostic});
  const details=require('./studio-detail').studioDetails({authorize,json,now,history,wake:channel.wake});
  const catalog=require('./studio-directory').studioDirectory(db,now,queue,onDirectory,
    (account,target,row)=>history.record(account,target,JSON.parse(row.payload),row.payload,row.receipt,key));
  // Ordinary and connector rooms have one row per receiving installation.
  // Only Studio operation keys are unique across projection recipients.
  db.exec(`CREATE UNIQUE INDEX IF NOT EXISTS maiim_studio_operation ON maiim_pending(account_id,room,message_id)
      WHERE room GLOB 'studio:*';
    CREATE UNIQUE INDEX IF NOT EXISTS maiim_studio_object ON maiim_pending(json_extract(payload,'$.file_id'))
      WHERE room GLOB 'studio:*' AND json_extract(payload,'$.file_id') IS NOT NULL;`);
  const destination=(who,id)=>who.devices.find(d=>d.device_id===id && d.transport==='maiim' && d.expires>now());
  const stream=device=>'studio:'+device;
  const invalid=()=>json(400,{error:'Invalid Studio delivery'});
  const forbidden=()=>json(403,{error:'Studio route unavailable'});
  const unavailable=()=>json(503,{error:'Studio storage unavailable'});
  const conflict=()=>json(409,{error:'Studio delivery conflict'});
  const ok=body=>json(200,{ok:true,...body});
  const mail=db.prepare('SELECT receipt,payload,expires FROM maiim_pending WHERE account_id=? AND room=? AND message_id=?');
  const fileUse=db.prepare("SELECT account_id,viewer,expires,receipt,payload FROM maiim_pending WHERE room GLOB 'studio:*' AND json_extract(payload,'$.file_id')=?");
  const copy=db.prepare('INSERT OR IGNORE INTO maiim_copies(receipt,receiver) VALUES(?,?)');
  const inboxId=generation=>generation?'studio:'+generation:'owner';
  // Bind executable input to the recipient grant and every copy/result to
  // its original workstation. Rotate by changing the directory, not by
  // letting the account process edit the message database.
  function visible(who,row,item) {
    if (who.device==='owner' && row.viewer!=='owner') {
      const target=destination(who,item.frame.to.device);
      return !!target && inboxId(target.grant_id)===row.viewer;
    }
    const source=item.frame.from.device;
    return source==='owner' || (!!item.source_grant && destination(who,source)?.grant_id===item.source_grant);
  }
  const stored=db.prepare('SELECT * FROM studio_files WHERE id=? AND owner=? AND expires>?');
  const expiredFiles=db.prepare('DELETE FROM studio_files WHERE expires<=?');
  // Before the history endpoint existed, v1 desktop replies were already
  // accepted into the short-lived owner queue. Adopt only in-flight text
  // from a live, independently attested original source. Keep the receipt,
  // never run an input, re-alert, or copy a previous installation's data.
  const pendingText=db.prepare(`SELECT room,receipt,payload,created,expires FROM maiim_pending
    WHERE account_id=? AND viewer='owner' AND room GLOB 'studio:*' AND expires>?
    AND json_extract(payload,'$.frame.replyTo') GLOB 'desktop-*' ORDER BY created,rowid`);
  const moved=db.prepare("UPDATE maiim_pending SET viewer='studio-archived',alert=0 WHERE receipt=? AND viewer='owner'");
  const adopt=db.transaction(who=>{
    const at=now();
    for (const row of pendingText.all(who.account,at)) {
      const {frame,sender,source_grant:grant,attachment,file_id}=JSON.parse(row.payload);
      if (!grant || attachment!==undefined || file_id!==undefined || row.created>at ||
          row.created<at-3600000 || !validFrame(frame) || row.room!==stream(frame.from.device)) continue;
      const device=frame.from.device, source=destination(who,device);
      if (source?.grant_id!==grant || source.im_user_id!==sender || row.expires>source.expires ||
          !who.history_sources?.some(d=>d.device_id===device && d.grant_id===grant && d.im_user_id===sender))
        continue;
      const part=paragraph(frame,key);
      if (part && !part.change && history.append({account:who.account,device,grant_id:grant,sender},frame,part,
          JSON.stringify(JSON.parse(row.payload),wireOrder),row.created,row.receipt)) moved.run(row.receipt);
    }
  });
  const sweep=()=>{channel.expirePolls();history.cleanup();return expiredFiles.run(now());};
  let nextSweep=0;
  // ACKs and queue expiry must not turn a retry into a new upload. Check
  // the same canonical payload used by the history writer, including grant.
  function imageRetry(who,body,upload) {
    const {frame,attachment}=body;
    if (!who.grant_id || frame.kind!=='attachment') return;
    const prior=history.priorImage(who,frame.id);
    if (!prior) return;
    const encoded=JSON.stringify({sender:who.sender,frame,attachment,
      file_id:upload?prior.file_id:body.file_id,source_grant:who.grant_id},wireOrder);
    if (body.target_grant!==undefined || createHash('sha256').update(encoded).digest('hex')!==prior.digest)
      return conflict();
    return ok(upload?{accepted_id:prior.receipt}:{id:prior.receipt});
  }
  function deliver(who,frame,body,event) {
    const reject=(reason,result)=>{ event.reason=reason;return result; };
    const {account:owner,device,sender}=who;
    const {attachment,file_id:fileId,target_grant:expected}=body;
    const decision=frame.kind==='approval_decision';
    if (decision) {
      const target=destination(who,frame.to.device);
      if (device!=='owner' || !target?.grant_id || expected!==target.grant_id || target.expires<=now() ||
          !history.hasInput({account:owner,device:target.device_id,grant_id:target.grant_id,sender:target.im_user_id},
            {from:frame.to,replyTo:frame.replyTo})) return reject('approval_target_changed',forbidden());
    }
    const prior=mail.get(owner,stream(device),frame.id);
    const payload=JSON.stringify({sender,frame,attachment,file_id:fileId,source_grant:who.grant_id},wireOrder);
    const desktop=frame.replyTo?.startsWith('desktop-');
    // File cards share the desktop history writer, including the no-replay
    // receipt. Only cards attached to a real owner input also enter live mail.
    if (desktop || claimsChange(frame)) {
      const part=paragraph(frame,key,!desktop);
      if (!part || (!desktop && !part.change)) return invalid();
      const source=destination(who,device);
      if (!who.grant_id || source?.grant_id!==who.grant_id || source.im_user_id!==sender || who.expires<=now())
        return reject('source_grant_changed',forbidden());
      if (!desktop && !history.hasInput(who,frame)) return forbidden();
      if (expected!==undefined) return reject('unexpected_target_grant',conflict());
      if (prior) return JSON.stringify(JSON.parse(prior.payload),wireOrder)===payload ?
        ok({id:prior.receipt}):reject('pending_id_conflict',conflict());
      const ticket=randomUUID();
      const id=history.append(who,frame,part,payload,now(),ticket,event);
      if (!id) return conflict();
      event.reason=id===ticket?'history_saved':'history_replay';
      if (part.change && id===ticket) {
        if (!desktop) queue.publish({account:owner,viewer:'owner',room:stream(device),message:frame.id,
          payload,receipt:ticket,expires:Math.min(who.expires,now()+3600000)});
        if (part.state==='completed')
          details.capture(owner,{device,grant:who.grant_id,session:frame.from.session,turn:frame.replyTo,item:part.item});
      }
      if (!desktop) return ok({id});
      // A desktop reply only has an account history row. Reserve a separate
      // opaque wake-up, never a second owner delivery or executable frame.
      const ready=id===ticket && history.takeDesktopFinal(who,frame);
      if (ready) event.notice=logs.tag(queue.publish({account:owner,viewer:'studio-notice',room:stream(device),
        message:ready,expires:Math.min(who.expires,now()+3600000),alert:2,
        payload:JSON.stringify({source_grant:who.grant_id,frame:{kind:'result',from:frame.from}})}));
      return ok({id});
    }
    if (prior) return JSON.stringify(JSON.parse(prior.payload),wireOrder)===payload ?
      ok({id:prior.receipt}):reject('pending_id_conflict',conflict());
    const accepted=imageRetry(who,body,false);
    if (accepted) return accepted;
    // Retrying after the execution queue expired must not run a saved turn twice.
    const old=history.priorInput(owner,frame,payload);
    if (old) return old.match ? ok({id:old.receipt}) : reject('input_id_conflict',conflict());
    const target=frame.to.device==='owner'?{expires:who.expires}:destination(who,frame.to.device);
    if (!target || target.expires<=now() || who.expires<=now()) return reject('destination_expired',forbidden());
    if (expected!==undefined && expected!==target.grant_id) return reject('target_grant_changed',conflict());
    if (fileId && (fileUse.get(fileId) || history.file(owner,fileId))) return reject('file_reused',conflict());
    const expires=Math.min(who.expires,target.expires,now()+(decision?60000:3600000));
    catalog.observe(who,frame);
    // Catalog discovery enqueues a list request on changed and may release
    // waiting owner inputs on end. Only wake this installation's own stream.
    if (who.grant_id && ['changed','end'].includes(frame.kind))
      queueMicrotask(()=>channel.wake(owner,who.grant_id));
    // These rows answer the relay's read-only catalog request. They have no
    // corresponding phone request and must not be fanned out a second time.
    if (target && frame.to.device==='owner' && ['session','end'].includes(frame.kind) &&
        frame.replyTo.startsWith('directory-')) return ok({id:frame.id});
    const id=queue.publish({account:owner,viewer:inboxId(target.grant_id),room:stream(device),
      message:frame.id,payload,expires,alert:who.grant_id && studioAlert(frame) ? 2 : 0});
    if ((device==='owner' && frame.kind==='input') || (who.grant_id && frame.to.device==='owner')) {
      const source=device==='owner'?target:destination(who,device);
      if (device==='owner' || (source?.grant_id===who.grant_id && source.im_user_id===sender)) {
        const query=history.record(owner,source,JSON.parse(payload),payload,id,key);
        if (query) details.capture(owner,query);
      }
    }
    if (target.grant_id) queueMicrotask(()=>channel.wake(owner,target.grant_id));
    if (device==='owner' && frame.kind==='input') for (const receiver of who.copies) copy.run(id,receiver);
    return ok({id});
  }
  async function handle(op,b,headers,connection) {
    return logs.observe(logs.request(op,b,connection),event=>dispatch(op,b,headers,connection,event),diagnostic);
  }
  async function dispatch(op,b,headers,connection,event) {
    const reject=(reason,result)=>{ event.reason=reason;return result; };
    const who=await authorize(headers);
    if (!who || who.expires<=now()) return json(401,{error:'Studio authorization required'});
    event.role=who.device==='owner'?'owner':'studio';
    if (connection && (!connection.current() || who.account!==connection.principal.accountId ||
        who.device!==connection.principal.device || who.grant_id!==connection.principal.loginSessionId))
      return reject('connection_replaced',forbidden());
    if (!b || typeof b!=='object'||Array.isArray(b)) return invalid();
    if (nextSweep<=now()) { queue.cleanup(); catalog.cleanup(); sweep(); nextSweep=now()+60000; }
    const {device,receiver,account,devices,mock}=who;
    const owner=account;
    const address={account:owner,viewer:inboxId(who.grant_id),receiver};
    if (op==='history') {
      if (device!=='owner') return forbidden();
      const after=b.after??0;
      if (!Number.isSafeInteger(after) || after<0) return invalid();
      if (after===0) adopt.immediate(who);
      // The shared socket and legacy apps retain their original page budget.
      const bulk=!connection && b.chat_version===1 && b.history_batch===1;
      return ok(history.read(who,after,b.chat_version===1,b.recent_desktop===true,bulk));
    }
    if (op==='detail') return details.read(who,b,headers);
    if (op==='detail-reply') return details.reply(who,b);
    if (op==='directory' || op==='enqueue') {
      if (device!=='owner') return forbidden();
      if (op==='directory') return ok({ownerId:account,studios:catalog.read(account)});
      const {frame,installation,attachment,file_id:fileId}=b;
      if (!validFrame(frame,attachment) || frame.kind!=='input' || !human(frame.from) || !key(installation) ||
          (attachment!==undefined)!==(fileId!==undefined)) return invalid();
      let file;
      if (attachment!==undefined) {
        // Reuse the same signed object store and size verification as the live channel.
        if (!validFile(attachment)||!key(fileId)) return invalid();
        file=stored.get(fileId,owner,now());
        if (!storage || !file || file.source!=='owner' ||
            file.metadata!==JSON.stringify(attachment,wireOrder)) return forbidden();
        try { if (!await storage.verify(account,file.id,file.bytes)) return reject('object_unverified',conflict()); }
        catch { return unavailable(); }
        const fresh=await authorize(headers);
        if (fresh?.account!==account || fresh.receiver!==receiver || fresh.sender!==who.sender ||
            fresh.device!=='owner' || fresh.expires<=now()) return forbidden();
        who.devices=fresh.devices;
      }
      return db.transaction(()=>{
        const payload=JSON.stringify({sender:who.sender,frame,attachment,file_id:fileId},wireOrder);
        const prior=mail.get(owner,stream('owner'),frame.id);
        if (prior) return prior.payload===payload ? ok({id:prior.receipt,expires:prior.expires}) : conflict();
        if (history.priorInput(owner,frame,payload) || destination(who,frame.to.device) ||
            (fileId && (fileUse.get(fileId) || history.file(owner,fileId)))) return conflict();
        const accepted=catalog.enqueue(who,frame,installation,payload,file?.expires);
        return accepted ? ok(accepted) : conflict();
      }).immediate();
    }
    if (op==='roster') {
      const others=devices.filter(d=>d.device_id!==device && d.transport==='maiim');
      // Publish only to the owner. Keep legacy transports without presence
      // data distinct from a known disconnected MaiIM installation.
      const roster=device==='owner' ? devices.map(d=>d.transport==='maiim'
        ? {...d,online:channel.online(account,d.grant_id)} : d) : devices;
      return json(200,{...(mock && device==='owner'?{mock:true}:{}),app_id:'maistudio',owner_id:account,...(device==='owner'?{history_version:1}:{}),self:who.sender,human:who.human,nickname:who.nickname||'',
        expires:who.expires,delivery_version:2,grant_id:who.grant_id,grants:Object.fromEntries(others.map(d=>[d.device_id,d.grant_id])),devices:roster,peers:Object.fromEntries(others
          .map(d=>[d.device_id,d.im_user_id]))});
    }
    if (op==='poll') {
      if (b.after!==undefined && !key(b.after)) return invalid();
      const {rows,more,next}=queue.page(address,{after:b.after,limit:32,copies:device==='owner' && b.sync_inputs===true});
      if (!connection && device!=='owner') channel.polled(account,who.grant_id);
      const query=device!=='owner' && b.detail_version===1 ? details.next(who) : null;
      return json(200,{...(query?{detail_request:query}:{}),messages:rows.flatMap(row=>{
        const item={id:row.receipt,...JSON.parse(row.payload)};
        if (!visible(who,row,item)) { event.filtered=(event.filtered||0)+1; return []; }
        if (row.viewer!==address.viewer) {
          item.projection=true;
          item.target_grant=row.viewer.slice('studio:'.length);
        }
        return [item];
      }),more,
        ...(next?{next_cursor:next}:{}),delivery_version:2});
    }
    if (op==='ack' || op==='defer') {
      if (!Array.isArray(b.ids)||b.ids.length>32||!b.ids.every(key)) return invalid();
      const delay=op==='defer'?b.delay_ms:0;
      if (op==='defer' && (!Number.isSafeInteger(delay)||delay<1000||delay>60000)) return invalid();
      event.items=b.ids.map(logs.tag);
      event.delay_ms=delay;
      event.applied=queue.confirm(address,b.ids,delay);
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
        const prior=mail.get(owner,stream(device),frame.id);
        if (prior) {
          const sent=JSON.parse(prior.payload);
          if (!sent.file_id || JSON.stringify([frame,b.attachment],wireOrder)!==
              JSON.stringify([sent.frame,sent.attachment],wireOrder)) return conflict();
          return ok({accepted_id:prior.receipt});
        }
        const accepted=imageRetry(who,b,true);
        if (accepted) return accepted;
        if (frame.to.device!=='owner') {
          const target=destination(who,frame.to.device);
          if (!target) return forbidden();
          if (b.target_grant!==undefined && b.target_grant!==target.grant_id) return reject('target_grant_changed',conflict());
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
      if (b.history===true) {
        const row=history.file(owner,b.file_id);
        if (!storage || !file || !row || !history.readable(who,row)) return forbidden();
        let url;
        try { url=await storage.read(account,file.id,Math.min(file.expires,row.expires)); } catch { return unavailable(); }
        const fresh=await authorize(headers);
        if (fresh?.account!==account || fresh.receiver!==receiver || fresh.expires<=now() ||
            file.expires<=now() || row.expires<=now() || !history.readable(fresh,row)) return forbidden();
        return ok({attachment:JSON.parse(file.metadata),read_url:url});
      }
      const use=fileUse.get(b.file_id);
      if (!file || !use || use.account_id!==owner || use.expires<=now() || !visible(who,use,JSON.parse(use.payload))) return forbidden();
      if (use.viewer!==address.viewer && !db.prepare('SELECT 1 FROM maiim_copies WHERE receipt=? AND receiver=?')
          .get(use.receipt,receiver)) return forbidden();
      const deadline=Math.min(file.expires,use.expires);
      try {
        const url=await storage.read(account,file.id,deadline);
        if (deadline<=now()) return forbidden();
        return ok({attachment:JSON.parse(file.metadata),read_url:url});
      } catch { return unavailable(); }
    }
    if (op!=='send') return json(404,{error:'Not found'});
    const {frame,attachment,file_id:fileId}=b;
    if (!validFrame(frame,attachment) || (attachment!==undefined)!==(fileId!==undefined)) return invalid();
    if (frame.from.device!==device || frame.to.device===device) return reject('sender_mismatch',forbidden());
    if (attachment!==undefined) {
      if (!validFile(attachment)||!key(fileId)) return invalid();
      const file=stored.get(fileId,owner,now());
      if (!file || file.source!==(who.grant_id?receiver:device) || file.metadata!==JSON.stringify(attachment,wireOrder))
        return reject('attachment_binding',forbidden());
      try { if (!await storage.verify(account,file.id,file.bytes)) return reject('object_unverified',conflict()); }
      catch { return unavailable(); }
      const fresh=await authorize(headers);
      if (fresh?.receiver!==receiver || fresh?.account!==account || (connection && !connection.current()))
        return reject('grant_changed_during_verify',forbidden());
      who.devices=fresh.devices;
    }
    return db.transaction(()=>deliver(who,frame,b,event)).immediate();
  }
  return {handle,sweep,directory:catalog.read,stream:channel};
}
module.exports={createStudioMaiIM,validFile};
