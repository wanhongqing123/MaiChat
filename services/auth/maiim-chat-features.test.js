'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {openSessionSyncStore} = require('./session-sync-store');
const {createSessionSyncService} = require('./session-sync-service');
const {chatDirectory} = require('./maiim-chat');

function setup(t) {
  const db = openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  let clock = 1700000000000;
  const objects = new Map(), uploads = [];
  const storage = {
    upload(owner,id,size) { uploads.push(id); return {upload_url:'put:'+id}; },
    verify(owner,id,size) {return objects.get(id)===size;},
    read(owner,id) {return 'get:'+owner+':'+id;}
  };
  const groups = chatDirectory({team:['alice','bob','eve']});
  const service=createSessionSyncService({db,now:()=>clock,authorize:async h=>({
    accountId:h.user,imUserId:h.user,loginSessionId:h.login,slot:'mac'
  }),chat:{storage,groupMembers:groups,friendAccess:async(h,r)=>r.action==='chat-users'
    ? (h.user==='bob'?[{peer:'alice',imUserId:'alice'}]:[]) : [h.user,r.peer_im_id].sort().join()==='alice,bob'}});
  const call=(user,op,body={},login=user)=>service.handle({method:'POST',path:'/v1/session-sync/im/'+op,
    headers:{user,login},body});
  return {call,objects,uploads,advance:ms=>clock+=ms};
}
const send={receiver:'bob',operation:'once',kind:'text',content:'hello'};
const image={...send,kind:'image',content:'caption',caption_above:true,
  attachment:{name:'photo.png',kind:'image',size:27,sha256:'a'.repeat(64)}};
test('media is bound to the original operation, audience and bytes, never re-uploaded after acceptance',async t=>{
  const {call,objects,uploads,advance}=setup(t);
  assert.equal((await call('eve','upload',image)).statusCode,403);
  const slot=(await call('alice','upload',image)).body;
  assert.ok(slot.file_id);
  const post={...image,file_id:slot.file_id};
  assert.equal((await call('alice','send',post)).statusCode,409);
  objects.set(slot.file_id,27);
  assert.equal((await call('bob','download',{file_id:slot.file_id})).statusCode,403);
  assert.equal((await call('alice','send',{...post,content:'edited'})).statusCode,409);
  const acceptance=await call('alice','send',post);
  assert.equal(acceptance.statusCode,200);
  assert.deepEqual(await call('alice','send',post),acceptance);
  assert.equal((await call('alice','upload',image)).body.accepted_id,acceptance.body.id);
  assert.equal(uploads.length,1);
  const [item]=(await call('bob','poll')).body.messages;
  assert.equal(item.caption_above,true);
  assert.deepEqual(item.attachment,image.attachment);
  assert.equal((await call('eve','download',{file_id:item.file_id})).statusCode,403);
  await call('bob','ack',{ids:[item.delivery_id]});
  const dl=await call('bob','download',{file_id:item.file_id});
  assert.equal(dl.body.read_url,'get:alice:'+slot.file_id);
  assert.deepEqual(dl.body.attachment,image.attachment);
  advance(7*86400000);
  assert.equal((await call('bob','download',{file_id:item.file_id})).statusCode,403);
});
test('attachment and quote validation does not allocate slots on failure',async t=>{
  const {call,uploads}=setup(t);
  for(const change of [{name:'../x.png'},{size:0},{size:28*1024*1024+1},{sha256:'bad'},{kind:'file'}]){
    assert.equal((await call('alice','upload',{...image,attachment:{...image.attachment,...change}})).statusCode,400);
  }
  assert.equal(uploads.length,0);
  assert.equal((await call('alice','send',{...send,quote:{digest:1}})).statusCode,400);
});
test('history is duplex and stable at equal timestamps; reading and delivery confirmation are independent',async t=>{
  const {call,advance}=setup(t);
  const a=(await call('alice','send',send)).body.id;
  const quote={messageID:a,senderID:'alice',kind:'text',digest:'hello'};
  const b=(await call('bob','send',{...send,receiver:'alice',quote})).body.id;
  const c=(await call('alice','send',{...send,operation:'next'})).body.id;
  const first=(await call('bob','history',{receiver:'alice',count:2})).body;
  assert.deepEqual(first.messages.map(m=>m.id),[c,b]);
  assert.deepEqual(first.messages[1].quote,quote);
  const more=(await call('bob','history',{receiver:'alice',before:first.next_cursor})).body;
  assert.deepEqual(more.messages.map(m=>m.id),[a]);
  assert.equal(more.more,false);
  assert.equal((await call('eve','history',{receiver:'alice'})).statusCode,403);
  const inbox=(await call('bob','poll')).body.messages;
  await call('bob','ack',{ids:inbox.map(m=>m.delivery_id)});
  const unread=async()=> (await call('bob','conversations')).body.conversations[0].unread;
  assert.equal(await unread(),2);
  assert.equal((await call('bob','unread')).body.unread,2);
  assert.equal((await call('eve','mark-read',{receiver:'alice',through:a})).statusCode,403);
  assert.equal((await call('bob','mark-read',{receiver:'alice',through:a})).statusCode,200);
  assert.equal(await unread(),1);
  const receipts=(await call('alice','receipts',{ids:[a,c]})).body.receipts;
  assert.deepEqual(receipts.map(r=>r.read_count),[1,0]);
  await call('bob','mark-read',{receiver:'alice',through:c},'second');
  assert.equal(await unread(),0);
  assert.equal((await call('bob','unread')).body.unread,0);
  advance(7*86400000);
  assert.deepEqual((await call('alice','history',{receiver:'bob'})).body.messages,[]);
});
test('group read cursors are member specific and cannot be moved via another room',async t=>{
  const {call}=setup(t);
  const direct=(await call('alice','send',send)).body.id;
  const group=(await call('alice','send',{...send,receiver:'',group_id:'team',operation:'g'})).body.id;
  assert.equal((await call('bob','mark-read',{group_id:'team',through:direct})).statusCode,400);
  assert.equal((await call('bob','mark-read',{group_id:'team',through:group})).statusCode,200);
  const reads=await call('alice','receipts',{ids:[group]});
  assert.equal(reads.body.receipts[0].read_count,1);
  assert.deepEqual((await call('alice','group-readers',{id:group})).body,{id:group,read:['bob'],unread:['eve']});
  assert.equal((await call('alice','group-readers',{id:direct})).statusCode,400);
  assert.equal((await call('bob','group-readers',{id:group})).statusCode,400);
  assert.equal((await call('eve','conversations')).body.conversations[0].unread,1);
  assert.equal((await call('other','history',{group_id:'team'})).statusCode,403);
});

test('native group creation requires friends, is idempotent and never borrows an unrelated group',async t=>{
  const {call}=setup(t);
  const request={operation:'create',members:['bob'],name:'Demo'};
  assert.equal((await call('alice','create-group',{...request,members:['eve']})).statusCode,403);
  assert.equal((await call('alice','create-group',{...request,members:['bob','bob']})).statusCode,400);
  const group=await call('alice','create-group',request);
  assert.equal(group.statusCode,200);
  assert.equal(group.body.member_count,2);
  assert.deepEqual(await call('alice','create-group',request),group);
  assert.equal((await call('alice','create-group',{...request,name:'different'})).statusCode,409);
  assert.deepEqual((await call('bob','groups')).body.groups[0],group.body);
  assert.equal((await call('eve','groups')).body.groups.length,1);
  const body={operation:'hello',kind:'text',content:'group test',group_id:group.body.group_id};
  assert.equal((await call('eve','send',body)).statusCode,403);
  assert.equal((await call('bob','send',body)).statusCode,200);
  assert.equal((await call('alice','poll')).body.messages[0].group_id,group.body.group_id);
  assert.equal((await call('eve','poll')).body.messages.length,0);
});

test('group media and quotes stay in the original room, removal revokes the next read',async t=>{
  const {call,objects}=setup(t);
  const create={operation:'create',name:'Docs',members:['bob']};
  const group_id=(await call('alice','create-group',create)).body.group_id;
  const draft={...image,receiver:'',group_id};
  const upload=await call('alice','upload',draft);
  assert.equal(upload.statusCode,200);
  const {file_id}=upload.body;
  objects.set(file_id,27);
  assert.equal((await call('alice','send',{...draft,group_id:'team',file_id})).statusCode,409);
  const sent=await call('alice','send',{...draft,file_id});
  assert.equal(sent.statusCode,200);
  const quote={messageID:sent.body.id,senderID:'alice',kind:'image',digest:'photo.png'};
  const answer={group_id,operation:'reply',kind:'text',content:'reply',quote};
  assert.equal((await call('bob','send',{...answer,group_id:'team'})).statusCode,400);
  assert.equal((await call('bob','send',{...answer,quote:{...quote,senderID:'bob'}})).statusCode,400);
  assert.equal((await call('bob','send',answer)).statusCode,200);
  assert.equal((await call('bob','download',{file_id})).statusCode,200);
  assert.equal((await call('eve','download',{file_id})).statusCode,403);
  assert.equal((await call('eve','group-members',{group_id})).statusCode,403);
  assert.deepEqual((await call('bob','group-members',{group_id})).body.members,['alice','bob']);
  assert.equal((await call('bob','remove-member',{group_id,member:'alice'})).statusCode,403);
  assert.equal((await call('alice','leave-group',{group_id})).statusCode,403);
  assert.equal((await call('alice','remove-member',{group_id,member:'bob'})).statusCode,200);
  assert.equal((await call('bob','download',{file_id})).statusCode,403);
  assert.equal((await call('bob','history',{group_id})).statusCode,403);
  assert.equal((await call('bob','send',answer)).statusCode,403);
  assert.equal((await call('bob','poll')).body.messages.length,0);
  assert.equal((await call('alice','create-group',create)).body.member_count,1);
});

test('member exit is scoped to native groups, trial groups remain read only',async t=>{
  const {call}=setup(t);
  const group_id=(await call('alice','create-group',{operation:'new',name:'Test',members:['bob']})).body.group_id;
  assert.equal((await call('bob','leave-group',{group_id:'team'})).statusCode,403);
  assert.equal((await call('bob','leave-group',{group_id})).statusCode,200);
  assert.equal((await call('bob','group-members',{group_id})).statusCode,403);
  assert.equal((await call('bob','groups')).body.groups.length,1);
});

test('all group media formats retain metadata and independent read cursors on replay',async t=>{
  const {call,objects}=setup(t);
  for (const [kind,name] of [['file','doc.txt'],['image','p.png'],['video','movie.mp4'],['voice','voice.m4a']]) {
    const attachment={kind,name,size:27,sha256:'a'.repeat(64)};
    if (kind==='voice'||kind==='video') attachment.duration=7;
    const draft={operation:kind,group_id:'team',kind,content:'',attachment};
    const {file_id}=(await call('alice','upload',draft)).body;
    assert.ok(file_id);
    objects.set(file_id,27);
    const result=await call('alice','send',{...draft,file_id});
    assert.equal(result.statusCode,200);
    assert.deepEqual(await call('alice','send',{...draft,file_id}),result);
    const [last]=(await call('bob','history',{group_id:'team',count:1})).body.messages;
    assert.deepEqual(last.attachment,attachment);
    assert.equal(last.id,result.body.id);
    await call('bob','mark-read',{group_id:'team',through:last.id});
    assert.deepEqual((await call('alice','group-readers',{id:last.id})).body,
      {id:last.id,read:['bob'],unread:['eve']});
  }
  assert.equal((await call('bob','unread')).body.unread,0);
  assert.equal((await call('eve','unread')).body.unread,4);
});

test('block is login-independent and rejects new direct traffic without mutating friendship or group',async t=>{
  const {call,uploads}=setup(t);
  assert.equal((await call('bob','block',{peer:'bob'})).statusCode,400);
  for(let i=0;i<2;i++) assert.equal((await call('bob','block',{peer:'alice'})).statusCode,200);
  assert.deepEqual((await call('bob','blocked',{},'phone')).body.users,['alice']);
  assert.deepEqual((await call('alice','blocked')).body.users,[]);
  assert.equal((await call('alice','send',send)).statusCode,403);
  assert.equal((await call('alice','send',{...send,kind:'custom'})).statusCode,403);
  assert.equal((await call('alice','upload',image)).statusCode,403);
  assert.equal(uploads.length,0);
  assert.equal((await call('alice','send',{...send,operation:'g',receiver:'',group_id:'team'})).statusCode,200);
  assert.equal((await call('bob','unblock',{peer:'alice'})).statusCode,200);
  assert.equal((await call('alice','send',send)).statusCode,200);
});

test('clear history is local to the signed-in account and room, preserving retry receipts',async t=>{
  const {call}=setup(t);
  const sent=await call('alice','send',send);
  const response={...send,receiver:'alice',operation:'answer'};
  await call('bob','send',response);
  await call('alice','send',{...send,operation:'g',receiver:'',group_id:'team'});
  const clear={receiver:'alice',operation:'clear-1'};
  assert.equal((await call('bob','clear-history',clear)).statusCode,200);
  assert.deepEqual((await call('bob','history',{receiver:'alice'},'phone')).body.messages,[]);
  assert.equal((await call('alice','history',{receiver:'bob'})).body.messages.length,2);
  assert.equal((await call('bob','unread')).body.unread,1);
  assert.deepEqual(await call('alice','send',send),sent);
  assert.equal((await call('bob','poll')).body.messages.length,1);
  await call('alice','send',{...send,operation:'fresh'});
  assert.equal((await call('bob','clear-history',clear)).statusCode,200);
  assert.equal((await call('bob','history',{receiver:'alice'})).body.messages.length,1);
  assert.equal((await call('bob','clear-history',{group_id:'team',operation:'clear-1'})).statusCode,409);
});

test('native presence is friend-scoped, expires and never reports blocked peers',async t=>{
  const {call,advance}=setup(t);
  const status=async()=>call('bob','user-status',{users:['alice','eve']});
  assert.deepEqual((await status()).body.status,{alice:'offline'});
  await call('alice','poll');
  assert.deepEqual((await status()).body.status,{alice:'online'});
  await call('alice','block',{peer:'bob'});
  assert.deepEqual((await status()).body.status,{});
  await call('alice','unblock',{peer:'bob'});
  advance(46000);
  assert.deepEqual((await status()).body.status,{alice:'offline'});
  assert.equal((await call('bob','user-status',{users:Array(101).fill('alice')})).statusCode,400);
});

test('message lookup follows the current mailbox and has no delivery or read side effects',async t=>{
  const {call}=setup(t);
  const first=(await call('alice','send',send)).body.id;
  const second=(await call('alice','send',{...send,operation:'two'})).body.id;
  const ids=[second,'absent',first];
  const find=user=>call(user,'find-messages',{ids});
  assert.deepEqual((await find('eve')).body.messages,[]);
  const rows=(await find('bob')).body.messages;
  assert.deepEqual(rows.map(row=>row.id),[second,first]);
  assert.ok(rows.every(row=>!row.delivery_id));
  assert.equal((await call('bob','unread')).body.unread,2);
  assert.equal((await call('bob','poll')).body.messages.length,2);
  await call('bob','clear-history',{receiver:'alice',operation:'clear'});
  assert.deepEqual((await find('bob')).body.messages,[]);
  assert.equal((await find('alice')).body.messages.length,2);
  assert.equal((await call('bob','find-messages',{ids:Array(101).fill(first)})).statusCode,400);
});
