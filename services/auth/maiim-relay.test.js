'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {mkdtempSync,rmSync}=require('node:fs');
const {tmpdir}=require('node:os');
const {join}=require('node:path');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');

async function fixture(t,{transport='maiim',room='work',enabled=true}={}) {
  const dir=mkdtempSync(join(tmpdir(),'maiim-relay-'));
  let db,service,time=1800000000000,epoch='friend1';
  const ids={a:['alice','ios_phone'],b:['bob','mac'],other:['bob','tablet'],host:['bob','windows'],
    replacement:['bob','windows'],c:['charlie','ios_phone'],a2:['alice','tablet']};
  const identity=key=>({accountId:ids[key][0],slot:ids[key][1],loginSessionId:key,imUserId:ids[key][0]});
  const friendAccess=async ({key},req)=>[identity(key).imUserId,req.peer_im_id].sort().join()==='alice,bob' &&
    epoch?{peer:req.peer_im_id,epoch}:null;
  const restart=()=>{
    db?.close();
    db=openSessionSyncStore(join(dir,'test.db'));
    service=createSessionSyncService({db,authorize:async h=>identity(h.key),now:()=>time,
      chat:{friendAccess},relay:enabled?{friendAccess}:null});
  };
  restart();
  t.after(()=>{db.close();rmSync(dir,{recursive:true,force:true});});
  const call=(key,op,body={})=>service.handle({headers:{key},body,path:'/v1/session-sync/'+op,
    method:['sessions','poll'].includes(op)?'GET':'POST'});
  const relay=(k,action,args={})=>call(k,'im/relay/'+action,{transport,...args});
  const presence=(key,rooms=[])=>call(key,'presence',{device_id:'dev-'+key,name:key,
    sessions:rooms.map(id=>({id,title:'private-workspace-title',updated_at:1})),maiim_version:1,maiim_actions:1});
  await presence('a',['source']);
  await presence('b');
  await presence('other');
  await presence('host',[room]);
  const entry=(await call('b','sessions')).body.sessions.find(r=>r.id===room);
  const target={slot:'windows',login:'host',session:room,epoch:entry.session_epoch||entry.invoke_epoch};
  const request={peer:'alice',target,allow_text_result:true,label:'shared'};
  const grant=await relay('b','grant',request);
  const {share}=grant.body;
  const prompt={peer:'bob',share,id:'original',text:'question',source_session:'source'};
  const prepare=async(extra={})=>relay('a','prepare',{...prompt,...extra});
  const receive=(frame,k='b',extra={})=>relay(k,'receive',{share,frame,peer:k.startsWith('a')?'bob':'alice',...extra});
  const poll=async()=> (await call('host','poll')).body.messages.filter(r=>['session.input','session.invoke'].includes(r.kind));
  const commit=(item,result={ok:true,user_message_id:'user1',turnId:'turn1'})=>item.kind==='session.invoke'
    ? call('host','session.resolve',{request_id:item.client_message_id,invoke_epoch:item.invoke_epoch,input_id:item.id,result})
    : call('host','session.commit',{input_id:item.id,request_id:item.payload.request_id,session_id:room,
       from_slot:'mac',from_login_session_id:'b',session_epoch:item.session_epoch,result});
  const publish=(overrides={})=>call('host','publish',{session_id:room,messages:[
    {id:'answer',sessionId:room,turnId:'turn1',completed:time,active:false,role:'assistant',
     parts:[{kind:'tool',text:'private',path:'/private'},{kind:'text',text:'answer!'}],...overrides}]});
  return {dir,call,relay,presence,grant,request,share,prompt,prepare,receive,poll,commit,publish,restart,
    advance:ms=>time+=ms,friend:value=>epoch=value,get db(){return db;}};
}

for (const transport of ['maiim','tencent']) for (const room of ['work','hcx_connector']) {
  test(transport+' / '+room+' one owner admission and scoped reply after restart',async t=>{
    const f=await fixture(t,{transport,room});
    assert.equal(f.grant.statusCode,200);
    const list=await f.relay('a','list',{peer:'bob'});
    assert.deepEqual(list.body.grants,[f.grant.body]);
    assert.deepEqual(Object.keys(f.grant.body).sort(),['expires','label','share']);
    const {frame}=(await f.prepare()).body;
    assert.equal((await f.receive(frame,'other')).statusCode,403);
    assert.equal((await f.receive({...frame,text:'changed'})).statusCode,403);
    assert.equal((await f.receive(frame,'b',{transport:transport==='maiim'?'tencent':'maiim'})).statusCode,403);
    const [one,two]=await Promise.all([f.receive(frame),f.receive(frame)]);
    assert.equal(one.statusCode,200);
    assert.equal(two.body.duplicate,true);
    assert.equal((await f.prepare()).body.state,'accepted');
    assert.equal((await f.prepare({text:'new'})).statusCode,409);
    const inputs=await f.poll();
    assert.equal(inputs.length,1);
    assert.equal(inputs[0].payload.text,'question');
    assert.equal((await f.commit(inputs[0])).statusCode,200);
    assert.equal((await f.publish({turnId:'other'})).statusCode,200);
    assert.equal((await f.publish({active:true})).statusCode,200);
    assert.deepEqual((await f.relay('b','pending')).body.pending.map(x=>x.frame.kind),['receipt']);
    assert.equal((await f.publish()).statusCode,200);
    f.restart();
    assert.equal((await f.receive(frame)).body.duplicate,true);
    assert.equal((await f.poll()).length,0);
    const {pending}=(await f.relay('b','pending')).body;
    assert.deepEqual(pending.map(x=>x.frame.kind),['receipt','result']);
    assert.equal(pending[1].frame.text,'answer!');
    assert(!JSON.stringify(pending).includes('private'));
    for(const {frame:result} of pending){
      assert.equal((await f.receive(result,'a2')).statusCode,403);
      assert.equal((await f.receive({...result,text:'changed'},'a')).statusCode,403);
      assert.deepEqual((await f.receive(result,'a')).body,{display:true,replyTo:'original',source_session:'source'});
      assert.equal((await f.relay('b','confirm',{peer:'alice',share:f.share,id:result.id})).statusCode,200);
    }
    assert.deepEqual((await f.relay('b','pending')).body.pending,[]);
    assert.equal(f.db.prepare('SELECT count(*) FROM maiim_session_receipts').pluck().get(),1);
  });
}
test('closed by default, old friendship and old host login never grant access',async t=>{
  const closed=await fixture(t,{enabled:false});
  assert.equal(closed.grant.statusCode,404);
  const f=await fixture(t);
  assert.equal((await f.relay('b','grant',{...f.request,peer:'charlie'})).statusCode,403);
  assert.equal((await f.prepare({source_session:'foreign'})).statusCode,403);
  const {frame}=(await f.prepare()).body;
  f.friend('new-friendship');
  assert.equal((await f.receive(frame)).statusCode,403);
  f.friend('friend1');
  await f.presence('replacement',['work']);
  assert.equal((await f.receive(frame)).statusCode,403);
  assert.equal((await f.call('b','friend-session',{})).statusCode,404);
});
test('withdrawal before handoff cancels only its own queued input',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  await f.receive(frame);
  assert.equal((await f.relay('b','revoke',{peer:'alice',share:f.share})).statusCode,200);
  assert.equal((await f.receive(frame)).statusCode,403);
  assert.equal((await f.poll()).length,0);
});
test('expiry after collection never claims failure or resubmits the input',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  await f.receive(frame);
  const [input]=await f.poll();
  assert.ok(input);
  f.advance(900001);
  assert.equal((await f.receive(frame)).statusCode,403);
  assert.deepEqual((await f.relay('b','pending')).body.pending,[]);
  assert.equal((await f.poll()).length,0);
});

test('actual custom C2C delivery carries both legs without exposing ordinary history, unread or replies as inputs',async t=>{
  const f=await fixture(t);
  async function transit(from,to,packet,peer) {
    const send=await f.call(from,'im/send',{operation:packet.id,kind:'custom',receiver:peer,content:JSON.stringify(packet)});
    assert.equal(send.statusCode,200);
    const inbox=await f.call(to,'im/poll');
    const item=inbox.body.messages.find(row=>row.id===send.body.id);
    assert.ok(item);
    const frame=JSON.parse(item.content);
    const accepted=await f.relay(to,'receive',{share:frame.share,peer:item.sender,frame});
    assert.equal(accepted.statusCode,200);
    await f.call(to,'im/ack',{ids:[item.delivery_id]});
    return accepted.body;
  }
  const {frame}=(await f.prepare()).body;
  assert.equal((await transit('a','b',frame,'bob')).accepted,true);
  const [input]=await f.poll();
  await f.commit(input);
  await f.publish();
  const {pending}=(await f.relay('b','pending')).body;
  for (const {frame:reply} of pending) {
    assert.equal((await transit('b','a',reply,'alice')).display,true);
    await f.relay('b','confirm',{peer:'alice',share:f.share,id:reply.id});
  }
  assert.deepEqual(pending.map(x=>x.frame.kind),['receipt','result']);
  assert.deepEqual(await f.poll(),[]);
  assert.equal((await f.call('a','im/unread')).body.unread,0);
  assert.deepEqual((await f.call('b','im/conversations')).body.conversations,[]);
  assert.deepEqual((await f.call('a','im/history',{receiver:'bob'})).body.messages,[]);
});

test('replacement of the nominated forwarder cancels pending input before host collection',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  assert.equal((await f.receive(frame)).body.accepted,true);
  await f.call('b','presence',{device_id:'new-install',name:'other',sessions:[],maiim_version:1,maiim_actions:1});
  assert.deepEqual(await f.poll(),[]);
});

test('queued host can attribute a later turn only to the committed user row',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  await f.receive(frame);
  const [input]=await f.poll();
  await f.commit(input,{ok:true,user_message_id:'real'});
  await f.publish({role:'user',id:'unrelated'});
  await f.publish();
  assert.deepEqual((await f.relay('b','pending')).body.pending.map(x=>x.frame.kind),['receipt']);
  await f.publish({role:'user',id:'real'});
  await f.publish({id:'final'});
  assert.deepEqual((await f.relay('b','pending')).body.pending.map(x=>x.frame.kind),['receipt','result']);
});

test('source Session deletion and recreation do not authorize the original command',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  await f.presence('a');
  await f.presence('a',['source']);
  assert.equal((await f.receive(frame)).statusCode,403);
  assert.deepEqual(await f.poll(),[]);
});

test('an owner may withdraw an outstanding grant even after losing friendship',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  await f.receive(frame);
  f.friend(null);
  assert.equal((await f.relay('b','revoke',{peer:'alice',share:f.share})).statusCode,200);
  assert.deepEqual(await f.poll(),[]);
});

test('deletion preview is read-only and requester deletion removes undelivered relay input',async t=>{
  const f=await fixture(t);
  const {frame}=(await f.prepare()).body;
  await f.receive(frame);
  const requestId='aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa';
  const env={MAICHAT_AUTH_DB_PATH:join(f.dir,'account.db'),MAICHAT_SESSION_SYNC_DB_PATH:join(f.dir,'test.db')};
  const auth=new (require('better-sqlite3'))(env.MAICHAT_AUTH_DB_PATH);
  auth.exec("CREATE TABLE account_deletion_requests(id TEXT PRIMARY KEY,account_id TEXT,status TEXT)");
  auth.prepare("INSERT INTO account_deletion_requests VALUES(?,'alice','pending')").run(requestId);
  auth.close();
  const {main}=require('./purge-session-sync-account');
  const count=()=>f.db.prepare("SELECT count(*) n FROM maiim_relay_requests").get().n;
  main([requestId],env);
  assert.equal(count(),1);
  main(['--execute',requestId],env);
  assert.equal(count(),0);
  assert.deepEqual(await f.poll(),[]);
  assert.equal(f.db.prepare("SELECT count(*) n FROM sync_sessions WHERE account_id='bob'").get().n,1);
});
