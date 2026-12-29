'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createStudioMaiIM}=require('./studio-maiim');

test('diagnostics link replay, history collision, auth and a failed sink without exposing data',async t=>{
  const db=openSessionSyncStore(':memory:'); t.after(()=>db.close());
  const expires=Date.now()+60000, events=[];
  const who={device:'private-device',account:'private-account',sender:'private-sender',grant_id:'private-grant',expires,
    devices:[{device_id:'private-device',im_user_id:'private-sender',grant_id:'private-grant',transport:'maiim',expires}]};
  const service=createStudioMaiIM({db,now:Date.now,json:(statusCode,body)=>({statusCode,body}),
    authorize:async h=>h,diagnostic:event=>{ events.push(event); throw Error('private-error'); }});
  const frame={ns:'maistudio.session',v:1,id:'message',kind:'result',text:'private-content',
    from:{device:who.device,session:'private-room'},to:{device:'owner',session:'inbox'},
    replyTo:'desktop-ceea03c6-df64-44b0-97d1-cdfa4bb32aae'};
  const send=async patch=>(await service.handle('send',{frame:{...frame,...patch}},who)).statusCode;
  assert.equal(await send({}),200);
  assert.equal(await send({}),200);
  assert.equal(await send({text:'private-change'}),409);
  assert.equal(await send({id:'other'}),409);
  assert.equal((await service.handle('send',{frame},{...who,grant_id:'stale'})).statusCode,403);
  await service.handle('private-op',{frame:{kind:'private-kind'}},null);
  assert.deepEqual(events.map(e=>e.reason),['history_saved','history_replay','history_id_conflict',
    'history_sequence_conflict','source_grant_changed','authorization_required']);
  assert.equal(events[0].frame,'546401b5d2a8d2a4');
  assert.equal(events[0].group,events[3].group);
  assert.ok(events[0].notice);
  assert.equal(events[3].status,409);
  assert.doesNotMatch(JSON.stringify(events),/private-|ceea03c6|"message"/);
});

test('stream correlates a committed request with a lost response and never serializes the wire',async t=>{
  const {EventEmitter}=require('node:events');
  const db=openSessionSyncStore(':memory:'); t.after(()=>db.close());
  const events=[],expires=Date.now()+60000;
  const who={device:'desk',account:'a',sender:'me',grant_id:'grant',expires,
    devices:[{device_id:'desk',im_user_id:'me',grant_id:'grant',transport:'maiim',expires}]};
  const service=createStudioMaiIM({db,now:Date.now,json:(statusCode,body)=>({statusCode,body}),
    authorize:async()=>who,diagnostic:event=>events.push(event)});
  const socket=Object.assign(new EventEmitter(),{readyState:1,terminate(){this.readyState=3;this.emit('close');}});
  t.after(()=>{if (socket.readyState===1) socket.terminate();});
  const principal={accountId:'a',loginSessionId:'grant',device:'desk',expires};
  const headers={authorization:'Bearer mi1_'+'x'.repeat(43)};
  service.stream.connect(socket,headers,principal,(_,response)=>response.type!=='response',service.handle,()=>{});
  const frame={ns:'maistudio.session',v:1,id:'private-frame',kind:'result',text:'private-content',
    from:{device:'desk',session:'private-session'},to:{device:'owner',session:'inbox'},
    replyTo:'desktop-ceea03c6-df64-44b0-97d1-cdfa4bb32aae'};
  socket.emit('message',Buffer.from(JSON.stringify({op:'studio.send',id:'message',body:{frame}})),false);
  await new Promise(resolve=>setImmediate(resolve));
  const saved=events.find(e=>e.reason==='history_saved');
  assert.equal(saved.transport,'wss');
  assert.equal(saved.request,'546401b5d2a8d2a4');
  assert.equal(events.find(e=>e.reason==='response_write_failed').request,saved.request);
  assert.doesNotMatch(JSON.stringify(events),/Bearer|private-|ceea03c6|"message"/);
});
