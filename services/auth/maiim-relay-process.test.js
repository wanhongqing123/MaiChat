// Synthetic account service in a separate process; real production routers,
// real account checks and a transient SQLite mailbox on loopback only.
'use strict';
const {fork}=require('node:child_process');
const {once}=require('node:events');
const {join}=require('node:path');
const test=require('node:test');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
const {createServer,createAccountAuthorizer,createFriendAccess}=require('./session-sync-server');

test('HTTP: iOS A to Mac B to Windows B, correlated receipt and reply back to A', {timeout:25000},async t=>{
  const child=fork(join(__dirname,'fixtures/maiim-account-process.js'),['relay'],
    {stdio:['ignore','ignore','inherit','ipc']});
  t.after(()=>{if (child.connected) child.disconnect();});
  const [{port,a,b,host}]=await once(child,'message');
  const auth='http://127.0.0.1:'+port;
  const db=openSessionSyncStore(':memory:');
  const authorize=createAccountAuthorizer(auth),friendAccess=createFriendAccess(auth);
  const sync=createSessionSyncService({db,authorize,chat:{friendAccess},relay:{friendAccess}});
  const server=createServer(sync,authorize);
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  t.after(async()=>{await new Promise(done=>server.close(done));db.close();});
  const origin='http://127.0.0.1:'+server.address().port+'/v1/session-sync/';
  const call=async(access,path,body,status=200)=>{
    const response=await fetch(path.startsWith('/')?auth+path:origin+path,{
      method:body?'POST':'GET',headers:{'content-type':'application/json',authorization:'Bearer '+access},
      body:body?JSON.stringify(body):undefined});
    const data=await response.json();
    assert.equal(response.status,status,path+' '+(data.errorCode||''));
    return data;
  };
  const control=(who,action,body={},status)=>call(who,'im/relay/'+action,{transport:'maiim',...body},status);
  const friend=await call(a,'/v1/friends/requests',{account:'test_bob'},201);
  await call(b,'/v1/friends/requests/'+friend.request_id+'/accept',{});
  await call(b,'presence',{device_id:'b_mac',name:'Mac',maiim_version:1,sessions:[]});
  await call(host,'presence',{device_id:'b_win',name:'Windows',maiim_version:1,
    sessions:[{id:'room',title:'personal',updated_at:1}]});
  const {sessions:[entry]}=await call(b,'sessions');
  const {share}=await control(b,'grant',{peer:'test_alice',label:'demo',allow_text_result:true,
    target:{slot:entry.device_slot,login:entry.login_session_id,session:entry.id,epoch:entry.session_epoch}});
  const visible=await control(a,'list',{peer:'test_bob'});
  assert.equal(visible.grants[0].share,share);
  assert(!JSON.stringify(visible).includes('personal'));
  const {frame}=await control(a,'prepare',{peer:'test_bob',share,id:'sample',text:'input'});
  async function c2c(from,to,target,packet) {
    const body={operation:packet.id,receiver:target,kind:'custom',content:JSON.stringify(packet)};
    const first=await call(from,'im/send',body);
    assert.deepEqual(await call(from,'im/send',body),first);
    const {messages:[mail]}=await call(to,'im/poll',{});
    const payload={peer:mail.sender,share,frame:JSON.parse(mail.content)};
    const accepted=await control(to,'receive',payload);
    await call(to,'im/ack',{ids:[mail.delivery_id]});
    return accepted;
  }
  assert.equal((await c2c(a,b,'test_bob',frame)).accepted,true);
  assert.deepEqual((await call(host,'im/poll',{})).messages,[]);
  const inputs=(await call(host,'poll?wait_ms=0')).messages;
  assert.equal(inputs.length,1);
  const input=inputs[0];
  assert.equal(input.payload.text,'input');
  await call(host,'session.commit',{from_slot:input.from_slot,from_login_session_id:input.from_login_session_id,
    session_id:'room',session_epoch:input.session_epoch,input_id:input.id,request_id:input.payload.request_id,
    result:{ok:true,user_message_id:'u',turnId:'one'}});
  await call(host,'publish',{session_id:'room',messages:[{id:'answer',role:'assistant',sessionId:'room',
    turnId:'one',completed:Date.now(),active:false,parts:[{id:'text',kind:'text',text:'reply'}]}]});
  const out=(await control(b,'pending')).pending;
  assert.deepEqual(out.map(x=>x.frame.kind),['receipt','result']);
  for (const item of out) {
    const reply=await c2c(b,a,'test_alice',item.frame);
    assert.equal(reply.replyTo,frame.id);
    await control(b,'confirm',{peer:'test_alice',share,id:item.frame.id});
  }
  assert.equal((await control(b,'pending')).pending.length,0);
  await call(a,'/v1/friends/remove',{account:'test_bob'});
  await control(a,'prepare',{peer:'test_bob',share,id:'new',text:'input'},403);
});
