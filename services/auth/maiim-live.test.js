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
