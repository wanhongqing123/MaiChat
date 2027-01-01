'use strict';

// Same-account operations share the input/control receipt ledger. Long-lived
// records contain hashes and identifiers only. Tool/model data stays in the
// original short-lived mailbox, which is scoped to the requesting login.
const {createHash,randomUUID}=require('node:crypto');
const LIFE='session_lifecycle';
const fields = new Map(Object.entries({
  session_create:['workspace_path','backend'], session_delete:['target_session_id'],
  session_set_workspace:['target_session_id','workspace_path'],
  rename:['title'], get_session:[], set_model:['model','reasoningEffort'],
  get_tool_detail:['messageId','partId','field','offset','limit','detailRevision'],
  prepare_image:['messageId','partId','generation','settledAcknowledged','expectedGeneration'],
  session_task_list:['offset','limit'],
  session_task_get:['task_id','expected_revision','instruction_offset_bytes','instruction_limit_bytes'],
  session_task_create:['title','instruction','execute_at_utc_ms','repeat_interval_seconds'],
  session_task_update:['task_id','expected_revision','title','instruction','execute_at_utc_ms','repeat_interval_seconds'],
  session_task_cancel:['task_id'],
  agent_command:['name','argument'],connector_command:['name','argument'],
  steer:['turnId','text','attachments','quoteMessageId'],prompt:['text','attachments','quoteMessageId'],
  stop:['turnId'],permission:['id','decision'],answer:['id','text']
}));
const canonical = obj => JSON.stringify(obj,(_,v)=>v && typeof v==='object' && !Array.isArray(v)
  ? Object.fromEntries(Object.keys(v).sort().map(k=>[k,v[k]])) : v);
const digest = data => createHash('sha256').update(data).digest('hex');
const ok = body => ({statusCode:200,body});
const fail = (statusCode,errorCode) => ({statusCode,body:{errorCode,error:'Session operation unavailable'}});
const invalid = () => fail(400,'INVALID_OPERATION');
const changed = () => fail(409,'SESSION_REPLACED');
const conflict = () => fail(409,'REQUEST_CONFLICT');

function installActions(db) {
  for (const table of ['sync_devices','sync_sessions']) {
    if (!db.pragma('table_info('+table+')').some(c=>c.name==='invoke_epoch'))
      db.exec('ALTER TABLE '+table+' ADD COLUMN invoke_epoch TEXT');
  }
}

// The relay checks shape and routing. The owning agent is authoritative
// for live tasks, model choices, file access and connector permissions.
function validOperation(body,validId,validWorkspacePath) {
  const op=body.operation;
  if (!op || typeof op!=='object' || Array.isArray(op)) return false;
  const name=op.action, allowed=fields.get(name);
  if (!allowed || Object.keys(op).some(k=>!['action','requestId',...allowed].includes(k)) ||
      (op.requestId!==undefined && op.requestId!==body.request_id)) return false;
  const lifecycle=body.session_id===LIFE;
  if (lifecycle!==['session_create','session_delete','session_set_workspace'].includes(name)) return false;
  const connector=body.session_id.startsWith('hcx_');
  if (connector && !['connector_command','prompt','steer','stop','permission','answer','get_session','get_tool_detail'].includes(name))
    return false;
  if (!connector && ['connector_command','prompt','stop','permission','answer'].includes(name)) return false;
  if (lifecycle) {
    if (name!=='session_create' && (!validId(op.target_session_id) || op.target_session_id===LIFE)) return false;
    if ((name==='session_set_workspace' || op.workspace_path!==undefined) &&
        !validWorkspacePath(op.workspace_path)) return false;
    // Keep provider choice explicit across the lifecycle mailbox.
    return op.backend===undefined || ['host-codex','host-antigravity'].includes(op.backend);
  }
  const text=(v,max)=>typeof v==='string' && v.trim().length && Buffer.byteLength(v)<=max;
  const integer=(v,min=0)=>Number.isSafeInteger(v) && v>=min;
  if (name==='rename') return !!text(op.title,480);
  if (name==='set_model') return !!text(op.model,512) &&
    (op.reasoningEffort===undefined || typeof op.reasoningEffort==='string');
  if (name==='get_tool_detail') return validId(op.messageId) && validId(op.partId) &&
    text(op.field,64) && integer(op.offset) && integer(op.limit,1) && op.limit<=4096;
  if (name==='prepare_image') return validId(op.messageId) && validId(op.partId);
  if (name.startsWith('session_task_')) {
    if (!validId(op.requestId)) return false;
    if (!['session_task_list','session_task_create'].includes(name) && !validId(op.task_id)) return false;
    if (name==='session_task_update' && !integer(op.expected_revision,1)) return false;
    if (name==='session_task_create' && (!text(op.title,240) || !text(op.instruction,16384) ||
        !integer(op.execute_at_utc_ms,1))) return false;
    return Object.entries(op).every(([k,v])=>['action','requestId','task_id','title','instruction'].includes(k)
      ? typeof v==='string' : integer(v));
  }
  if (name.endsWith('_command')) return op.requestId===body.request_id && text(op.name,64) &&
    typeof op.argument==='string' && Buffer.byteLength(op.argument)<=16384;
  if (name==='permission') return text(op.id,128) && ['approved','denied'].includes(op.decision);
  if (name==='answer') return text(op.id,128) && text(op.text,16384);
  if (name==='stop') return validId(op.turnId);
  if (name==='steer' || name==='prompt') {
    if (connector && op.quoteMessageId) return false;
    const refs=op.attachments;
    if (refs!==undefined && (!Array.isArray(refs) || refs.length>10 ||
        refs.some(r=>!r || Object.keys(r).length!==1 || typeof r.attachment_id!=='string' ||
          !/^[a-f0-9]{8}(-[a-f0-9]{4}){3}-[a-f0-9]{12}$/.test(r.attachment_id)))) return false;
    return (name==='prompt' || validId(op.turnId)) && typeof op.text==='string' &&
      Buffer.byteLength(op.text)<=16384 && (!!op.text.trim() || refs?.length>0) &&
      (op.quoteMessageId===undefined || op.quoteMessageId==='' || validId(op.quoteMessageId));
  }
  return true;
}

function actions({db,device,senderDevice,now,wake,validId,validWorkspacePath,onlineMs,lifetimeMs,attachmentMs,
                  maxPending,capacity,inFlight,reserve,lookup,enqueue,ack,record,delivered,maxOpen}) {
  const room=db.prepare(`SELECT invoke_epoch,turn_id,busy FROM sync_sessions
    WHERE account_id=? AND slot=? AND login_session_id=? AND session_id=?`);
  const byInput=db.prepare(`SELECT * FROM maiim_session_receipts WHERE envelope_id=? AND operation LIKE 'invoke:%'`);
  const readResult=db.prepare(`SELECT payload FROM sync_envelopes WHERE id=? AND acked_at IS NULL AND expires_at>?`);
  function current(row,allowDeleted) {
    const peer=device.get(row.account_id,row.owner_slot);
    if (!peer?.invoke_epoch || peer.login_session_id!==row.owner_login) return false;
    if (row.operation==='invoke:session_create') return peer.invoke_epoch===row.epoch;
    // Successful deletion may unpublish the room before the owner reports it.
    // The original envelope and device login remain mandatory even then.
    if (allowDeleted && row.operation==='invoke:session_delete') return true;
    const id=row.session_id===LIFE?row.target_id:row.session_id;
    return room.get(row.account_id,row.owner_slot,row.owner_login,id)?.invoke_epoch===row.epoch;
  }
  function snapshot(row) {
    const saved=row.result?JSON.parse(row.result):{};
    const temp=row.result_id && readResult.get(row.result_id,now());
    const needsBody=['get_session','get_tool_detail','session_task_list','session_task_get',
      'agent_command','connector_command','prepare_image'].includes(row.operation.slice(7));
    const result=temp?JSON.parse(temp.payload).result:needsBody?undefined:saved.summary;
    const state=row.state==='accepted' && row.reserve_until<=now()?'unknown':row.state;
    return {id:row.envelope_id,request_id:row.request_id,action:row.operation.slice(7),state,
      ...(result?{result}:{})};
  }
  const submit=db.transaction((principal,body,query)=>{
    const {accountId,slot,loginSessionId}=principal;
    if (!validId(body.request_id,96) || !validId(body.session_id) || !validId(body.invoke_epoch) ||
        !validId(body.to_slot) || !validId(body.to_login_session_id) || slot===body.to_slot ||
        Object.keys(body).some(k=>!['request_id','session_id','invoke_epoch','to_slot','to_login_session_id','operation'].includes(k)))
      return invalid();
    const sender=senderDevice(principal,slot);
    if (!sender?.invoke_epoch || sender.login_session_id!==loginSessionId) return changed();
    const prior=lookup.get(accountId,slot,loginSessionId,body.request_id);
    if (!query && !validOperation(body,validId,validWorkspacePath)) return invalid();
    const payload=query?'':canonical(body.operation);
    if (Buffer.byteLength(payload)>65536) return invalid();
    if (prior) {
      if (!prior.operation.startsWith('invoke:') || prior.sender_device!==sender.device_id ||
          prior.epoch!==body.invoke_epoch || prior.owner_slot!==body.to_slot ||
          prior.owner_login!==body.to_login_session_id || prior.session_id!==body.session_id ||
          (!query && prior.content_hash!==digest(payload))) return conflict();
      if (prior.state==='retired' || !current(prior,true)) return changed();
      const saved=snapshot(prior);
      if (!query && saved.state==='applied' && !saved.result) return fail(410,'RESULT_EXPIRED');
      return ok({...saved,duplicate:true});
    }
    if (query) return ok({state:'unknown',request_id:body.request_id});
    const op=body.operation;
    const row={account_id:accountId,owner_slot:body.to_slot,owner_login:body.to_login_session_id,
      epoch:body.invoke_epoch,session_id:body.session_id,operation:'invoke:'+op.action,target_id:op.target_session_id || ''};
    if (!current(row,false)) return changed();
    const timestamp=now();
    if (device.get(accountId,body.to_slot).last_seen<=timestamp-onlineMs) return fail(409,'OWNER_OFFLINE');
    if (['steer','stop'].includes(op.action)) {
      const live=room.get(accountId,body.to_slot,body.to_login_session_id,body.session_id);
      if (!live?.busy || live.turn_id!==op.turnId) return fail(409,'CONTROL_STALE');
    }
    if (capacity.get(accountId,body.to_slot,body.to_login_session_id).n>=maxPending ||
        inFlight.get(accountId,slot,loginSessionId,timestamp).n>=maxOpen) return fail(429,'QUEUE_FULL');
    const expires=timestamp+(op.attachments?.length?attachmentMs:lifetimeMs);
    const id=enqueue.run(accountId,body.to_slot,body.to_login_session_id,slot,loginSessionId,randomUUID(),
      body.session_id,'session.invoke',payload,timestamp,expires,0).lastInsertRowid;
    reserve.run(accountId,slot,loginSessionId,sender.device_id,body.request_id,body.to_slot,body.to_login_session_id,
      body.session_id,body.invoke_epoch,id,digest(payload),timestamp,expires,row.operation,row.target_id);
    return ok({id,request_id:body.request_id,state:'accepted'});
  });
  const resolve=db.transaction((principal,body)=>{
    if (!Number.isSafeInteger(body.input_id) || !validId(body.request_id,96) ||
        typeof body.result?.ok!=='boolean' || Object.keys(body).some(k=>!['input_id','request_id','invoke_epoch','result'].includes(k)))
      return invalid();
    const row=byInput.get(body.input_id);
    if (!row || row.account_id!==principal.accountId || row.owner_slot!==principal.slot ||
        row.owner_login!==principal.loginSessionId || row.epoch!==body.invoke_epoch ||
        row.request_id!==body.request_id || row.state==='retired' || !current(row,true)) return changed();
    const sender=senderDevice(principal,row.sender_slot);
    if (sender?.login_session_id!==row.sender_login || sender.device_id!==row.sender_device) return changed();
    const value=body.result, name=row.operation.slice(7);
    if (value.requestId!==undefined && value.requestId!==row.request_id) return conflict();
    if (value.ok && (value.unknown===true || value.delivery_unknown===true)) return conflict();
    if (row.session_id!==LIFE && value.ok &&
        ((value.session_id!==undefined && value.session_id!==row.session_id) ||
         (value.sessionId!==undefined && value.sessionId!==row.session_id))) return conflict();
    if (value.ok && row.session_id===LIFE && (!validId(value.session_id) ||
        (row.target_id && value.session_id!==row.target_id))) return conflict();
    if (value.ok && ['steer','prompt'].includes(name) && !validId(value.user_message_id)) return conflict();
    if (value.ok && name==='answer' && !validId(value.question_id)) return conflict();
    const encoded=canonical(value);
    if (Buffer.byteLength(encoded)>792*1024) return fail(413,'RESULT_TOO_LARGE');
    const hash=digest(encoded);
    if (row.state!=='accepted')
      return JSON.parse(row.result).hash===hash?ok({state:row.state,duplicate:true}):conflict();
    if (!delivered.get(row.envelope_id,now())) return changed();
    const state=value.ok?'applied':value.delivery_unknown || value.unknown?'unknown':'rejected';
    // Never turn a digest into a fabricated successful data read. Only
    // lifecycle/ordinary mutation acknowledgements are replayable as-is.
    const summary={ok:value.ok};
    if (value.ok && row.session_id===LIFE) summary.session_id=value.session_id;
    if (value.ok && ['steer','prompt'].includes(name)) summary.user_message_id=value.user_message_id;
    if (state==='unknown') summary.delivery_unknown=true;
    const timestamp=now(), until=timestamp+lifetimeMs;
    const packet={request_id:row.request_id,action:name,result:value,invoke_epoch:principal.originalEpoch||row.epoch};
    const output=enqueue.run(row.account_id,row.sender_slot,row.sender_login,row.owner_slot,row.owner_login,
      randomUUID(),row.session_id,'session.result',JSON.stringify(packet),timestamp,until,2).lastInsertRowid;
    record.run(state,JSON.stringify({hash,summary}),output,until,row.envelope_id);
    ack.run(timestamp,row.envelope_id);
    return ok({state,notify:row});
  });
  function handle(op,principal,body) {
    const response=op==='session.resolve'?resolve(principal,body):submit(principal,body,op==='session.lookup');
    if (response.body.notify) {
      const row=response.body.notify;
      delete response.body.notify;
      wake(row.account_id,row.sender_slot,row.sender_login);
    } else if (op==='session.invoke' && response.statusCode===200 && !response.body.duplicate)
      wake(principal.accountId,body.to_slot,body.to_login_session_id);
    return response;
  }
  return {handle,delivery:id=>byInput.get(id)};
}
module.exports={installActions,actions};
