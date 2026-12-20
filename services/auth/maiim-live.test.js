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
