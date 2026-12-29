'use strict';
// Same diagnostic fingerprint as MaiIM.cpp and MaiStudio. Only opaque
// operation IDs qualify. Never use these short tags for routing or authority.
function tag(id) {
  if (typeof id!=='string' || !/^[A-Za-z0-9_:@.-]{1,96}$/.test(id)) return;
  let h=14695981039346656037n;
  for (const c of id) h=BigInt.asUintN(64,(h^BigInt(c.charCodeAt(0)))*1099511628211n);
  return h.toString(16).padStart(16,'0');
}
const operations=new Set(['roster','poll','ack','defer','send','upload','download','detail-reply',
  'detail','history','directory','enqueue']);
const kinds=new Set(['input','list','changed','end','session','receipt','progress','result','error','attachment']);
const output=event=>console.error(JSON.stringify(event));
// Fields are constructed here or from fixed internal reason codes. No
// exception strings, wire objects, headers, paths or addresses are serialized.
function emit(fields,sink=output) {
  try { sink({component:'maiim.server',time_ms:Date.now(),...fields}); }
  catch { /* Diagnostic output cannot turn a committed delivery into a retry. */ }
}
function request(op,b,connection) {
  const frame=b?.frame;
  return {lane:'studio',op:operations.has(op)?op:'unknown',transport:connection?.transport||'http',
    request:connection?.request,queue_ms:connection?.queue_ms,frame:tag(frame?.id),group:tag(frame?.replyTo),
    kind:kinds.has(frame?.kind)?frame.kind:undefined};
}
// Both business lanes share the same exception and timing boundary, including
// authorization failures. The ordinary IM lane uses operation and delivery_id.
function chat(op,body) {
  const event={lane:'chat',op:operations.has(op)?op:'unknown',frame:tag(body?.operation)};
  if (op==='send'||op==='upload') event.scope=body?.group_id?'group':'direct';
  if (['ack','defer'].includes(op) && Array.isArray(body?.ids)) event.items=body.ids.slice(0,32).map(tag);
  return event;
}
async function observe(event,dispatch,sink) {
  const start=performance.now();
  let response;
  try {
    response=await dispatch(event);
    return response;
  } catch (error) {
    event.reason=error?.code==='AUTH_UNAVAILABLE'?'authority_unavailable':
      error?.code==='SQLITE_BUSY'?'database_busy':'handler_exception';
    event.status=error?.code==='AUTH_UNAVAILABLE'?503:500;
    throw error;
  } finally {
    try { finish(event,response,start,sink); } catch { /* Preserve dispatch outcome. */ }
  }
}
function finish(event,response,start,sink) {
  const status=response?.statusCode??response?.status??event.status??500;
  const ms=Math.round(performance.now()-start);
  const body=response?.body;
  if (status===200) {
    const rows=event.op==='history' && event.lane==='studio'?body?.rows:event.op==='poll'?body?.messages:null;
    if (Array.isArray(rows)) {
      event.count=rows.length;
      event.more=body.more===true;
      if (!rows.length && !event.more && !event.filtered && !body.detail_request && ms<1000) return;
      const page=rows.slice(0,32);
      if (event.op==='history') event.items=page.map(row=>tag(row?.turnId));
      else {
        // A fanout copy has a receiver-specific delivery ID. Retain the
        // parallel frame tags so one send can be followed through its ACKs.
        event.items=page.map(row=>tag(row?.delivery_id??row?.id));
        event.frames=page.map(row=>tag(event.lane==='studio'?row?.frame?.id:row?.operation));
      }
    }
    if (['roster','unknown'].includes(event.op) && ms<1000) return;
    if (event.op==='directory') event.count=body?.studios?.length;
    if (event.op==='send'||event.op==='enqueue'||event.op==='upload')
      event.receipt=tag(body?.id??body?.accepted_id);
  }
  const fallback={400:'invalid_request',401:'authorization_required',403:'route_unavailable',
    404:'not_found',409:'conflict',429:'quota',503:'storage_unavailable'};
  emit({...event,status,ms,reason:event.reason||fallback[status]||(status===200?'ok':'service_error')},sink);
}
module.exports={tag,emit,request,chat,observe};
