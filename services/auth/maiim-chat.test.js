'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {openSessionSyncStore} = require('./session-sync-store');
const {createSessionSyncService} = require('./session-sync-service');
const {chatDirectory} = require('./maiim-chat');

function fixture(t,diagnostic) {
  const db = openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  let time = 100000;
  const props = {db,now:()=>time,authorize:async h=>h.login && {accountId:h.user,
    imUserId:h.user,loginSessionId:h.login,slot:'mac'}};
  const chat = {diagnostic,friendAccess:async(h,b)=>h.user==='A' && b.peer_im_id==='B',
    groupMembers:chatDirectory({team:['A','B','C']})};
  const service = createSessionSyncService({...props,chat});
  const call = (user,op,body={},login=user) => service.handle({method:'POST',
    path:'/v1/session-sync/im/'+op,body,headers:{user,login}});
  return {call,advance:ms=>time+=ms};
}
const direct = {operation:'request',receiver:'B',kind:'text',content:'hello'};

test('direct messages use the authenticated sender and isolate login confirmations',async t=>{
  const {call} = fixture(t);
  assert.equal((await call('A','send',direct,null)).statusCode,401);
  assert.equal((await call('C','send',direct)).statusCode,403);
  const sent = await call('A','send',{...direct,sender:'C'});
  assert.equal(sent.statusCode,200);
  assert.deepEqual(await call('A','send',direct),sent);
  assert.equal((await call('A','send',{...direct,content:'other'})).statusCode,409);
  const {messages} = (await call('B','poll')).body;
  assert.equal(messages.length,1);
  assert.equal(messages[0].sender,'A');
  assert.equal(messages[0].id,sent.body.id);
  const ack={ids:[messages[0].delivery_id]};
  await call('C','ack',ack);
  assert.deepEqual((await call('B','poll')).body.messages,messages);
  await call('B','ack',ack);
  assert.equal((await call('B','poll')).body.messages.length,0);
  assert.deepEqual((await call('B','poll',{},'second')).body.messages,messages);
});

test('manual group trial uses only configured members and preserves independent receivers',async t=>{
  const {call} = fixture(t);
  const group={operation:'first',kind:'text',group_id:'team',content:'test'};
  assert.equal((await call('D','send',group)).statusCode,403);
  assert.equal((await call('A','send',{...group,receiver:'B'})).statusCode,400);
  assert.equal((await call('A','send',{...group,kind:'custom'})).statusCode,400);
  const sent=await call('A','send',group);
  for (const peer of ['B','C']) {
    const [row]=(await call(peer,'poll')).body.messages;
    assert.equal(row.id,sent.body.id);
    await call(peer,'ack',{ids:[row.delivery_id]});
  }
  for (const id of ['A','B','C','D']) assert.equal((await call(id,'poll')).body.messages.length,0);
});

test('custom C2C stays opaque, deferred requests cannot block the next page',async t=>{
  const {call,advance} = fixture(t);
  for (let i=0;i<33;i++) assert.equal((await call('A','send',{...direct,operation:String(i),
    kind:'custom',content:'{"requestID":"r"}'})).statusCode,200);
  const first = (await call('B','poll')).body;
  assert.equal(first.messages.length,32);
  assert.equal(first.messages[0].kind,'custom');
  const page=(await call('B','poll',{after:first.next_cursor})).body;
  assert.equal(page.messages.length,1);
  await call('B','defer',{ids:first.messages.map(m=>m.delivery_id)});
  assert.deepEqual((await call('B','poll')).body,page);
  await call('B','ack',{ids:[page.messages[0].delivery_id]});
  advance(3001);
  assert.equal((await call('B','poll')).body.messages.length,32);
  advance(7*86400000);
  assert.equal((await call('B','poll')).body.messages.length,0);
});

test('ordinary IM separates authorization, retry and conflict without exposing the operation',async t=>{
  const events=[];
  const {call}=fixture(t,event=>events.push(event));
  const message={...direct,operation:'message',content:'private-sample'};
  await call('A','send',message,null);
  await call('A','send',message);
  await call('A','send',message);
  await call('A','send',{...message,content:'different'});
  assert.deepEqual(events.map(e=>e.reason),['authorization_required','ok','replay','operation_conflict']);
  assert.ok(events.every(e=>e.frame==='546401b5d2a8d2a4' && e.lane==='chat'));
  const {messages}=(await call('B','poll')).body;
  const ids=messages.map(m=>m.delivery_id);
  await call('B','ack',{ids});
  await call('B','ack',{ids});
  assert.deepEqual(events.slice(-2).map(e=>e.applied),[1,0]);
  assert.deepEqual(events.at(-3).items,events.at(-1).items);
  assert.deepEqual(events.at(-3).frames,[events[1].frame]);
  assert.doesNotMatch(JSON.stringify(events),/private-sample|"message"|different/);
});
