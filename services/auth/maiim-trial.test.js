'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {trialAccounts}=require('./maiim-trial');
const {createSessionSyncService}=require('./session-sync-service');
const {openSessionSyncStore}=require('./session-sync-store');
const {openStore}=require('./store');
const {createFriendService}=require('./friends');

test('trial scope is explicit and cannot be widened by malformed input',()=>{
  assert.equal(trialAccounts(undefined),null);
  for(const input of ['',',','*','alice,','bob,*,alice','bob,,,alice','a','bad/line'])
    assert.throws(()=>trialAccounts(input));
  assert.deepEqual([...trialAccounts('alice, bob')],['alice','bob']);
});
test('ordinary and relay trials gate both accounts, existing session routes are unaffected',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const authorize=async h=>({accountId:h.user,imUserId:'im_'+h.user,slot:'mac',loginSessionId:h.user});
  const friendAccess=async(h,r)=>({peer:r.peer_im_id.slice(3),epoch:'epoch'});
  const s=createSessionSyncService({db,authorize,trialAccounts:trialAccounts('alice,bob'),
    chat:{friendAccess},relay:{friendAccess}});
  const post=(user,path,body={})=>s.handle({method:'POST',headers:{user},path:'/v1/session-sync/'+path,body});
  const send={receiver:'im_bob',operation:'m1',kind:'text',content:'test'};
  assert.equal((await post('alice','im/send',send)).statusCode,200);
  assert.equal((await post('alice','im/send',{...send,receiver:'im_carol',operation:'m2'})).statusCode,403);
  assert.equal((await post('carol','im/send',send)).statusCode,404);
  assert.equal((await post('carol','im/poll')).statusCode,404);
  assert.equal((await post('carol','im/relay/list',{transport:'maiim',peer:'im_bob'})).statusCode,404);
  assert.equal((await post('alice','im/relay/list',{transport:'maiim',peer:'im_carol'})).statusCode,403);
  assert.equal((await post('alice','im/create-group',{members:['im_carol'],operation:'one',name:'test'})).statusCode,403);
  assert.equal((await post('carol','presence',{device_id:'device',sessions:[],name:'Desktop'})).statusCode,200);
  assert.equal((await post('bob','im/poll')).body.messages.length,1);
});
test('upgrade an old account database without deleting friends or inheriting old grants',t=>{
  const db=openStore(':memory:');
  t.after(()=>db.close());
  db.exec('DROP TABLE IF EXISTS friend_session_epochs');
  for(const user of ['alice','bob','carol'])
    db.prepare('INSERT INTO users(id,account_id,im_user_id,created_at,updated_at) VALUES(?,?,?,1,1)').run(user,user,'im_'+user);
  db.exec("INSERT INTO friendships VALUES('alice','bob',1),('alice','carol',1)");
  const service=()=>createFriendService({db,now:Date.now,trialAccounts:trialAccounts('alice,bob')});
  const ask=(from,to)=>service().handle('POST','/v1/friends/relationship',{peer_im_id:'im_'+to},
    {user_id:from,account_id:from});
  assert.equal(ask('carol','alice').statusCode,404);
  assert.equal(ask('alice','carol').statusCode,404);
  const first=ask('alice','bob');
  assert.equal(first.statusCode,200);
  assert.equal(ask('bob','alice').body.epoch,first.body.epoch);
  assert.equal(db.prepare('SELECT COUNT(*) n FROM friendships').get().n,2);
  db.exec("DELETE FROM friendships WHERE right_user_id='bob'");
  assert.equal(db.prepare('SELECT COUNT(*) n FROM friend_session_epochs').get().n,0);
});

test('a trial directory follows approved account IDs while returning IM IDs, presence and avatars',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const {createFriendAccess}=require('./session-sync-server');
  const friends=[{account_id:'bob',im_user_id:'buddy_2'},{account_id:'carol',im_user_id:'other_3'}];
  const friendAccess=createFriendAccess('http://127.0.0.1:9101',async url=>{
    assert.equal(new URL(url).pathname,'/v1/friends');
    return Response.json({friends});
  });
  const authorize=async h=>({accountId:h.id,imUserId:h.id==='bob'?'buddy_2':'alice_im',slot:'ios_phone',loginSessionId:h.id});
  const service=createSessionSyncService({db,authorize,trialAccounts:trialAccounts('alice,bob'),chat:{friendAccess}});
  const send=(id,op,body={})=>service.handle({method:'POST',headers:{id},path:'/v1/session-sync/im/'+op,body});
  const users=['alice_im','buddy_2','other_3'];
  const avatar='https://ichat.life/maichat/avatars/bob/2026-12-28/123e4567-e89b-42d3-a456-426614174000.jpg';
  assert.equal((await send('bob','connect')).statusCode,200);
  assert.equal((await send('bob','set-avatar',{avatar_url:avatar})).statusCode,200);
  const online=await send('alice','watch',{users});
  assert.equal(online.statusCode,200);
  assert.deepEqual(online.body.status,{alice_im:'offline',buddy_2:'online'});
  assert.equal(online.body.profiles.buddy_2,avatar);
  assert.ok(!Object.hasOwn(online.body.profiles,'other_3'));
  assert.equal((await send('bob','disconnect')).statusCode,200);
  assert.deepEqual((await send('alice','user-status',{users})).body.status,{alice_im:'offline',buddy_2:'offline'});
});
