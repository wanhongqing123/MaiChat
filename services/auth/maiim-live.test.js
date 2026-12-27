'use strict';

const test=require('node:test');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');

test('live Session only routes future updates to the watching login without writing history',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const principals={
    owner:{accountId:'first',slot:'mac',loginSessionId:'host'},
    viewer:{accountId:'first',slot:'ios_phone',loginSessionId:'watcher'},
    other:{accountId:'second',slot:'ios_phone',loginSessionId:'other'},
    replacement:{accountId:'first',slot:'ios_phone',loginSessionId:'new'}
  };
  const service=createSessionSyncService({db,authorize:async headers=>principals[headers.user]});
  const call=(user,op,body={})=>service.handle({method:op==='sessions'?'GET':'POST',
    path:'/v1/session-sync/'+op,headers:{user},body});
  const register=user=>call(user,'presence',{device_id:'device-'+user,name:user,maiim_version:1,
    maiim_controls:1,sessions:user==='owner'?[{id:'room',title:'test',updated_at:1}]:[]});
  for (const user of ['owner','viewer','other']) assert.equal((await register(user)).statusCode,200);
  const events=[];
  service.observe(principals.viewer,event=>events.push(event));
  service.observe(principals.other,()=>assert.fail('cross-account update'));
  const {session_epoch}= (await call('viewer','sessions')).body.sessions[0];
  const follow={session_id:'room',owner_slot:'mac',owner_login:'host',session_epoch};
  const publish=(id,extra={})=>call('owner','room.live',{session_id:'room',
    messages:[{id,role:'assistant',parts:[{kind:'text',id:'part',text:'private contents'}]}],...extra});
  assert.equal((await publish('old')).statusCode,200);
  assert.equal(events.length,0);
  assert.equal((await call('other','room.follow',follow)).statusCode,409);
  assert.equal((await call('viewer','room.follow',{...follow,session_epoch:'old'})).statusCode,409);
  const subscribed=await call('viewer','room.follow',follow);
  assert.equal(subscribed.statusCode,200);
  assert.equal(subscribed.body.messages,undefined);
  assert.equal((await publish('new',{permissions:[{id:'grant',input:'private command'}]})).statusCode,200);
  assert.equal(events.length,1);
  assert.equal(events[0].body.messages[0].id,'new');
  assert.equal(events[0].body.permissions[0].input,'private command');
  assert.ok(!JSON.stringify(db.prepare('SELECT * FROM sync_room_state').all()).includes('private'));
  assert.equal((await register('replacement')).statusCode,200);
  assert.equal((await publish('after')).statusCode,200);
  assert.equal(events.length,1);
  for (const table of ['sync_room_messages','maiim_room_changes','sync_envelopes'])
    assert.equal(db.prepare('SELECT count(*) n FROM '+table).get().n,0);
});

test('resume page is scoped, single use and never replays runtime state or commands',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const ids={mac:'host',ios_phone:'viewer',android_phone:'other'};
  const user=slot=>({accountId:'acct',slot,loginSessionId:ids[slot]});
  let clock=1700000000000;
  const service=createSessionSyncService({db,authorize:async h=>user(h.slot),now:()=>clock});
  const call=(slot,op,body={})=>service.handle({method:op==='sessions'?'GET':'POST',
    path:'/v1/session-sync/'+op,headers:{slot},body});
  const incoming={mac:[],ios_phone:[],android_phone:[]};
  for (const slot of Object.keys(ids)) {
    const r=await call(slot,'presence',{device_id:'device-'+slot,name:slot,maiim_version:1,
      sessions:slot==='mac'?[{id:'room',title:'room',updated_at:1}]:[]});
    assert.equal(r.statusCode,200);
    service.observe(user(slot),event=>incoming[slot].push(event));
  }
  const {session_epoch}= (await call('ios_phone','sessions')).body.sessions[0];
  const follow={session_id:'room',owner_slot:'mac',owner_login:'host',session_epoch};
  await call('android_phone','room.follow',follow);
  const resume=async()=>{
    const r=await call('ios_phone','room.follow',{...follow,after:4});
    assert.equal(r.statusCode,200);
    const event=incoming.mac.pop();
    assert.equal(event.type,'room.resume');
    assert.equal(event.viewer.length,64);
    return {session_id:'room',session_epoch,messages:[{id:'item',role:'assistant',parts:[{kind:'text',text:'done'}]}],
      deleted:['removed'],busy:true,permissions:[{id:'not-a-real-approval'}],
      resume:{ticket:event.ticket,through:5,after:4,more:false}};
  };
  const expired=await resume();
  clock+=31000;
  assert.equal((await call('mac','room.live',expired)).statusCode,409);
  const page=await resume();
  assert.equal((await call('mac','room.live',{...page,session_epoch:'other'})).statusCode,400);
  assert.equal((await call('mac','room.live',page)).statusCode,200);
  assert.equal((await call('mac','room.live',page)).statusCode,409);
  assert.deepEqual(incoming.android_phone,[]);
  assert.equal(incoming.ios_phone.length,1);
  const recovered=incoming.ios_phone[0].body;
  assert.equal(recovered.ok,true);
  assert.equal(recovered.permissions,undefined);
  assert.equal(recovered.busy,undefined);
  assert.deepEqual(recovered.deleted,['removed']);
  assert.deepEqual(recovered.messages,page.messages);
  const old=await resume();
  service.observe(user('ios_phone'),()=>assert.fail('stale page'));
  assert.equal((await call('mac','room.live',old)).statusCode,409);
  for (const table of ['sync_room_messages','maiim_room_changes','sync_envelopes'])
    assert.equal(db.prepare('SELECT count(*) n FROM '+table).get().n,0);
});

test('a login receives ordinary and connector messages before first open, including rooms created offline',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const service=createSessionSyncService({db,authorize:async h=>h.user});
  const who=(slot,loginSessionId=slot,accountId='owned')=>({slot,loginSessionId,accountId});
  const mac=who('mac'),phone=who('ios_phone'),win=who('windows'),other=who('tablet','else','another');
  const call=async(user,op,body={})=>{
    const res=await service.handle({method:op==='sessions'?'GET':'POST',path:'/v1/session-sync/'+op,headers:{user},body});
    assert.equal(res.statusCode,200,JSON.stringify(res.body));
    return res.body;
  };
  const login=(user,sessions=[],installation=user.slot)=>call(user,'presence',{name:user.slot,device_id:installation,
    maiim_sync:1,maiim_local:1,maiim_version:1,maiim_actions:1,maiim_resume:1,maiim_mailbox:1,maiim_all_rooms:1,
    sessions:sessions.map(id=>({id,title:id,updated_at:1}))});
  const sessions=['ordinary','hcx_connector'];
  await login(phone);
  await login(win);
  await login(other);
  await login(mac,sessions);
  const events=[];
  service.observe(win,event=>events.push(event));
  service.observe(other,()=>assert.fail('cross-account message'));
  service.observe(mac,()=>assert.fail('echo to owner'));
  const publish=(id,n)=>call(mac,'room.live',{session_id:id,messages:[{
    id:'msg'+n,role:'assistant',parts:[{id:'p',kind:'text',text:'owned '+n}]}]});
  for(const id of sessions) await publish(id,1);
  assert.deepEqual(events.map(e=>e.session_id),sessions);
  assert.equal(events[0].body.receipts.length,1);
  const again=who('ios_phone','phone-again');
  assert.equal((await login(again)).maiim_all_rooms,1);
  service.observe(again,()=>{});
  const rows=(await call(again,'sessions')).sessions;
  assert.equal(rows.filter(row=>row.pending_mail).length,2);
  for(const row of rows){
    const route={owner_slot:'mac',owner_login:'mac',session_id:row.id,
      session_epoch:row.session_epoch||row.invoke_epoch,mailbox:1};
    const {mail}=await call(again,'room.follow',route);
    assert.equal(mail.messages[0].parts[0].text,'owned 1');
    await call(again,'room.follow',{...route,received:mail.receipts});
    assert.equal((await call(again,'room.follow',route)).mail,undefined);
    assert.equal((await call(win,'room.follow',route)).mail.messages.length,1);
  }
  assert.equal((await call(again,'sessions')).sessions.some(row=>row.pending_mail),false);
  const replaced=who('windows','replacement');
  await login(replaced,[],'different-device');
  assert.equal((await call(replaced,'sessions')).sessions.some(row=>row.pending_mail),false);
  assert.equal(db.prepare('SELECT count(*) FROM sync_room_messages').pluck().get(),0);
});

test('a published conversation event must describe the same room, row, turn, tool and fragment',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const service=createSessionSyncService({db,authorize:async h=>h.user});
  const host={slot:'mac',loginSessionId:'host',accountId:'owned'};
  const viewer={slot:'ios_phone',loginSessionId:'viewer',accountId:'owned'};
  const call=(user,action,body)=>service.handle({method:'POST',
    path:'/v1/session-sync/'+action,headers:{user},body});
  for(const user of [host,viewer]) {
    assert.equal((await call(user,'presence',{device_id:user.slot,name:user.slot,maiim_version:1,
      maiim_all_rooms:1,maiim_mailbox:1,maiim_local:1,maiim_sync:1,maiim_resume:1,
      sessions:user===host?[{id:'room',title:'room',updated_at:1}]:[]})).statusCode,200);
  }
  const received=[];
  service.observe(viewer,event=>received.push(event));
  const directory=await service.handle({method:'GET',path:'/v1/session-sync/sessions',headers:{user:viewer}});
  const {session_epoch}=directory.body.sessions[0];
  const route={owner_slot:host.slot,owner_login:host.loginSessionId,session_id:'room',session_epoch,mailbox:1};
  assert.equal((await call(viewer,'room.follow',route)).statusCode,200);
  const header=(kind,id,extra={})=>({ns:'mai.conversation',v:1,kind,id,sessionId:'room',turnId:'turn',...extra});
  const body={session_id:'room',turnId:'turn',busy:true,conversation:header('activity','turn',{state:'running',seq:7}),
    outcome:header('result','prior',{turnId:'prior',state:'canceled'}),
    permissions:[{id:'permission',conversation:header('approval','permission',{state:'pending'})}],
    questions:[{id:'question',conversation:header('question','question',{state:'pending'})}],
    messages:[
      {id:'first',role:'user',turnId:'turn',parts:[{kind:'text',text:'hello'}],conversation:header('input','first')},
      {id:'tool',role:'assistant',turnId:'turn',parts:[{kind:'tool',state:'declined'}],
        conversation:header('tool','tool',{state:'declined'})},
      {id:'answer_s01',role:'assistant',turnId:'turn',parts:[{kind:'text',text:'part'}],
        textChunk:{id:'answer',index:1,count:2},conversation:header('message','answer',{fragment:{index:2,count:2}})}
    ]};
  for(const [label,edit] of [
    ['room',b=>b.messages[0].conversation.sessionId='another'],
    ['row session',b=>b.messages[0].sessionId='another'],
    ['version',b=>b.messages[1].conversation.v=2],
    ['kind',b=>b.messages[0].conversation.kind='message'],
    ['turn',b=>b.messages[0].conversation.turnId='other'],
    ['id',b=>b.messages[1].conversation.id='other'],
    ['tool',b=>b.messages[1].conversation.state='completed'],
    ['fragment',b=>b.messages[2].conversation.fragment.index=1],
    ['piece count',b=>b.messages[2].conversation.fragment.count=3],
    ['approval',b=>b.permissions[0].conversation.id='other'],
    ['question',b=>b.questions[0].conversation.kind='approval'],
    ['outcome',b=>b.outcome.turnId='turn'],
    ['result kind',b=>b.outcome.kind='error'],
    ['sequence',b=>b.conversation.seq=-1],
    ['missing row header',b=>delete b.messages[1].conversation],
    ['activity',b=>b.conversation.state='idle']
  ]) {
    const invalid=structuredClone(body);
    edit(invalid);
    assert.equal((await call(host,'room.live',invalid)).statusCode,400,label);
  }
  assert.equal(received.length,0);
  assert.equal(db.prepare('SELECT count(*) FROM maiim_pending').pluck().get(),0);
  assert.equal(db.prepare('SELECT busy FROM sync_sessions WHERE session_id=?').pluck().get('room'),0);
  assert.equal((await call(host,'room.live',body)).statusCode,200);
  assert.equal(received.length,1);
  assert.deepEqual(received[0].body.messages,body.messages);
  assert.deepEqual(received[0].body.conversation,body.conversation);
  assert.deepEqual(received[0].body.outcome,body.outcome);
  const replay=await call(viewer,'room.follow',route);
  // A batch shares a timestamp. Mailbox tie-breaking uses physical row
  // IDs, while a fragment's public ID still identifies the whole answer.
  assert.deepEqual(replay.body.mail.messages,[body.messages[2],body.messages[0],body.messages[1]]);
});
