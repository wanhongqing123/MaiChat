'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');

const {mkdtempSync,rmSync}=require('node:fs');
const {join}=require('node:path');
const {tmpdir}=require('node:os');

async function fixture(t) {
  const tmp=mkdtempSync(join(tmpdir(),'maiim-action-'));
  let clock=1800000000000, db, service;
  function restart() {
    db?.close();
    db=openSessionSyncStore(join(tmp,'actions.sqlite'));
    service=createSessionSyncService({db,now:()=>clock,authorize:async ({slot})=>({
      accountId:'a',slot,loginSessionId:slot+'Login'
    })});
  }
  restart();
  t.after(()=>{db.close();rmSync(tmp,{recursive:true,force:true});});
  const call=(slot,op,body={})=>service.handle({method:['sessions','poll'].includes(op)?'GET':'POST',
    path:'/v1/session-sync/'+op,body,headers:{slot}});
  const phone=(...args)=>call('ios_phone',...args), host=(...args)=>call('mac',...args);
  const presence=(ids=['room','hcx_test'],device='desktop')=>host('presence',{
    device_id:device,name:'mac',maiim_version:1,maiim_actions:1,
    sessions:ids.map(id=>({id,title:'Test',updated_at:1,busy:id==='room',turnId:id==='room'?'t':''}))
  });
  await presence();
  await phone('presence',{device_id:'phone',name:'ios',maiim_version:1,maiim_actions:1,sessions:[]});
  const dir=(await phone('sessions')).body;
  const device=dir.devices.find(d=>d.device_slot==='mac');
  assert.ok(device.invoke_epoch);
  const route=(room,id)=>({request_id:id,to_slot:'mac',to_login_session_id:'macLogin',
    session_id:room||'session_lifecycle',
    invoke_epoch:room?dir.sessions.find(row=>row.id===room).invoke_epoch:device.invoke_epoch});
  const invoke=(target,operation)=>phone('session.invoke',{...target,operation});
  const take=async()=> (await host('poll')).body.messages;
  const resolve=(item,result,from=host)=>from('session.resolve',{input_id:item.id,
    request_id:item.client_message_id,invoke_epoch:item.invoke_epoch,result});
  return {phone,host,route,invoke,resolve,presence,observe:send=>service.observe({accountId:"a",slot:"ios_phone",loginSessionId:"ios_phoneLogin"},send),get db(){return db;},restart,take,advance:ms=>clock+=ms};
}

test('connector creation retains the requested provider and rejects unknown providers',async t=>{
  const f=await fixture(t);
  await f.presence([]);
  for (const backend of ['host-codex','host-antigravity']) {
    const op={action:'session_create',backend};
    assert.equal((await f.invoke(f.route(null,backend),op)).body.state,'accepted');
    assert.deepEqual((await f.take())[0].payload,op);
  }
  assert.equal((await f.invoke(f.route(null,'unknown'),{action:'session_create',backend:'unknown'})).statusCode,400);
  assert.deepEqual(await f.take(),[]);
});

test('device-bound create survives empty directory and cannot be executed twice', async t=>{
  const f=await fixture(t);
  await f.presence([]);
  const target=f.route(null,'create'), create={action:'session_create',workspace_path:'/work'};
  assert.equal((await f.invoke(target,create)).body.state,'accepted');
  const [item]=await f.take();
  assert.equal(item.kind,'session.invoke');
  assert.equal(item.client_message_id,target.request_id);
  assert.deepEqual(item.payload,create);
  await f.presence(['created']);
  const result={ok:true,session_id:'created'};
  assert.equal((await f.resolve(item,result,f.phone)).statusCode,409);
  assert.equal((await f.resolve(item,result)).body.state,'applied');
  assert.equal((await f.resolve(item,result)).body.duplicate,true);
  assert.deepEqual((await f.invoke(target,create)).body.result,result);
  assert.equal((await f.invoke(target,{...create,workspace_path:'/other'})).statusCode,409);
  assert.deepEqual(await f.take(),[]);
  await f.presence(['created'],'other-install');
  assert.equal((await f.invoke(target,create)).statusCode,409);
});

test('delete can finish after directory removal but never targets a replacement',async t=>{
  const f=await fixture(t);
  const target={...f.route(null,'delete'),invoke_epoch:f.route('room','del').invoke_epoch};
  const op={action:'session_delete',target_session_id:'room'};
  assert.equal((await f.invoke(target,op)).statusCode,200);
  const [item]=await f.take();
  await f.host('room-delete',{session_id:'room'});
  await f.presence([]);
  const result={ok:true,session_id:'room'};
  assert.equal((await f.resolve(item,{ok:true,session_id:'another'})).statusCode,409);
  assert.equal((await f.resolve(item,result)).statusCode,200);
  await f.presence();
  assert.deepEqual((await f.phone('session.lookup',target)).body.result,result);
  assert.equal((await f.invoke({...target,request_id:'stale'},op)).statusCode,409);
  assert.deepEqual(await f.take(),[]);
});

test('room operations share delivery but private output leaves only a digest after ack',async t=>{
  const f=await fixture(t);
  const actions=[
    {action:'rename',title:'New'}, {action:'get_session'},
    {action:'set_model',model:'test',reasoningEffort:'low'},
    {action:'steer',text:'next',turnId:'t',requestId:'r3'},
    {action:'get_tool_detail',requestId:'r4',messageId:'m',partId:'p',field:'output',offset:0,limit:4096},
    {action:'session_task_list',requestId:'r5'},
    {action:'connector_command',requestId:'r6',name:'status',argument:''},
    {action:'agent_command',requestId:'r7',name:'status',argument:''}
  ];
  for (const [index,operation] of actions.entries()) {
    const target=f.route(index===6?'hcx_test':'room','r'+index);
    assert.equal((await f.invoke(target,operation)).statusCode,200,operation.action);
    const [item]=await f.take();
    const result={ok:true,text:'temporary-private',...(operation.requestId?{requestId:operation.requestId}:{}),
      ...(index===3?{user_message_id:'msg'}:{}),...(index===5?{session_id:'room',tasks:[]}: {})};
    assert.equal((await f.resolve(item,result)).statusCode,200,operation.action);
    const [notice]=(await f.phone('poll')).body.messages;
    assert.equal(notice.kind,'session.result');
    assert.deepEqual(notice.payload.result,result);
    await f.phone('ack',{ids:[notice.id]});
    const row=(await f.phone('session.lookup',target)).body;
    assert.equal(row.state,'applied');
    assert.ok(!JSON.stringify(row).includes('temporary-private'));
  }
  assert.ok(!JSON.stringify(f.db.prepare('SELECT * FROM maiim_session_receipts').all()).includes('temporary-private'));
});

test('revocation removes undelivered delete, room reads and obsolete results',async t=>{
  const f=await fixture(t);
  const route=f.route('room','read');
  const remove={...route,request_id:'remove',session_id:'session_lifecycle'};
  assert.equal((await f.invoke(remove,{action:'session_delete',target_session_id:'room'})).statusCode,200);
  await f.invoke(route,{action:'get_session'});
  await f.presence([]);
  await f.presence();
  assert.deepEqual(await f.take(),[]);
  assert.equal((await f.phone('session.lookup',route)).statusCode,409);
  assert.equal((await f.invoke(remove,{action:'session_delete',target_session_id:'room'})).statusCode,409);
});

test('mutation scopes, attachment identities and task revisions are validated before execution',async t=>{
  const f=await fixture(t);
  const target=f.route('room','one');
  for (const bad of [
    {action:'set_model',model:'test',api_key:'forbidden'},
    {action:'get_tool_detail',offset:-1,messageId:'a',partId:'b',field:'input',limit:1},
    {action:'steer',text:'',turnId:'t',attachments:[{attachment_id:'/file'}]},
    {action:'session_task_update',requestId:'one',task_id:'task',title:'title'},
    {action:'session_task_cancel',requestId:'one',task_id:'task',session:'other'},
    {action:'session_delete',target_session_id:'room'},
    {action:'stop',turnId:'t'},
    {action:'connector_command',name:'clear',argument:'',requestId:'one'}
  ]) assert.equal((await f.invoke(target,bad)).statusCode,400,bad.action);
  assert.equal((await f.invoke(target,{action:'steer',text:'hi',turnId:'replaced'})).statusCode,409);
  assert.equal((await f.invoke(f.route(null,'two'),{action:'session_set_workspace',
    target_session_id:'room',workspace_path:'relative'})).statusCode,400);
  assert.deepEqual(await f.take(),[]);
  const edit={action:'session_task_update',requestId:'one',task_id:'task',expected_revision:3,title:'new'};
  assert.equal((await f.invoke(target,edit)).statusCode,200);
  assert.equal((await f.invoke(target,{...edit,expected_revision:4})).statusCode,409);
  const [taken]=await f.take();
  assert.equal(taken.payload.expected_revision,3);
  assert.equal((await f.resolve(taken,{ok:true,requestId:'wrong'})).statusCode,409);
  await f.presence(['room'],'another-device');
  assert.equal((await f.resolve(taken,{ok:true,requestId:'one'})).statusCode,409);
});

test('result loss before ack recovers the same receipt after service restart', async t=>{
  const f=await fixture(t);
  const target=f.route('room','id');
  const op={action:'get_session'};
  await f.invoke(target,op);
  const [input]=await f.take();
  await f.host('ack',{ids:[input.id]});
  assert.equal(f.db.prepare('SELECT acked_at FROM sync_envelopes WHERE id=?').pluck().get(input.id),null);
  const value={ok:true,model:'test',reasoningEffort:'high'};
  await f.resolve(input,value);
  await f.phone('poll');
  f.restart();
  await f.presence();
  await f.phone('presence',{device_id:'phone',name:'ios',maiim_version:1,maiim_actions:1,sessions:[]});
  const received=await f.phone('session.lookup',target);
  assert.deepEqual(received.body.result,value);
  assert.deepEqual((await f.invoke(target,op)).body.result,value);
  const [notice]=(await f.phone('poll')).body.messages;
  await f.phone('ack',{ids:[notice.id]});
  assert.equal((await f.invoke(target,op)).body.errorCode,'RESULT_EXPIRED');
  assert.deepEqual(await f.take(),[]);
});

test('negotiated mutations cannot be repeated through the old device mailbox',async t=>{
  const f=await fixture(t);
  const {to_slot,to_login_session_id,session_id}=f.route('room','rename');
  const cmd={to_slot,to_login_session_id,session_id,kind:'command',client_message_id:'old',
    payload:{action:'rename',title:'should not execute'}};
  assert.equal((await f.phone('send',cmd)).body.errorCode,'INVOCATION_REQUIRED');
  assert.deepEqual(await f.take(),[]);
});

test('task create, edit, fetch and cancel carry immutable owner and request identities',async t=>{
  const f=await fixture(t);
  const operations=[
    {action:'session_task_create',title:'task',instruction:'review',execute_at_utc_ms:1800000010000,repeat_interval_seconds:0},
    {action:'session_task_get',task_id:'task',expected_revision:1,instruction_offset_bytes:0,instruction_limit_bytes:4096},
    {action:'session_task_update',task_id:'task',expected_revision:1,title:'updated'},
    {action:'session_task_cancel',task_id:'task'}
  ];
  for (const [index,op] of operations.entries()) {
    const requestId='job'+index, target=f.route('room',requestId);
    const command={...op,requestId};
    assert.equal((await f.invoke(target,command)).body.state,'accepted');
    const [item]=await f.take();
    assert.deepEqual(item.payload,command);
    assert.equal((await f.resolve(item,{ok:true,requestId,session_id:'other'})).statusCode,409);
    const done=await f.resolve(item,{ok:true,requestId,session_id:'room',task_id:'task'});
    assert.equal(done.body.state,'applied');
    assert.equal((await f.invoke(target,command)).body.duplicate,true);
    assert.deepEqual(await f.take(),[]);
  }
});

test('connector confirmation carries identity and metadata without repeating the sender attachment',async t=>{
  const f=await fixture(t);
  const target=f.route('hcx_test','picture');
  const events=[];
  f.observe(e=>events.push(e.body));
  const route={session_id:target.session_id,owner_slot:'mac',owner_login:'macLogin',
    session_epoch:target.invoke_epoch,mailbox:1,local_inputs:1};
  assert.equal((await f.phone('room.follow',route)).statusCode,200);
  const attachment_id='11111111-1111-4111-8111-111111111111';
  assert.equal((await f.invoke(target,{action:'prompt',text:'',attachments:[{attachment_id}]})).statusCode,200);
  const [item]=await f.take();
  assert.equal((await f.resolve(item,{ok:true,user_message_id:'photo'})).statusCode,200);
  const message={role:'user',id:'photo',parts:[{id:'p',kind:'image',name:'a.png',attachment_id}]};
  assert.equal((await f.host('room.live',{session_id:target.session_id,messages:[message]})).statusCode,200);
  assert.deepEqual(events[0].inputRefs,[{index:0,request:'picture'}]);
  assert.deepEqual(events[0].messages[0].parts,[{id:'p',kind:'image',name:'a.png'}]);
  const full=(await f.phone('room.follow',route)).body.mail;
  assert.deepEqual(full.messages,[message]);
  await f.phone('room.follow',{...route,received:full.receipts});
  const page=(await f.phone('room.follow',{...route,history:1})).body.mail;
  assert.deepEqual(page.messages,[message]);
  assert.equal(page.delivery.archive,true);
});
