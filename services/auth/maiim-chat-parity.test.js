'use strict';
const assert=require('node:assert/strict');
const test=require('node:test');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
function fixture(t) {
  let at=1770000000000;
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const friends={alice:['bob','carol'],bob:['alice'],carol:['alice']};
  const service=createSessionSyncService({db,now:()=>at,authorize:async h=>({
    accountId:h.user,imUserId:h.user,loginSessionId:h.login,slot:h.slot}),
    chat:{friendAccess:async(h,r)=>r.action==='chat-users'
      ? (friends[h.user]||[]).map(peer=>({peer,imUserId:peer})) : friends[h.user]?.includes(r.peer_im_id),
      storage:{upload:()=>({}),verify:()=>true,read:()=> 'signed'}}});
  const call=(user,op,body={},login=user,slot='mac')=>service.handle({method:'POST',
    path:'/v1/session-sync/im/'+op,headers:{user,login,slot},body});
  const ok=async(...args)=>{const r=await call(...args);assert.equal(r.statusCode,200,args[1]);return r.body;};
  return {ok,call,db,now:()=>at,advance:n=>at+=n};
}
const draft={operation:'one',receiver:'bob',kind:'text',content:'hello'};
const avatar='https://ichat.life/maichat/avatars/alice/2026-12-27/123e4567-e89b-42d3-a456-426614174000.jpg';

test('native login, reconnect, multiple logins, scoped avatar and presence changes',async t=>{
  const {ok,call,advance}=fixture(t);
  const watch={users:['alice','unknown']};
  const initial=await ok('bob','watch',watch);
  assert.deepEqual(initial.status,{alice:'offline'});
  const pending=ok('bob','watch',{...watch,after:initial.cursor,wait_ms:1500});
  assert.equal((await ok('alice','connect',{user_id:'someone'})).user_id,'alice');
  assert.equal((await pending).status.alice,'online');
  await ok('alice','connect',{},'phone','ios_phone');
  await ok('alice','disconnect');
  assert.equal((await ok('bob','watch',watch)).status.alice,'online');
  for (const url of [avatar+'?x=y',avatar.replace('alice','bob'),avatar.replace('ichat.life','invalid.example')])
    assert.equal((await call('alice','set-avatar',{avatar_url:url})).statusCode,400);
  await ok('alice','set-avatar',{avatar_url:avatar});
  assert.equal((await ok('bob','profiles',watch)).profiles.alice,avatar);
  assert.deepEqual((await ok('unknown','profiles',watch)).profiles,{unknown:''});
  await ok('alice','disconnect',{},'phone','ios_phone');
  assert.equal((await ok('bob','watch',watch)).status.alice,'offline');
  await ok('alice','poll');
  advance(46001);
  assert.equal((await ok('bob','watch',watch)).status.alice,'offline');
});

test('group invite, role checks, mute expiry, media history and dissolution',async t=>{
  const {ok,call,advance}=fixture(t);
  const create={operation:'create',members:['bob'],name:'work'};
  const {group_id}=await ok('alice','create-group',create);
  const add={group_id,members:['carol']};
  assert.equal((await call('bob','invite-members',add)).statusCode,403);
  await ok('alice','invite-members',add);
  await ok('alice','invite-members',add);
  assert.deepEqual((await ok('carol','group-members',{group_id})).members,['alice','bob','carol']);
  const file={group_id,operation:'pic',kind:'image',attachment:{kind:'image',name:'p.png',size:16,sha256:'a'.repeat(64)}};
  const {file_id}=await ok('carol','upload',file);
  await ok('alice','mute-member',{group_id,member:'carol',seconds:5});
  assert.equal((await call('carol','send',{...file,file_id})).statusCode,403);
  advance(5000);
  await ok('carol','send',{...file,file_id});
  assert.equal((await ok('bob','history',{group_id})).messages[0].file_id,file_id);
  assert.equal((await call('bob','dismiss-group',{group_id})).statusCode,403);
  await ok('alice','dismiss-group',{group_id});
  assert.deepEqual((await ok('carol','groups')).groups,[]);
  assert.equal((await call('alice','create-group',create)).statusCode,409);
  assert.equal((await call('bob','download',{file_id})).statusCode,403);
  assert.equal((await call('alice','history',{group_id})).statusCode,403);
});

test('recall after ACK erases media, updates inbox and history, prevents reissue',async t=>{
  const {ok,call,advance}=fixture(t);
  const file={...draft,kind:'file',attachment:{kind:'file',name:'sample.txt',size:4,sha256:'a'.repeat(64)}};
  const {file_id}=await ok('alice','upload',file);
  const {id}=await ok('alice','send',{...file,file_id});
  const [old]=(await ok('bob','poll')).messages;
  await ok('bob','ack',{ids:[old.delivery_id]});
  assert.equal((await call('bob','recall',{id})).statusCode,403);
  await ok('alice','recall',{id});
  await ok('alice','recall',{id});
  const [update]=(await ok('bob','poll')).messages;
  assert.ok(update.recalled && update.id===id && update.delivery_id!==old.delivery_id);
  assert.ok(!update.attachment && !update.file_id && !update.content.includes('hello'));
  assert.equal((await ok('alice','history',{receiver:'bob'})).messages[0].recalled,true);
  assert.equal((await ok('bob','unread')).unread,0);
  const [echo]=(await ok('alice','poll',{},'other-client')).messages;
  assert.ok(echo.recalled && echo.id===id && !echo.attachment);
  await ok('alice','ack',{ids:[echo.delivery_id]},'other-client');
  assert.deepEqual((await ok('alice','poll',{},'other-client')).messages,[]);
  assert.equal((await call('bob','download',{file_id})).statusCode,403);
  const later=await ok('alice','send',{...draft,operation:'later'});
  advance(120001);
  assert.equal((await call('alice','recall',{id:later.id})).statusCode,409);
});

test('pin order survives page breaks and mute is user-scoped across logins',async t=>{
  const {ok}=fixture(t);
  await ok('alice','send',draft);
  await ok('alice','send',{...draft,operation:'next',receiver:'carol'});
  await ok('alice','set-preferences',{receiver:'bob',pinned:true,muted:true});
  const first=await ok('alice','conversations',{count:1},'phone');
  assert.equal(first.conversations[0].room,'direct:bob');
  assert.equal(first.conversations[0].muted,true);
  assert.equal((await ok('alice','conversations',{before:first.next_cursor})).conversations[0].room,'direct:carol');
  assert.deepEqual((await ok('bob','preferences')).rooms,[]);
  await ok('alice','set-preferences',{receiver:'bob',pinned:false});
  assert.equal((await ok('alice','preferences')).rooms[0].muted,true);
});

test('APNs chat summary respects mute, ACK, recall, opt-in and token replacement',async t=>{
  const {db,ok,now,advance}=fixture(t);
  const sent=[];
  const push=require('./maiim-push').sessionPush(db,{mode:'sandbox',send:async(_,v)=>{sent.push(v);return 200},close(){}},now,{});
  const p={accountId:'bob',slot:'ios_phone',loginSessionId:'phone',imUserId:'bob'};
  db.prepare(`INSERT INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen)
    VALUES('bob','ios_phone','phone','handset','device',?)`).run(now());
  const registration={mode:'sandbox',enabled:true,token:require('node:crypto').randomBytes(32).toString('hex')};
  push.bind(p,'v',registration);
  await ok('alice','send',draft);
  advance(4000);await push.tick();assert.equal(sent.length,0);
  push.bind(p,'v',{...registration,chat:true});
  await ok('bob','set-preferences',{receiver:'alice',muted:true});
  await push.tick();assert.equal(sent.length,0);
  const [old]=(await ok('bob','poll',{},'phone','ios_phone')).messages;
  await ok('bob','ack',{ids:[old.delivery_id]},'phone','ios_phone');
  await ok('bob','set-preferences',{receiver:'alice',muted:false});
  await push.tick();assert.equal(sent.length,0);
  const {id}=await ok('alice','send',{...draft,operation:'gone'});
  await ok('alice','recall',{id});
  advance(4000);await push.tick();assert.equal(sent.length,0);
  await ok('alice','send',{...draft,operation:'alert'});
  advance(4000);await push.tick();await push.tick();
  assert.deepEqual(sent,[{chat:true,badge:2}]);
  push.bind({...p,accountId:'carol',imUserId:'carol'},'c',{...registration,chat:true});
  await ok('alice','send',{...draft,operation:'switched'});
  advance(4000);await push.tick();assert.equal(sent.length,1);
  push.close();
});
