'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {createHash,randomBytes}=require('node:crypto');
const {openSessionSyncStore}=require('./session-sync-store');
const {createStudioMaiIM}=require('./studio-maiim');
const {sessionPush}=require('./maiim-push');

function setup(t) {
  const db=openSessionSyncStore(':memory:');
  let time=1800000000000;
  const now=()=>time;
  const device='fixture-mac',account='tester',grant='grant-a';
  const work={device,account,sender:'machine',grant_id:grant,expires:time+3600000,
    devices:[],receiver:'studio:'+grant};
  work.devices=[{device_id:device,im_user_id:work.sender,transport:'maiim',grant_id:grant,expires:work.expires}];
  const owner=login=>({device:'owner',account,expires:work.expires,receiver:'login:'+
    createHash('sha256').update(login).digest('hex'),devices:[{device_id:device,
      transport:'maiim',grant_id:grant,expires:work.expires}]});
  const service=createStudioMaiIM({db,now,json:(status,body)=>({status,body}),authorize:async actor=>actor});
  const sends=[];
  let code=200;
  const push=sessionPush(db,{mode:'sandbox',close(){},async send(token,summary){
    sends.push(summary);return code;
  }},now,null,true);
  t.after(()=>{push.close();db.close();});
  function bind(slot='ios_phone',studio=true,login='phone') {
    db.prepare('INSERT OR REPLACE INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen,all_room_viewer) VALUES(?,?,?,?,?,?,?)')
      .run(account,slot,login,'client','name',now(),slot);
    push.bind({slot,accountId:account,loginSessionId:login},slot,
      {enabled:true,mode:'sandbox',studio,token:randomBytes(32).toString('hex')});
  }
  let seq=0;
  async function send(kind='result',session='owned',text='private',id='m'+(++seq)) {
    const frame={ns:'maistudio.session',v:1,kind,id,text,replyTo:'request',
      from:{device,session},to:{device:'owner',session:'inbox'}};
    const r=await service.handle('send',{frame},work);
    assert.equal(r.status,200);
    return r.body.id;
  }
  return {db,bind,sends,send,publish:frame=>service.handle('send',{frame},work),code:v=>{code=v;},tick:async(ms=4000)=>{time+=ms;await push.tick();},
    ack:(id,login)=>service.handle('ack',{ids:[id]},owner(login)),
    poll:()=>service.handle('poll',{},owner('phone'))};
}

test('Studio locks to the originating room, coalesces per session and leaves inbox delivery intact',async t=>{
  const f=setup(t);
  f.bind();
  const id=await f.send();
  await f.send('result','owned','private','m1');
  await f.send('error');
  await f.ack(id,'mac');
  await f.tick(1000);
  assert.deepEqual(f.sends,[]);
  await f.tick();
  await f.tick();
  assert.deepEqual(f.sends,[{studio:true,room:'ede71f2f2c491762893b498245b585a89abdb4de03a2399f36f828e4e5bca028'}]);
  assert.equal((await f.poll()).body.messages.length,2);
  await f.send('progress','other','{"state":"approval"}');
  await f.tick();
  assert.equal(f.sends.length,1);
  await f.send('result','other');
  await f.tick();
  assert.equal(f.sends.length,2);
  assert.notEqual(f.sends[1].room,f.sends[0].room);
});

test('Studio excludes old builds, read notifications, catalog, receipts, fragments and running statuses',async t=>{
  const f=setup(t);
  f.bind('ios_phone',false);
  await f.send();
  await f.tick();
  f.bind();
  for(const kind of ['receipt','session']) await f.send(kind);
  for(const text of ['{"state":"item"}','{"state":"running"}','{"messageVersion":1}']) await f.send('progress','owned',text);
  await f.ack(await f.send(),'phone');
  await f.tick();
  assert.deepEqual(f.sends,[]);
  await f.send('progress','owned','{"state":"question"}');
  await f.send('error');
  await f.send('progress','owned','{"messageVersion":1,"parts":[{"kind":"tool"}]}');
  await f.tick();
  assert.equal(f.sends.length,0);
});

test('Studio honors per-login ACK and retries, removes invalid registrations and ignores replaced logins',async t=>{
  const f=setup(t);
  f.bind();
  f.bind('tablet',true,'tablet');
  await f.ack(await f.send(),'phone');
  f.code(503);
  await f.tick();
  assert.equal(f.sends.length,1);
  await f.tick();
  assert.equal(f.sends.length,1);
  f.code(410);
  await f.tick(60001);
  assert.equal(f.sends.length,2);
  assert.equal(f.db.prepare('SELECT COUNT(*) AS n FROM maiim_push').get().n,1);
  await f.send();
  f.db.exec("UPDATE sync_devices SET login_session_id='new'");
  await f.tick();
  assert.equal(f.sends.length,2);
});

test('disabling a Studio registration drops its backlog without consuming delayed mail',async t=>{
  const f=setup(t);
  f.bind();
  await f.send();
  f.bind('ios_phone',false);
  await f.tick();
  f.bind();
  await f.tick();
  assert.deepEqual(f.sends,[]);
  assert.equal((await f.poll()).body.messages.length,1);
  await f.send('result','updated');
  await f.tick();
  assert.equal(f.sends.length,1);
});


test('desktop public finals alert once, even when the terminal precedes fragments, with no owner mail',async t=>{
  // Capture the real JSON sink to verify the notice-to-provider join.
  const events=[];
  t.mock.method(console,'error',line=>events.push(JSON.parse(line)));
  const f=setup(t);
  f.bind();
  const turn='desktop-12345678-1234-4abc-8def-123456789abc',id='final-'+'a'.repeat(64);
  const base={ns:'maistudio.session',v:1,from:{device:'fixture-mac',session:'owned'},
    to:{device:'owner',session:'inbox'},replyTo:turn};
  const marker={...base,id:'end-'+id,kind:'result',text:'end'};
  const part=index=>({...base,id:'m'+index,kind:'progress',text:JSON.stringify({
    messageVersion:1,id,sessionId:'owned',turnId:turn,role:'assistant',active:false,seq:1,
    fragment:{index,count:2},parts:[{id,kind:'text',text:'private text'}]})});
  for (const frame of [marker,part(2),part(2)]) assert.equal((await f.publish(frame)).status,200);
  await f.tick();
  assert.equal(f.sends.length,0);
  await f.publish(part(1));await f.tick();
  await f.publish(marker);await f.tick();
  assert.equal(f.sends.length,1);
  assert.deepEqual((await f.poll()).body.messages,[]);
  const short={...base,id:'short',replyTo:'desktop-22345678-1234-4abc-8def-123456789abc',kind:'result',text:'private short'};
  await f.publish(short);await f.tick();await f.publish(short);await f.tick();
  assert.equal(f.sends.length,2);
  assert.ok(!JSON.stringify(f.sends).includes('private'));
  const notices=events.filter(e=>e.notice).map(e=>e.notice);
  assert.equal(notices.length,2);
  assert.deepEqual(events.filter(e=>e.reason==='provider_accepted').flatMap(e=>e.items),notices);
  assert.doesNotMatch(JSON.stringify(events),/private|fixture-mac|12345678-/);
  assert.deepEqual((await f.poll()).body.messages,[]);
});

test('Studio and Creator share a single device push budget without losing either route',async t=>{
  const f=setup(t);
  f.bind();
  await f.send();
  f.db.prepare("INSERT INTO maiim_pending VALUES('tester','ios_phone',?,'answer','creator','{}',0,?,?,4)")
    .run('a'.repeat(64),1800000000001,1800000060000);
  await f.tick();
  assert.equal(f.sends.length,1);
  assert.equal(f.sends[0].studio,true);
  await f.tick();
  assert.equal(f.sends.length,2);
  assert.equal(f.sends[1].room,'a'.repeat(64));
  await f.tick();
  assert.equal(f.sends.length,2);
});
