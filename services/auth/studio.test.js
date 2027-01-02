// All identities, SMS challenges, witnesses and signatures are local and ephemeral.
'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { randomUUID, randomBytes, createHash } = require('node:crypto');
const { openStore } = require('./store');
const { createAuthService } = require('./service');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
const { localStudio } = require('./studio-local');

function proof(device = randomUUID()) {
  const bytes = randomBytes(32);
  const base = { app_id: 'maistudio', device_id: device };
  return { start: { ...base, platform:'mac', device_name:'测试 Mac',
      code_challenge:createHash('sha256').update(bytes).digest('base64url') },
    poll: { ...base, verifier:bytes.toString('base64url') } };
}
function fixture(t, options = {}) {
  const db = openStore(':memory:');
  t.after(() => db.close());
  let clock = Date.now(), code;
  const imports = [];
  const service = createAuthService({ db, now:()=>clock, sdkAppId:1,
    secret:randomBytes(32).toString('hex'), imSecret:randomBytes(32).toString('hex'),
    sms:{ async send(_,value) {code=value;} },
    studio:{ provision:async id=>{imports.push(id);return true;},...options } });
  const messages=openSessionSyncStore(':memory:');
  t.after(()=>messages.close());
  const sync=createSessionSyncService({db:messages,now:()=>clock,authorize:async()=>null,
    studio:{authorize:service.authorizeStudio,storage:options.storage}});
  const call = (path,body,token) => (path.startsWith('studio/maiim/')?sync:service).handle({ path:'/v1/auth/'+path,
    method:body?'POST':'GET', body, ip:'127.0.0.1', headers:token?{authorization:'Bearer '+token}:{} });
  async function login(phone='13900000001') {
    const b={phone,age_confirmed_14_plus:true};
    const first=await call('sms/challenge',b);
    const r=await call('sms/verify',{...b,code,challenge_id:first.body.challenge_id,device_slot:'ios_phone'});
    assert.equal(r.statusCode,200);
    return r.body.access_token;
  }
  async function scan(token,id,app='studio',platform='mac') {
    const {start,poll}=proof(id);
    const r=await call(app+'/request',{...start,platform});
    assert.equal(r.statusCode,200);
    const {request_id,display_code}=r.body;
    const info=await call(app+'/request/'+request_id,null,token);
    assert.equal(info.body.display_code,display_code);
    return { decision:{request_id,display_code}, poll:{...poll,request_id} };
  }
  async function authorize(token,id,app='studio',platform='mac') {
    const b=await scan(token,id,app,platform);
    assert.equal((await call(app+'/approve',b.decision,token)).statusCode,200);
    const r=await call(app+'/claim',b.poll);
    assert.equal(r.statusCode,200);
    return r.body;
  }
  return { db,messages,call,login,scan,authorize,imports,advance:n=>{clock+=n;} };
}

test('isolated phone approves a single Studio installation without evicting Mac or sharing owners',async t=>{
  const {call,login,authorize,imports,scan}=fixture(t);
  const a=await login(), b=await login('13900000002');
  const mac=await authorize(a,'original','desktop');
  const first=await authorize(a,'studio-a'), second=await authorize(a,'studio-b');
  const other=await authorize(b,'studio-a');
  assert.notEqual(first.owner_id,other.owner_id);
  assert.notEqual(first.im.self,other.im.self);
  assert.deepEqual(second.im.peers,{'studio-a':first.im.self});
  assert.equal(first.im.mock,undefined);
  assert.deepEqual(other.im.peers,{});
  assert.deepEqual(imports,[first.im.self,second.im.self,other.im.self]);
  const repeated=await authorize(a,'studio-a');
  assert.equal(repeated.im.self,first.im.self);
  assert.deepEqual(repeated.im.peers,{'studio-b':second.im.self});
  assert.equal(imports.length,3);
  assert.deepEqual((await call('studio/devices',null,b)).body.devices.map(d=>d.im_user_id),[other.im.self]);
  assert.equal((await call('studio/devices',null,a)).body.devices.length,2);
  assert.equal((await call('me',null,mac.access_token)).statusCode,200);
  const win=await authorize(a,'pc','desktop','windows');
  const waiting=await scan(a,'pending');
  for (const desktop of [mac,win]) {
    const devices=await call('studio/devices',null,desktop.access_token);
    assert.equal(devices.statusCode,200);
    assert.equal(devices.body.owner_id,first.owner_id);
    assert.equal(devices.body.human,first.im.human);
    assert.deepEqual(devices.body.devices.map(d=>d.im_user_id),[first.im.self,second.im.self]);
    for(const op of ['approve','deny']) {
      assert.equal((await call('studio/'+op,waiting.decision,desktop.access_token)).statusCode,403);
    }
    assert.equal((await call('studio/request/'+waiting.poll.request_id,null,desktop.access_token)).statusCode,403);
  }
  await call('logout',{},mac.access_token);
  assert.equal((await call('studio/devices',null,mac.access_token)).statusCode,401);
  assert.equal((await call('studio/devices')).statusCode,401);
});

test('scanner, code, app, verifier, device, decision and expiry are bound',async t=>{
  const {call,login,scan,advance}=fixture(t);
  const a=await login(),b=await login('13900000002');
  const {decision,poll}=await scan(a,'device');
  assert.equal((await call('studio/approve',decision)).statusCode,401);
  assert.equal((await call('studio/approve',decision,b)).statusCode,403);
  assert.equal((await call('studio/approve',{...decision,display_code:'bad'},a)).statusCode,403);
  assert.equal((await call('studio/claim',{...poll,app_id:'other'})).statusCode,400);
  assert.equal((await call('studio/claim',{...poll,device_id:'other'})).statusCode,403);
  assert.equal((await call('studio/cancel',{...poll,verifier:proof().poll.verifier})).statusCode,403);
  assert.equal((await call('studio/claim',poll)).body.status,'scanned');
  await call('studio/deny',decision,a);
  assert.equal((await call('studio/claim',poll)).body.status,'denied');
  assert.equal((await call('studio/approve',decision,a)).statusCode,409);
  const next=await scan(a,'device');
  advance(120001);
  assert.equal((await call('studio/approve',next.decision,a)).statusCode,410);
  assert.equal((await call('studio/claim',next.poll)).statusCode,410);
});

test('cancel while IM is pending prevents late enrollment and concurrent credential claims',async t=>{
  let resolve;
  const {call,login,scan}=fixture(t,{ provision:()=>new Promise(done=>{resolve=done;}) });
  const a=await login(),{decision,poll}=await scan(a,'phone-a');
  await call('studio/approve',decision,a);
  const first=call('studio/claim',poll);
  assert.equal((await call('studio/claim',poll)).statusCode,202);
  assert.equal((await call('studio/cancel',poll)).statusCode,200);
  resolve(true);
  assert.equal((await first).statusCode,410);
  assert.deepEqual((await call('studio/devices',null,a)).body.devices,[]);
});

test('paired Studio UI fixture publishes only its invitation and readiness',async t=>{
  let current;
  const s=localStudio({pairedWorkstation:()=>current});
  await new Promise(done=>s.listen(0,'127.0.0.1',done));
  t.after(()=>s.close());
  const url='http://127.0.0.1:'+s.address().port+'/__test/paired-studio';
  assert.equal((await fetch(url)).status,404);
  current={request:'invitation',device:'desktop',marker:'run',ready:false,extra:'not shared'};
  const pending=await fetch(url);
  assert.equal(pending.headers.get('cache-control'),'no-store');
  assert.deepEqual(await pending.json(),{request:'invitation',device:'desktop',marker:'run',ready:false});
  current.ready=true;
  assert.equal((await (await fetch(url)).json()).ready,true);
  assert.equal((await fetch(url,{method:'POST'})).status,404);
  assert.equal((await fetch(url,{headers:{origin:'https://example.invalid'}})).status,403);
});

test('loopback service uses explicit mock, one-time claim, no chat or regular auth endpoints',async t=>{
  const s=localStudio();
  await new Promise(done=>s.listen(0,'127.0.0.1',done));
  t.after(()=>s.close());
  async function send(path,body,token){
    const r=await fetch('http://127.0.0.1:'+s.address().port+path,{
      method:body?'POST':'GET',body:JSON.stringify(body),
      headers:token?{authorization:'Bearer '+token}:{} });
    assert.equal(r.headers.get('cache-control'),'no-store');
    return {status:r.status,...await r.json()};
  }
  const p='/v1/auth/studio/';
  assert.equal((await send('/__test/paired-studio')).status,404);
  const {start,poll}=proof();
  const {request_id,qr_png_base64,display_code}=await send(p+'request',start);
  assert.match(qr_png_base64,/^iVBORw0KGgo/);
  assert.match(display_code,/^\d{6}$/);
  const phone=await send('/__test/phone',{});
  const token=phone.access_token;
  assert.equal((await send('/v1/auth/me',undefined,token)).status,404);
  const body={...poll,request_id};
  assert.equal((await send(p+'claim',body)).status,'pending');
  await send(p+'request/'+request_id,undefined,token);
  await send(p+'approve',{request_id,display_code},token);
  assert.equal((await send(p+'claim',body)).im.mock,true);
  assert.equal((await send(p+'claim',body)).status,'expired');
});

test('slow IM preparation never consumes the grant after a pending response',async t=>{
  let done;
  const {call,login,scan,advance}=fixture(t,{pollAfterMs:5, provision:()=>new Promise(resolve=>{done=resolve;})});
  const token=await login();
  const {decision,poll}=await scan(token,'slow');
  await call('studio/approve',decision,token);
  assert.equal((await call('studio/claim',poll)).statusCode,202);
  done(true);
  await new Promise(resolve=>setImmediate(resolve));
  assert.deepEqual((await call('studio/devices',null,token)).body.devices,[]);
  const claim=await call('studio/claim',poll);
  assert.equal(claim.statusCode,200);
  assert.equal((await call('studio/claim',poll)).statusCode,410);
  advance(3600001);
  assert.deepEqual((await call('studio/devices',null,token)).body.devices,[]);
});

test('revoking the scanning phone or failing device import prevents grant',async t=>{
  let fail=true;
  const {call,login,scan}=fixture(t,{provision:async()=>{if(fail)throw Error('offline');return true;}});
  const a=await login();
  const {decision,poll}=await scan(a,'one');
  await call('studio/approve',decision,a);
  assert.equal((await call('studio/claim',poll)).statusCode,503);
  assert.deepEqual((await call('studio/devices',null,a)).body.devices,[]);
  fail=false;
  await call('logout',{},a);
  assert.equal((await call('studio/claim',poll)).statusCode,403);
});


test('Windows and Mac sign in with no friendship writes even if an older host supplies a writer',async t=>{
  let writes=0;
  const {login,authorize,call,advance,imports}=fixture(t,{friend:async()=>{++writes;throw Error('unexpected write');}});
  const phone=await login();
  const win=await authorize(phone,'owned-win','studio','windows');
  const mac=await authorize(phone,'owned-mac');
  assert.deepEqual(mac.im.peers,{'owned-win':win.im.self});
  assert.equal(win.im.human,mac.im.human);
  assert.equal((await call('studio/devices',null,phone)).body.devices.length,2);
  advance(3600001);
  assert.deepEqual((await call('studio/devices',null,phone)).body.devices,[]);
  const fresh=await authorize(phone,'owned-win','studio','windows');
  assert.equal(fresh.im.self,win.im.self);
  assert.deepEqual(fresh.im.peers,{});
  assert.equal(imports.length,2);
  assert.equal(writes,0);
});

test('a declined Windows code never imports a device or grants a session',async t=>{
  const {login,call,scan,imports}=fixture(t);
  const phone=await login();
  const {decision,poll}=await scan(phone,'declined','studio','windows');
  assert.equal((await call('studio/deny',decision,phone)).statusCode,200);
  assert.equal((await call('studio/claim',poll)).body.status,'denied');
  assert.deepEqual(imports,[]);
  assert.deepEqual((await call('studio/devices',null,phone)).body.devices,[]);
});

test('an imported but never issued workstation still needs fresh phone approval and reuses its identity',async t=>{
  let imported, finish, attempts=0;
  const {login,scan,call}=fixture(t,{pollAfterMs:5,provision:id=>{
    ++attempts;
    imported=id;
    return new Promise(resolve=>{finish=resolve;});
  }});
  const phone=await login();
  const first=await scan(phone,'recovered','studio','windows');
  await call('studio/approve',first.decision,phone);
  assert.equal((await call('studio/claim',first.poll)).statusCode,202);
  finish(true);
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal((await call('studio/cancel',first.poll)).statusCode,200);
  assert.equal((await call('studio/claim',first.poll)).statusCode,410);
  assert.deepEqual((await call('studio/devices',null,phone)).body.devices,[]);
  const second=await scan(phone,'recovered','studio','windows');
  assert.equal((await call('studio/claim',second.poll)).statusCode,202);
  assert.equal((await call('studio/approve',second.decision,phone)).statusCode,200);
  const result=await call('studio/claim',second.poll);
  assert.equal(result.statusCode,200);
  assert.equal(result.body.im.self,imported);
  assert.equal(attempts,1);
});

test('Studio matches tool status and fragment position to the public step before delivery',async t=>{
  const {call,login}=fixture(t);
  const phone=await login();
  const {start,poll}=proof('work-a');
  const {request_id,display_code}=(await call('studio/request',{...start,maiim_version:1})).body;
  await call('studio/request/'+request_id,null,phone);
  await call('studio/approve',{request_id,display_code,maiim_version:1},phone);
  const {token}=(await call('studio/claim',{...poll,request_id})).body.im;
  const send=frame=>call('studio/maiim/send',{frame},token);
  const identity={sessionId:'project',turnId:'input1',id:'step1',seq:1};
  const step={...identity,messageVersion:1,role:'assistant',created:0,completed:0,active:false,
    parts:[{kind:'tool',id:'step1',created:0,tool:'commandExecution',state:'declined'}]};
  const frame={ns:'maistudio.session',v:1,kind:'progress',id:'delivery1',replyTo:'input1',
    from:{device:'work-a',session:'project'},to:{device:'owner',session:'inbox'},text:JSON.stringify(step),
    conversation:{...identity,ns:'mai.conversation',v:1,kind:'tool',state:'declined'}};
  for(const mismatch of [{kind:'message'},{state:'completed'},{turnId:'input2'},{seq:2},
                         {fragment:{index:1,count:2}},{id:frame.id}]) {
    assert.equal((await send({...frame,conversation:{...frame.conversation,...mismatch}})).statusCode,400);
  }
  assert.equal((await send(frame)).statusCode,200);
  const fragment={index:1,count:2};
  const text={...step,seq:2,id:'step2',parts:[{kind:'text',id:'step2',created:0,text:'one'}],fragment};
  const part={...frame,id:'delivery2',text:JSON.stringify(text),conversation:{...identity,
    ns:'mai.conversation',v:1,kind:'message',seq:2,id:'step2',fragment}};
  assert.equal((await send({...part,conversation:{...part.conversation,fragment:{index:2,count:2}}})).statusCode,400);
  assert.equal((await send(part)).statusCode,200);
  const inbox=await call('studio/maiim/poll',{},phone);
  assert.deepEqual(inbox.body.messages.map(row=>row.frame),[frame,part]);
});

test('MaiIM negotiates per installation, fences tokens and keeps independent login receipts',async t=>{
  const {call,login,imports}=fixture(t);
  const phone=await login(),other=await login('13900000002');
  async function issue(device,version=true,approve=true){
    const {start,poll}=proof(device);
    const r=await call('studio/request',{...start,...(version?{maiim_version:1}:{})});
    assert.equal(r.statusCode,200);
    const {request_id,display_code}=r.body;
    await call('studio/request/'+request_id,null,phone);
    await call('studio/approve',{request_id,display_code,...(approve?{maiim_version:1}:{})},phone);
    return (await call('studio/claim',{...poll,request_id})).body.im;
  }
  const a=await issue('work-a'), b=await issue('work-b');
  assert.equal(a.transport,'maiim');assert(!a.sig);assert.deepEqual(imports,[]);
  assert.deepEqual(b.peers,{'work-a':a.self});
  const api=(token,op,data={})=>call('studio/maiim/'+op,data,token);
  const frame={ns:'maistudio.session',v:1,kind:'input',id:'input1',text:'owned',
    from:{device:'owner',session:'inbox'},to:{device:'work-a',session:'project'}};
  assert.equal((await api(other,'send',{frame})).statusCode,403);
  assert.equal((await api(a.token,'send',{frame})).statusCode,403);
  const sent=await api(phone,'send',{frame});
  assert.equal(sent.statusCode,200);
  assert.equal((await api(phone,'send',{frame})).body.id,sent.body.id);
  assert.equal((await api(phone,'send',{frame:{...frame,text:'edit'}})).statusCode,409);
  assert.equal((await api(b.token,'poll')).body.messages.length,0);
  const received=(await api(a.token,'poll')).body;
  assert.deepEqual(received.messages,[{id:sent.body.id,sender:a.human,frame}]);
  await api(b.token,'ack',{ids:[sent.body.id]});
  assert.deepEqual((await api(a.token,'poll')).body,received);
  await api(a.token,'ack',{ids:[sent.body.id]});
  assert.equal((await api(a.token,'poll')).body.messages.length,0);
  const result={...frame,from:frame.to,to:frame.from,id:'r1',replyTo:frame.id,kind:'result'};
  assert.equal((await api(a.token,'send',{frame:result})).statusCode,200);
  assert.equal((await api(phone,'poll')).body.messages[0].sender,a.self);
  assert.equal((await api(other,'poll')).body.messages.length,0);
  assert.equal((await issue('legacy',false)).transport,undefined);
  assert.equal((await issue('old-phone',true,false)).transport,undefined);
  const next=await issue('work-a');
  assert.equal(next.self,a.self);assert.deepEqual(next.peers,{'work-b':b.self});
  assert.equal((await api(a.token,'poll')).statusCode,401);
  assert.equal((await api(next.token,'poll')).statusCode,200);
  assert.equal((await api(phone,'roster')).body.devices.length,4);
});

test('a required native desktop never imports a legacy identity after an old phone approves',async t=>{
  const {call,login,imports}=fixture(t);
  const phone=await login();
  const {start,poll}=proof('native-required');
  const r=await call('studio/request',{...start,maiim_version:1,maiim_required:true});
  const {request_id,display_code}=r.body;
  await call('studio/request/'+request_id,null,phone);
  await call('studio/approve',{request_id,display_code},phone);
  const result=await call('studio/claim',{...poll,request_id});
  assert.equal(result.statusCode,409);
  assert.equal(result.body.errorCode,'studio_maiim_required');
  assert.deepEqual(imports,[]);
});

// Acknowledging delivery is independent from paging and from refreshing the
// grant for the same installation. Run through the real auth service in memory.
async function deliveryFixture(t,options={}) {
  const {call,login,advance,authorize}=fixture(t,options);
  const phone=await login();
  async function issue(device='pc') {
    const {start,poll}=proof(device);
    const {request_id,display_code}=(await call('studio/request',{...start,maiim_version:1,maiim_required:true})).body;
    await call('studio/request/'+request_id,null,phone);
    await call('studio/approve',{request_id,display_code,maiim_version:1},phone);
    return (await call('studio/claim',{...poll,request_id})).body.im;
  }
  const pc=await issue();
  const api=async (token,op,body={})=>call('studio/maiim/'+op,body,token);
  const frame=id=>({ns:'maistudio.session',v:1,kind:'input',id,text:'owned',
    from:{device:'owner',session:'inbox'},to:{device:'pc',session:id==='m33'?'room2':'room1'}});
  return {api,frame,issue,advance,pc,phone,authorize,login};
}

test('MaiIM scans beyond 32 unconfirmed items and retries only the gap',async t=>{
  const {api,phone,pc,frame,advance}=await deliveryFixture(t);
  const ids=[];
  for(let i=1;i<=33;i++) ids.push((await api(phone,'send',{frame:frame('m'+i)})).body.id);
  const first=(await api(pc.token,'poll')).body;
  assert.equal(first.more,true);
  const last=(await api(pc.token,'poll',{after:first.next_cursor})).body;
  assert.deepEqual(last.messages.map(m=>m.id),ids.slice(32));
  assert.equal((await api(pc.token,'defer',{ids:[ids[0]],delay_ms:3000})).statusCode,200);
  assert.equal((await api(pc.token,'ack',{ids:ids.slice(1)})).statusCode,200);
  assert.deepEqual((await api(pc.token,'poll')).body.messages,[]);
  advance(3001);
  assert.deepEqual((await api(pc.token,'poll')).body.messages.map(m=>m.id),[ids[0]]);
});

test('MaiIM reauthorization isolates old input, late sends and stale retries',async t=>{
  const {api,phone,pc,frame,issue}=await deliveryFixture(t);
  const original=await api(phone,'send',{frame:frame('first')});
  const fresh=await issue();
  assert.deepEqual((await api(fresh.token,'poll')).body.messages,[]);
  assert.ok(fresh.grant_id && fresh.grant_id!==pc.grant_id);
  assert.equal((await api(phone,'send',{frame:frame('late'),target_grant:pc.grant_id})).statusCode,409);
  assert.equal((await api(phone,'send',{frame:frame('first')})).body.id,original.body.id);
  assert.deepEqual((await api(fresh.token,'poll')).body.messages,[]);
  const roster=(await api(phone,'roster')).body;
  assert.equal(roster.grants.pc,fresh.grant_id);
  assert.equal(roster.devices[0].grant_id,fresh.grant_id);
  assert.equal((await api(phone,'send',{frame:frame('new'),target_grant:fresh.grant_id})).statusCode,200);
  assert.equal((await api(fresh.token,'poll')).body.messages.length,1);
});

test('owner inputs are display-only on sibling installations, receipts remain independent',async t=>{
  const {api,frame,pc,phone,authorize,issue}=await deliveryFixture(t);
  const mac=(await authorize(phone,'mac-reader','desktop')).access_token;
  const input=frame('one');
  const poll=async token=>(await api(token,'poll',{sync_inputs:true})).body.messages;
  const id=(await api(phone,'send',{frame:input,target_grant:pc.grant_id})).body.id;
  assert.deepEqual(await poll(phone),[]);
  assert.deepEqual((await api(mac,'poll')).body.messages,[]);
  const copy=await poll(mac);
  assert.equal(copy.length,1);
  assert.equal(copy[0].projection,true);
  assert.equal(copy[0].target_grant,pc.grant_id);
  await api(mac,'ack',{ids:[id]});
  assert.deepEqual(await poll(mac),[]);
  const commands=await poll(pc.token);
  assert.equal(commands.length,1);
  assert.equal(commands[0].projection,undefined);
  const result={...input,id:'reply',kind:'result',from:input.to,to:input.from,replyTo:input.id};
  const reply=(await api(pc.token,'send',{frame:result})).body;
  assert.equal((await poll(mac))[0].source_grant,pc.grant_id);
  await api(mac,'ack',{ids:[reply.id]});
  assert.equal((await poll(phone))[0].id,reply.id);
  await issue();
  assert.deepEqual(await poll(phone),[]);
});

test('a lost attachment send response reuses the original receipt without a second PUT',async t=>{
  let uploads=0;
  const storage={
    upload:()=>{++uploads;return {upload_url:'mock',upload_headers:{}};},
    verify:()=>true,
    read:()=> 'mock'
  };
  const {api,frame,phone,pc,authorize}=await deliveryFixture(t,{storage});
  const mac=(await authorize(phone,'copy-reader','desktop')).access_token;
  const message=frame('object-op');
  const attachment={name:'a.txt',size:10,kind:'file'};
  const begin={attachment,frame:message,target_grant:pc.grant_id};
  const put=await api(phone,'upload',begin);
  const send={...begin,file_id:put.body.file_id};
  const first=await api(phone,'send',send);
  assert.equal(first.statusCode,200);
  const retry=await api(phone,'upload',begin);
  assert.deepEqual(retry.body,{ok:true,accepted_id:first.body.id});
  assert.equal(uploads,1);
  const changed={...begin,frame:{...message,text:'changed'}};
  assert.equal((await api(phone,'upload',changed)).statusCode,409);
  assert.equal((await api(pc.token,'poll')).body.messages.length,1);
  const mirror=(await api(mac,'poll',{sync_inputs:true})).body.messages;
  assert.equal(mirror[0].file_id,put.body.file_id);
  assert.equal((await api(mac,'download',{file_id:put.body.file_id})).statusCode,200);
  assert.equal(uploads,1);
});

test('fresh owner login reads an offline directory and the next QR grant receives the queued input once',async t=>{
  const {call,login,advance}=fixture(t);
  let phone=await login();
  const api=(token,op,body={})=>call('studio/maiim/'+op,body,token);
  const connect=async()=>{
    const {start,poll}=proof('desk');
    const {request_id,display_code}=(await call('studio/request',{...start,maiim_version:1,maiim_required:true})).body;
    await call('studio/request/'+request_id,null,phone);
    await call('studio/approve',{request_id,display_code,maiim_version:1},phone);
    const {im}=(await call('studio/claim',{...poll,request_id})).body;
    const send=(kind,session,replyTo)=>api(im.token,'send',{frame:{kind,replyTo,id:randomUUID(),
      ns:'maistudio.session',v:1,from:{device:'desk',session},to:{device:'owner',session:'inbox'},text:'example'}});
    await send('changed','catalog');
    const [request]=(await api(im.token,'poll')).body.messages;
    assert.equal(request.frame.kind,'list');
    assert.equal(request.sender,im.human);
    await api(im.token,'ack',{ids:[request.id]});
    await send('session','room',request.frame.id);
    await send('end','catalog',request.frame.id);
    return im;
  };
  const old=await connect();
  advance(3601000);
  phone=await login();
  const [saved]=(await api(phone,'directory')).body.studios;
  assert.equal(saved.titles.room,'example');
  assert.equal(saved.imUserId,old.self);
  assert.equal((await api(phone,'roster')).body.devices.length,0);
  const frame={ns:'maistudio.session',v:1,kind:'input',id:randomUUID(),text:'local input',
    from:{device:'owner',session:'inbox'},to:{device:'desk',session:'room'}};
  assert.equal((await api(phone,'enqueue',{frame,installation:saved.imUserId})).statusCode,200);
  assert.equal((await api(old.token,'poll')).statusCode,401);
  assert.deepEqual((await api(phone,'history',{chat_version:1})).body.rows,[]);
  const fresh=await connect();
  const released=(await api(phone,'history',{chat_version:1})).body.rows;
  assert.equal(released.length,1);
  assert.equal(released[0].grantId,fresh.grant_id);
  const tasks=(await api(fresh.token,'poll')).body.messages;
  assert.deepEqual(tasks.map(item=>item.frame),[frame]);
  await api(fresh.token,'ack',{ids:[tasks[0].id]});
  assert.deepEqual((await api(fresh.token,'poll')).body.messages,[]);
});

test('persistent Studio renews after offline expiry, rejects stale credentials and cannot cross installations',async t=>{
  const {call,login,advance,db}=fixture(t);
  const phone=await login();
  async function pair() {
    const {start,poll}=proof('workstation');
    const response=await call('studio/request',{...start,maiim_version:1,maiim_required:true,keep_login:true});
    assert.equal(response.body.keep_login,true);
    const {request_id,display_code}=response.body;
    const scanned=await call('studio/request/'+request_id,null,phone);
    assert.equal(scanned.body.keep_login,true);
    await call('studio/approve',{request_id,display_code,maiim_version:1},phone);
    const r=await call('studio/claim',{...poll,request_id});
    assert.equal(r.statusCode,200);
    assert.ok(/^msr1_[A-Za-z0-9_-]{43}$/.test(r.body.refresh_token));
    return r.body;
  }
  const first=await pair();
  const invalid=proof('other').start;
  assert.equal((await call('studio/request',{...invalid,keep_login:true})).statusCode,400);
  assert.equal((await call('studio/request',{...invalid,maiim_version:1,keep_login:1})).statusCode,400);
  const binding={app_id:'maistudio',owner_id:first.owner_id,device_id:first.device_id,grant_id:first.im.grant_id};
  const renew=(token,body=binding)=>call('studio/renew',body,token);
  assert.equal((await renew(first.im.token)).statusCode,401);
  for(const key of ['owner_id','device_id','grant_id'])
    assert.equal((await renew(first.refresh_token,{...binding,[key]:'wrong'})).statusCode,403);
  advance(30000);
  const live=await renew(first.refresh_token);
  assert.equal(live.statusCode,200);
  assert.equal(live.body.im.grant_id,first.im.grant_id);
  assert.ok(live.body.im.expires>first.im.expires && live.body.im.token!==first.im.token);
  assert.ok(!live.body.refresh_token);
  const roster=token=>call('studio/maiim/roster',{},token);
  assert.equal((await roster(first.im.token)).statusCode,401);
  assert.equal((await roster(first.refresh_token)).statusCode,401);
  advance(3700000);
  assert.equal((await roster(live.body.im.token)).statusCode,401);
  const offline=(await call('studio/logins',null,await login())).body.logins;
  assert.deepEqual(offline.map(row=>row.grant_id),[binding.grant_id]);
  assert.ok(!JSON.stringify(offline).includes(first.refresh_token));
  const again=await renew(first.refresh_token);
  assert.equal(again.statusCode,200);
  assert.equal(again.body.im.self,first.im.self);
  assert.equal((await roster(again.body.im.token)).statusCode,200);
  assert.equal((await call('studio/logout',binding,first.refresh_token)).statusCode,200);
  assert.equal((await roster(again.body.im.token)).statusCode,401);
  assert.equal((await renew(first.refresh_token)).statusCode,401);
  assert.equal(db.prepare('SELECT renew_hash FROM studio_devices').get().renew_hash,null);
});

test('persistent Studio grant rotation and owner revoke leave older clients short-lived',async t=>{
  const {call,login,db}=fixture(t);
  const phone=await login(),other=await login('13900000002');
  const pair=async keep=>{
    const {start,poll}=proof('desk');
    const {request_id,display_code}=(await call('studio/request',{...start,maiim_version:1,...(keep?{keep_login:true}:{})})).body;
    await call('studio/request/'+request_id,null,phone);
    await call('studio/approve',{request_id,display_code,maiim_version:1},phone);
    return (await call('studio/claim',{...poll,request_id})).body;
  };
  const args=r=>({app_id:r.app_id,owner_id:r.owner_id,device_id:r.device_id,grant_id:r.im.grant_id});
  const legacy=await pair(false);
  assert.ok(!legacy.keep_login && !legacy.refresh_token);
  const old=await pair(true),fresh=await pair(true);
  assert.equal((await call('studio/renew',args(old),old.refresh_token)).statusCode,401);
  assert.equal((await call('studio/revoke',args(fresh),other)).statusCode,403);
  assert.equal((await call('studio/revoke',args(old),phone)).statusCode,409);
  assert.equal((await call('studio/revoke',args(fresh),phone)).statusCode,200);
  assert.equal((await call('studio/renew',args(fresh),fresh.refresh_token)).statusCode,401);
  assert.equal((await call('studio/maiim/roster',{},fresh.im.token)).statusCode,401);
  const disabled=await pair(true);
  db.prepare('UPDATE users SET disabled_at=? WHERE account_id=?').run(Date.now(),disabled.owner_id);
  assert.equal((await call('studio/renew',args(disabled),disabled.refresh_token)).statusCode,401);
  assert.equal((await call('studio/maiim/roster',{},disabled.im.token)).statusCode,401);
});

// Use the actual two-store boundary and clock. Optional integration samples
// contain only synthetic public output and are never printed or committed.
async function publicFixture(t,options={}) {
  const f=fixture(t,options);
  const api=(token,action,body={})=>f.call('studio/maiim/'+action,body,token);
  const phone=await f.login();
  async function pair(token=phone,device='fixture-host') {
    const {start,poll}=proof(device);
    const {request_id,display_code}=(await f.call('studio/request',{...start,maiim_version:1,keep_login:true})).body;
    await f.call('studio/request/'+request_id,null,token);
    await f.call('studio/approve',{request_id,display_code,maiim_version:1},token);
    return (await f.call('studio/claim',{...poll,request_id})).body;
  }
  const host=await pair();
  const binding={app_id:host.app_id,device_id:host.device_id,owner_id:host.owner_id,grant_id:host.im.grant_id};
  return {...f,phone,host,binding,pair,api};
}
test('HTTP workstation presence expires without expiring its grant',async t=>{
  const {phone,host,api,advance}=await publicFixture(t);
  const online=async()=>(await api(phone,'roster')).body.devices[0].online;
  assert.equal(await online(),false);
  assert.equal((await api(host.im.token,'poll')).statusCode,200);
  advance(29999);
  assert.equal(await online(),true);
  advance(1);
  assert.equal(await online(),false);
  assert.equal((await api(host.im.token,'poll')).statusCode,200);
  assert.equal(await online(),true);
});

test('MaiIM accepts an input before the offline workstation polls or acknowledges it',async t=>{
  const {phone,host,api}=await publicFixture(t);
  const frame={ns:'maistudio.session',v:1,kind:'input',id:randomUUID(),text:'offline input',
    from:{device:'owner',session:'inbox'},to:{device:'fixture-host',session:'room'}};
  const send=()=>api(phone,'send',{frame,target_grant:host.im.grant_id});
  assert.equal((await api(phone,'roster')).body.devices[0].online,false);
  const accepted=await send();
  assert.equal(accepted.statusCode,200);
  assert.equal(accepted.body.ok,true);
  assert.ok(accepted.body.id);
  // A lost HTTP response can be retried under the same input ID before the first poll.
  assert.equal((await send()).body.id,accepted.body.id);
  assert.equal((await api(phone,'roster')).body.devices[0].online,false);
  const messages=(await api(host.im.token,'poll')).body.messages;
  assert.deepEqual(messages.map(m=>m.frame),[frame]);
  assert.equal(messages[0].id,accepted.body.id);
  await api(host.im.token,'ack',{ids:[messages[0].id]});
  assert.deepEqual((await api(host.im.token,'poll')).body.messages,[]);
});

function publicFrames() {
  if (process.env.STUDIO_PUBLIC_FIXTURE) return JSON.parse(require('node:fs').readFileSync(process.env.STUDIO_PUBLIC_FIXTURE,'utf8'));
  const room=randomUUID(),turn='desktop-'+randomUUID(),last='final-'+'1'.repeat(64);
  const frame=(kind,id,text,replyTo=turn)=>({ns:'maistudio.session',v:1,id,kind,text,replyTo,
    from:{device:'fixture-host',session:room},to:{device:'owner',session:'inbox'}});
  const piece=(seq,id,text,index)=>frame('progress',randomUUID(),JSON.stringify({messageVersion:1,sessionId:room,
    turnId:turn,id,role:'assistant',active:false,seq,parts:[{kind:'text',id,text}],...(index?{fragment:{index,count:2}}:{})}));
  return {packets:[piece(1,'a','甲',1),piece(1,'a','乙',2),piece(2,'b','中'),piece(3,last,'丙',1),
    piece(3,last,'丁',2),frame('result','end-'+last,'已完成（长答复见分段消息）'),frame('result',randomUUID(),'短','desktop-'+randomUUID())],
    expected:[['甲乙','中','丙丁'],['短']]};
}
test('desktop public replies keep original source across expiry, renewal, replay and rotation',async t=>{
  const {api,host,phone,advance,login,call,binding,pair}=await publicFixture(t);
  const {packets,expected}=publicFrames();
  const read=async (token,after=0)=>{
    const r=await api(token,'history',{after});
    assert.equal(r.statusCode,200);
    return r.body;
  };
  const receipts=new Map();
  for(const n of [5,4,4,0,2,1,3,6]) {
    const sent=await api(host.im.token,'send',{frame:packets[n]});
    assert.equal(sent.statusCode,200);
    if(receipts.has(n)) assert.equal(sent.body.id,receipts.get(n));
    receipts.set(n,sent.body.id);
  }
  const check=page=>{
    assert.equal(page.rows.length,4);
    assert.ok(page.rows.every(r=>r.grantId===host.im.grant_id && r.imUserId===host.im.self));
    const actual=page.rows.sort((a,b)=>a.position-b.position || a.seq-b.seq).map(r=>r.text);
    assert.ok(JSON.stringify(actual)===JSON.stringify(expected.flat()));
  };
  const page=await read(phone);check(page);
  assert.equal((await api(phone,'detail',{device:host.device_id,grant:host.im.grant_id,
    session:packets[0].from.session,turn:packets[0].replyTo,item:'a'.repeat(64)})).statusCode,403);
  assert.ok(!(await api(host.im.token,'poll',{detail_version:1})).body.detail_request);
  assert.equal((await read(phone,page.next)).rows.length,0);
  assert.equal((await api(host.im.token,'history')).statusCode,403);
  assert.equal((await read(await login('13900000002'))).rows.length,0);
  assert.equal((await api(phone,'poll')).body.messages.length,0);
  advance(3700000);
  const again=await login();
  check(await read(again));
  assert.equal((await api(again,'roster')).body.devices.length,0);
  assert.equal((await api(host.im.token,'send',{frame:packets[6]})).statusCode,401);
  const renewed=await call('studio/renew',binding,host.refresh_token);
  assert.equal(renewed.statusCode,200);
  check(await read(again));
  assert.equal((await api(renewed.body.im.token,'poll')).body.messages.length,0);
  await pair(again);
  assert.equal((await read(again)).rows.length,0);
});

// Exercise the same FC1 record via the owner inbox and the desktop-only route.
// A later owner session can open the accepted snapshot without rerunning a task.
for (const desktop of [false,true]) test('file change archive, replay and grant scope, desktop='+desktop,async t=>{
  const {api,host,phone,pair,login,advance}=await publicFixture(t);
  const owner={device:'owner',session:'inbox'},room={device:host.device_id,session:'room'};
  const turn=desktop?'desktop-'+randomUUID():'phone-input';
  const id='f'.repeat(64);
  const file={path:'App/Login.swift',action:'update',additions:3,deletions:1};
  const step={messageVersion:1,id,sessionId:room.session,turnId:turn,role:'assistant',seq:1,active:false,
    created:0,completed:0,parts:[{kind:'tool',id,tool:'fileChange',state:'completed',created:0,file}]};
  const frame={ns:'maistudio.session',v:1,id:'change',kind:'progress',replyTo:turn,
    from:room,to:owner,text:JSON.stringify(step)};
  const send=f=>api(host.im.token,'send',{frame:f});
  const target={device:host.device_id,grant:host.im.grant_id,session:'room',turn,item:id};
  const rows=async token=>(await api(token,'history',{chat_version:1})).body.rows;
  const poll=async()=>(await api(host.im.token,'poll',{detail_version:1})).body.detail_request;
  const reply=(req,detail)=>api(host.im.token,'detail-reply',{requestId:req.requestId,detail});
  if (!desktop) {
    assert.equal((await send(frame)).statusCode,403);
    const input={ns:frame.ns,v:1,id:turn,kind:'input',text:'fix',from:owner,to:room};
    assert.equal((await api(phone,'send',{frame:input})).statusCode,200);
  } else {
    assert.equal((await api(phone,'detail',target)).statusCode,403);
  }
  const changed=patch=>({...frame,text:JSON.stringify({...step,parts:[{...step.parts[0],...patch}]})});
  for (const patch of [{content:'private'},{command:'private'},{tool:'commandExecution'},{state:'running'},
    {file:{...file,other:1}},{file:{...file,additions:-1}},{file:{...file,deletions:0.5}},
    {file:{...file,action:'other'}},{file:{...file,oldPath:'../x'}},
    ...['','/root','../secret','C:/secret','a/./b','a\\b','a//b','a\0b','a'.repeat(1025)].map(path=>({file:{...file,path}}))])
    assert.equal((await send(changed(patch))).statusCode,400,JSON.stringify(patch));
  assert.equal(await poll(),undefined);
  const accepted=await send(frame);
  assert.equal(accepted.statusCode,200);
  assert.equal((await send(frame)).body.id,accepted.body.id);
  assert.equal((await send(changed({file:{...file,path:'different'}}))).statusCode,409);
  const live=(await api(phone,'poll')).body.messages.filter(m=>m.frame.kind==='progress');
  assert.equal(live.length,desktop?0:1);
  if (!desktop) assert.deepEqual(JSON.parse(live[0].frame.text),step);
  assert.deepEqual((await api(phone,'history')).body.rows,[]);
  const card=(await rows(phone)).at(-1);
  assert.equal(card.kind,'tool');
  assert.deepEqual(JSON.parse(card.text),step);
  assert.equal(card.detail,undefined);
  const request=await poll();
  assert.deepEqual({...request,requestId:undefined},{...target,requestId:undefined});
  const value={content:'@@ -1 +1 @@\n-old\n+new\n',truncated:false};
  for (const invalid of [{command:'cmd',output:'text',truncated:false},{...value,command:'cmd'},
      {...value,truncated:0},{...value,content:'a'.repeat(32768)}])
    assert.ok([400,413].includes((await reply(request,invalid)).statusCode));
  assert.equal((await reply(request,value)).statusCode,200);
  assert.equal(await poll(),undefined);
  advance(90000);
  const sibling=await login();
  const expected={ok:true,...target,...value};
  assert.deepEqual((await api(sibling,'detail',target)).body,expected);
  assert.deepEqual((await rows(sibling)).at(-1).detail,expected);
  // A completed FC1 snapshot must survive the same bulk read as its header.
  const bulk=async token=>(await api(token,'history',{chat_version:1,history_batch:1,recent_desktop:true})).body;
  assert.deepEqual((await bulk(sibling)).rows.at(-1).detail,expected);
  // Terminal failures stay visible, but neither background capture nor a
  // direct read may ask the workstation to disclose their contents.
  let seq=1;
  for (const state of ['declined','error','unknown','canceled']) {
    const item=String(++seq).repeat(64);
    const part={...step.parts[0],state,id:item};
    const body={...step,id:item,seq,parts:[part]};
    const before=(await api(sibling,'history',{chat_version:1})).body.next;
    assert.equal((await send({...frame,id:'card'+seq,text:JSON.stringify(body)})).statusCode,200);
    const delta=(await api(sibling,'history',{chat_version:1,after:before})).body.rows;
    assert.equal(delta.length,1);
    assert.deepEqual(JSON.parse(delta[0].text),body);
    assert.equal(delta[0].detail,undefined);
    assert.equal(await poll(),undefined);
    assert.equal((await api(sibling,'detail',{...target,item})).statusCode,403);
  }
  assert.equal((await api(await login('13900000002'),'detail',target)).statusCode,403);
  await pair(sibling);
  assert.deepEqual(await rows(sibling),[]);
  assert.deepEqual((await bulk(sibling)).rows,[]);
  assert.equal((await api(sibling,'detail',target)).statusCode,403);
});

test('desktop public history requires positive expiry evidence, rejects extra data and expires in seven days',async t=>{
  const {db,api,phone,host,advance,login,call,binding}=await publicFixture(t);
  const {packets}=publicFrames();
  const send=frame=>api(host.im.token,'send',{frame});
  const p=packets[0],step=JSON.parse(p.text);
  const badStep=patch=>({...p,text:JSON.stringify({...step,...patch})});
  for(const frame of [{...p,command:'private'},badStep({role:'user'}),badStep({parts:[{kind:'tool',id:step.id}]}),
    badStep({parts:[{...step.parts[0],command:'private'}]}),badStep({fragment:{index:0,count:2}}),
    {...p,replyTo:'desktop-bad'}, {...p,kind:'error'}, {...p,to:{device:'other',session:'room'}}])
    assert.equal((await send(frame)).statusCode,400);
  const fake={...p,kind:'input',from:p.to,to:p.from,id:p.replyTo,text:'ignored',conversation:undefined,replyTo:undefined};
  assert.equal((await api(phone,'send',{frame:fake})).statusCode,400);
  assert.equal((await send(p)).statusCode,200);
  assert.equal((await send(badStep({parts:[{...step.parts[0],text:'changed'}]}))).statusCode,409);
  assert.equal((await send(packets[6])).statusCode,200);
  const rows=async token=>(await api(token,'history')).body.rows.length;
  assert.equal((await api(phone,'history',{after:-1})).statusCode,400);
  assert.equal((await api(host.refresh_token,'history')).statusCode,401);
  assert.equal(await rows(phone),1);
  db.exec('UPDATE studio_devices SET expires=expires-1');
  assert.equal(await rows(phone),0);
  db.exec('UPDATE studio_devices SET expires=issued_until');
  advance(7*86400000-5000);
  const fresh=await login();
  assert.equal(await rows(fresh),1);
  advance(5000);
  assert.equal(await rows(fresh),0);
  assert.equal((await call('studio/logout',binding,host.refresh_token)).statusCode,200);
});

test('recent desktop replies bypass a backlog without advancing past unvisited history',async t=>{
  const {api,host,phone,call,binding}=await publicFixture(t);
  const short=publicFrames().packets.at(-1);
  const ids=[];
  for (let i=0;i<45;i++) {
    const id=randomUUID();
    ids.push(id);
    const frame={...short,conversation:undefined,id,replyTo:'desktop-'+randomUUID(),text:String(i)};
    assert.equal((await api(host.im.token,'send',{frame})).statusCode,200);
  }
  const read=async body=>(await api(phone,'history',{chat_version:1,...body})).body;
  const plain=await read({});
  assert.equal(plain.rows.length,32);
  assert.equal(plain.rows.at(-1).text,'31');
  const first=await read({recent_desktop:true});
  assert.ok(first.more && first.rows.length<=32);
  assert.ok(first.rows.some(row=>row.text==='44'));
  assert.equal(new Set(first.rows.map(row=>row.itemId)).size,first.rows.length);
  const rest=await read({after:first.next});
  if (process.env.STUDIO_PREVIEW_SAMPLE)
    require('node:fs').writeFileSync(process.env.STUDIO_PREVIEW_SAMPLE,JSON.stringify([first,rest]));
  assert.equal(rest.more,false);
  assert.deepEqual([...new Set([...first.rows,...rest.rows].map(row=>row.itemId))].sort(),ids.sort());
  assert.equal((await api(host.im.token,'history',{recent_desktop:true})).statusCode,403);
  assert.equal((await call('studio/revoke',binding,phone)).statusCode,200);
  assert.deepEqual((await read({recent_desktop:true})).rows,[]);
});

test('public history paginates through split text and is withdrawn after explicit offline revocation',async t=>{
  const {api,host,phone,advance,login,call,binding}=await publicFixture(t);
  const [a,b,,,,,short]=publicFrames().packets;
  const send=async frame=>assert.equal((await api(host.im.token,'send',{frame})).statusCode,200);
  await send(b);
  for(let i=0;i<31;++i)
    await send({...short,conversation:undefined,id:randomUUID(),replyTo:'desktop-'+randomUUID()});
  await send(a);
  const first=(await api(phone,'history')).body;
  assert.ok(first.more && first.sources[0].persistent);
  assert.equal(first.rows.length,31);
  const last=(await api(phone,'history',{after:first.next})).body;
  assert.ok(!last.more && last.rows.length===1 && last.rows[0].seq===1);
  advance(3700000);
  const owner=await login();
  assert.equal((await call('studio/revoke',binding,owner)).statusCode,200);
  const revoked=(await api(owner,'history')).body;
  assert.deepEqual(revoked.rows,[]);
  assert.deepEqual(revoked.sources,[]);
});

test('a phone and a separate owner desktop read the same immutable text without consuming it',async t=>{
  const s=localStudio();
  await new Promise(resolve=>s.listen(0,'127.0.0.1',resolve));
  t.after(()=>s.close());
  async function api(action,body,bearer) {
    const path=action.startsWith('/') ? action : '/v1/auth/studio/'+action;
    const response=await fetch('http://127.0.0.1:'+s.address().port+path,{
      method:body?'POST':'GET',body:JSON.stringify(body),headers:{'content-type':'application/json',
        ...(bearer?{authorization:'Bearer '+bearer}:{})}});
    assert.equal(response.status,200,action);
    assert.equal(response.headers.get('cache-control'),'no-store');
    return response.json();
  }
  const phone=(await api('/__test/phone',{})).access_token;
  const {start,poll}=proof('fixture-host');
  const {request_id,display_code}=await api('request',{...start,maiim_version:1,keep_login:true});
  await api('request/'+request_id,undefined,phone);
  await api('approve',{request_id,display_code,maiim_version:1},phone);
  const host=await api('claim',{...poll,request_id});
  const bound={owner_id:host.owner_id,device_id:host.device_id,app_id:host.app_id,grant_id:host.im.grant_id};
  const renewed=await api('renew',bound,host.refresh_token);
  const {packets,expected}=publicFrames();
  for (const n of [5,4,4,0,2,1,3,6]) await api('maiim/send',{frame:packets[n]},renewed.im.token);
  const sibling=(await api('/__test/sibling',{})).access_token;
  for (const token of [phone,sibling,phone]) {
    assert.equal((await api('maiim/roster',{},token)).history_version,1);
    const {rows}=await api('maiim/history',{after:0},token);
    const actual=rows.sort((a,b)=>a.position-b.position || a.seq-b.seq).map(r=>r.text);
    assert.ok(JSON.stringify(actual)===JSON.stringify(expected.flat()));
    assert.equal((await api('maiim/poll',{},token)).messages.length,0);
  }
  await api('logout',bound,host.refresh_token);
  for (const token of [phone,sibling]) assert.deepEqual((await api('maiim/history',{},token)).rows,[]);
});

test('upgrade adopts only unexpired verified public deliveries with their original timestamps',async t=>{
  const {api,db,messages,phone,host,login,advance}=await publicFixture(t);
  const {packets,expected}=publicFrames();
  const created=Date.now()-120000;
  const put=messages.prepare("INSERT INTO maiim_pending VALUES(?,'owner',?,?,?, ?,1,?,?,0)");
  function queued(frame,grant=host.im.grant_id,expiry=created+3600000) {
    put.run(host.owner_id,'studio:'+host.device_id,frame.id,randomUUID(),
      JSON.stringify({sender:host.im.self,source_grant:grant,frame}),created,expiry);
  }
  for (const n of [5,4,0,2,1,3,6]) queued(packets[n]);
  const extra=()=>({...packets[6],conversation:undefined,id:randomUUID(),replyTo:'desktop-'+randomUUID()});
  queued(extra(),'other-grant');
  queued(extra(),host.im.grant_id,created+500);
  queued({...extra(),kind:'error'});
  queued({...extra(),command:'never'});
  queued({...extra(),replyTo:'ordinary'});
  // Simulate the former one-hour schema before an app upgrade. Never
  // infer an expiry for a login that has already expired at cutover.
  db.exec('UPDATE studio_devices SET issued_until=NULL,renew_hash=NULL');
  const {createStudioAuthority}=require('./studio-authority');
  createStudioAuthority({db,now:Date.now,roster:()=>[]});
  const read=async token=>(await api(token,'history')).body.rows;
  const rows=await read(phone);
  assert.equal(rows.length,4);
  assert.ok(rows.every(r=>r.created===created && r.expires===created+7*86400000));
  assert.ok(JSON.stringify(rows.sort((x,y)=>x.position-y.position||x.seq-y.seq).map(r=>r.text))===JSON.stringify(expected.flat()));
  assert.equal((await read(phone)).length,4);
  assert.equal(messages.prepare('SELECT count(*) n FROM studio_public').get().n,7);
  assert.equal(messages.prepare("SELECT count(*) n FROM maiim_pending WHERE viewer='owner' AND expires>?").get(Date.now()).n,4);
  advance(3700000);
  assert.equal((await read(await login())).length,4);
  db.prepare('UPDATE studio_devices SET issued_until=NULL,expires=?').run(Date.now()-1);
  createStudioAuthority({db,now:Date.now,roster:()=>[]});
  assert.equal(db.prepare('SELECT issued_until FROM studio_devices').get().issued_until,null);
});

test('late owner login reads a voice turn for seven days without delivery or execution',async t=>{
  const storage={upload:()=>({}),verify:()=>true,read:()=> 'fixture'};
  const {api,frame,advance,phone,pc,login,authorize}=await deliveryFixture(t,{storage});
  const input={...frame('voice-turn'),text:''}, attachment={name:'studio-voice-1s.m4a',kind:'file',size:30};
  const file_id=(await api(phone,'upload',{attachment})).body.file_id;
  const send={frame:input,attachment,file_id,target_grant:pc.grant_id};
  const ticket=(await api(phone,'send',send)).body.id;
  const reply=(kind,id,text,replyTo=input.id)=>api(pc.token,'send',{frame:{
    ns:input.ns,v:1,from:input.to,to:input.from,kind,id,text,replyTo}});
  await reply('result','stray','never pair','missing');
  await reply('result','last','done');
  for (const index of [2,1,1]) await reply('progress','part'+index,JSON.stringify({
    messageVersion:1,role:'assistant',active:false,sessionId:'room1',turnId:input.id,
    id:'step',seq:1,fragment:{index,count:2},parts:[{id:'step',kind:'text',text:String(index)}]}));
  assert.equal((await api(phone,'send',send)).body.id,ticket);
  const history=async token=>(await api(token,'history',{chat_version:1})).body.rows;
  assert.deepEqual((await api(phone,'history')).body.rows,[]);
  assert.equal((await history(phone)).length,3);
  await api(pc.token,'ack',{ids:[ticket]});
  assert.deepEqual((await api(pc.token,'poll')).body.messages,[]);
  advance(3600001);
  const fresh=await login();
  const mac=(await authorize(fresh,'late-reader','desktop')).access_token;
  const other=await login('13900000002');
  const page=(await api(mac,'history',{chat_version:1})).body;
  if (process.env.STUDIO_CHAT_SAMPLE)
    require('node:fs').writeFileSync(process.env.STUDIO_CHAT_SAMPLE,JSON.stringify(page));
  const rows=page.rows.sort((a,b)=>a.seq-b.seq);
  assert.deepEqual(rows.map(r=>[r.kind,r.text]),[['input',''],['message','12'],['result','done']]);
  assert.equal(rows[0].fileId,file_id);
  assert.deepEqual(rows[0].attachment,attachment);
  assert.equal(rows[0].expires-rows[0].created,7*86400000);
  assert.equal((await api(mac,'download',{file_id,history:true})).statusCode,200);
  assert.equal((await api(other,'download',{file_id,history:true})).statusCode,403);
  assert.deepEqual(await history(other),[]);
  assert.deepEqual((await api(mac,'poll',{sync_inputs:true})).body.messages,[]);
  advance(7*86400000-3600001);
  const later=await login();
  assert.deepEqual(await history(later),[]);
  assert.equal((await api(later,'download',{file_id,history:true})).statusCode,403);
});

test('a verified input object may have an empty caption, never an empty standalone instruction',async t=>{
  const storage={upload:()=>({}),verify:()=>true,read:()=> 'fixture'};
  const {api,frame,phone,pc}=await deliveryFixture(t,{storage});
  const send=(text,extra={})=>api(phone,'send',{frame:{...frame('bare'),text},...extra});
  for(const value of ['', ' ',null,undefined,12])
    assert.equal((await send(value)).statusCode,400);
  const attachment={name:'a.png',kind:'image',size:10};
  const peer={...frame('bare'),from:{device:'pc',session:'room'},to:{device:'other',session:'room'},text:''};
  assert.equal((await api(pc.token,'upload',{frame:peer,attachment})).statusCode,400);
  assert.equal((await api(pc.token,'send',{frame:peer,attachment,file_id:'object'})).statusCode,400);
  const file_id=(await api(phone,'upload',{frame:{...frame('bare'),text:''},attachment})).body.file_id;
  assert.ok(file_id);
  assert.equal((await send('',{attachment,file_id:'bad'})).statusCode,403);
  assert.equal((await send('',{attachment,file_id})).statusCode,200);
  const pending=(await api(pc.token,'poll')).body.messages;
  assert.equal(pending.length,1);
  assert.equal(pending[0].frame.text,'');
  const page=(await api(phone,'history',{chat_version:1})).body;
  assert.equal(page.rows[0].text,'');
  assert.equal(page.rows[0].fileId,file_id);
});

test('chat command history binds to a real input and only the original live grant can read returned detail',async t=>{
  const {api,phone,host,binding,advance,login,pair,call}=await publicFixture(t);
  const input={ns:'maistudio.session',v:1,id:'turn-a',kind:'input',text:'hello',
    from:{device:'owner',session:'inbox'},to:{device:host.device_id,session:'room'}};
  await api(phone,'send',{frame:input});
  const id='c'.repeat(64);
  const step={messageVersion:1,id,turnId:input.id,sessionId:'room',role:'assistant',seq:1,active:false,
    created:0,completed:0,parts:[{id,kind:'tool',tool:'commandExecution',created:0,state:'completed',exitCode:0,
      command:'not-a-detail',output:'not-a-detail'}]};
  const progress={...input,from:input.to,to:input.from,id:'command',kind:'progress',replyTo:input.id,text:JSON.stringify(step)};
  assert.equal((await api(host.im.token,'send',{frame:progress})).statusCode,200);
  const query={device:host.device_id,grant:host.im.grant_id,session:'room',turn:input.id,item:id};
  const read=api(phone,'detail',query);
  await new Promise(resolve=>setImmediate(resolve));
  const {detail_request:request}=(await api(host.im.token,'poll',{detail_version:1})).body;
  const detail={command:'echo test',output:'test',truncated:false};
  await api(host.im.token,'detail-reply',{requestId:request.requestId,detail});
  assert.equal((await read).body.output,'test');
  const history=async token=>(await api(token,'history',{chat_version:1})).body.rows;
  const rows=await history(phone);
  assert.equal(rows.length,2);
  assert.equal(rows[1].kind,'tool');
  assert.ok(!rows[1].text.includes('not-a-detail'));
  assert.deepEqual(rows[1].detail,{ok:true,...query,...detail});
  // Bulk startup receives the same public tool metadata. Its authenticated
  // detail stays available on demand, without copying output into every page.
  const batch=(await api(phone,'history',{chat_version:1,history_batch:1})).body;
  assert.equal(batch.rows[1].text,rows[1].text);
  assert.equal(batch.rows[1].detail,undefined);
  assert.ok(!JSON.stringify(batch).includes('echo test'));
  assert.equal((await api(phone,'detail',query)).body.output,'test');
  advance(3600001);
  const fresh=await login();
  const old=await history(fresh);
  assert.equal(old.length,2);
  assert.equal(old[1].detail,undefined);
  assert.equal((await api(fresh,'detail',query)).statusCode,403);
  assert.equal((await call('studio/renew',binding,host.refresh_token)).statusCode,200);
  assert.equal((await history(fresh))[1].detail.output,'test');
  const duplicate=await api(fresh,'send',{frame:input});
  assert.equal(duplicate.statusCode,200);
  assert.equal((await api(fresh,'send',{frame:{...input,text:'changed'}})).statusCode,409);
  await pair(fresh);
  assert.deepEqual(await history(fresh),[]);
});

test('without an online client, only new verified command steps request a private archive copy',async t=>{
  const {api,phone,host,login,binding,call,advance}=await publicFixture(t);
  const input={ns:'maistudio.session',v:1,id:'turn-a',kind:'input',text:'question',
    from:{device:'owner',session:'inbox'},to:{device:host.device_id,session:'room'}};
  const sent=(await api(phone,'send',{frame:input})).body;
  const machine=host.im.token;
  await api(machine,'ack',{ids:[sent.id]});
  const id='e'.repeat(64);
  const progress={...input,from:input.to,to:input.from,id:'command',kind:'progress',replyTo:input.id,
    text:JSON.stringify({messageVersion:1,id,sessionId:'room',turnId:input.id,seq:1,role:'assistant',active:false,
      created:0,completed:0,parts:[{kind:'tool',tool:'commandExecution',state:'completed',id,created:0}]})};
  for (let i=0;i<2;i++) await api(machine,'send',{frame:progress});
  const poll=async()=>(await api(machine,'poll',{detail_version:1})).body;
  const request=await poll();
  assert.deepEqual(request.messages,[]);
  assert.equal(request.detail_request.item,id);
  assert.equal((await poll()).detail_request,undefined);
  const detail={command:'echo sample',output:'sample',truncated:false};
  assert.equal((await api(machine,'detail-reply',{requestId:request.detail_request.requestId,detail})).statusCode,200);
  advance(90000);
  const token=await login();
  const history=async()=>(await api(token,'history',{chat_version:1})).body;
  const page=await history();
  assert.equal(page.rows[1].detail.output,'sample');
  assert.equal((await poll()).detail_request,undefined);
  assert.equal((await call('studio/revoke',binding,token)).statusCode,200);
  assert.deepEqual((await history()).rows,[]);
});

test('seven day owner input pages do not extend execution, even after a same-grant renewal',async t=>{
  const {api,call,phone,host,login,binding,advance}=await publicFixture(t);
  const input={ns:'maistudio.session',v:1,kind:'input',text:'owned',
    from:{device:'owner',session:'inbox'},to:{device:host.device_id,session:'room'}};
  for (let i=0;i<34;i++) assert.equal((await api(phone,'send',{frame:{...input,id:'turn'+i}})).statusCode,200);
  advance(3601000);
  const fresh=await login();
  const page=async after=>(await api(fresh,'history',{chat_version:1,after})).body;
  const a=await page(0),b=await page(a.next);
  assert.ok(a.more && !b.more);
  assert.equal(new Set([...a.rows,...b.rows].map(r=>r.turnId)).size,34);
  const grant=(await call('studio/renew',binding,host.refresh_token)).body.im;
  assert.equal((await api(fresh,'send',{frame:{...input,id:'turn0'}})).statusCode,200);
  assert.deepEqual((await api(grant.token,'poll')).body.messages,[]);
});

test('a voice and subsequent text retain their original captions across polls, projections and history',async t=>{
  const storage={upload:()=>({}),verify:()=>true,read:()=> 'fixture'};
  const {api,frame,phone,pc,authorize}=await deliveryFixture(t,{storage});
  const mac=(await authorize(phone,'copy-reader','desktop')).access_token;
  const voice={...frame('voice-input'),text:''};
  const attachment={name:'studio-voice-11s.m4a',kind:'file',size:31};
  const file_id=(await api(phone,'upload',{frame:voice,attachment})).body.file_id;
  const original={frame:voice,attachment,file_id};
  const first=(await api(phone,'send',original)).body.id;
  const text={...frame('m33'),text:'  hello  '};
  const second=(await api(phone,'send',{frame:text})).body.id;
  const poll=async (token,options)=>(await api(token,'poll',options)).body.messages;
  const before=await poll(pc.token,{detail_version:1});
  assert.deepEqual(before.map(m=>m.id),[first,second]);
  assert.deepEqual(before[0].frame,voice);
  assert.deepEqual(before[0].attachment,attachment);
  assert.equal(before[0].file_id,file_id);
  assert.deepEqual(before[1].frame,text);
  assert.deepEqual((await poll(mac,{sync_inputs:true}))[0].frame,voice);
  assert.equal((await api(phone,'history',{chat_version:1})).body.rows[0].text,'');
  assert.equal((await api(phone,'send',original)).body.id,first);
  await api(pc.token,'ack',{ids:[first,second]});
  assert.deepEqual(await poll(pc.token,{}),[]);
  assert.equal((await poll(mac,{sync_inputs:true})).length,2);
});

test('desktop history keeps each reply time across delayed reads, fragmented text and retries',async t=>{
  const {api,host,phone,advance,login}=await publicFixture(t);
  const turn='desktop-'+randomUUID();
  const base={ns:'maistudio.session',v:1,replyTo:turn,from:{device:host.device_id,session:'room'},
    to:{device:'owner',session:'inbox'}};
  const step=(seq,text,index)=>({...base,kind:'progress',id:randomUUID(),text:JSON.stringify({
    messageVersion:1,sessionId:'room',turnId:turn,id:'p'+seq,seq,created:0,completed:0,role:'assistant',
    active:false,parts:[{id:'p'+seq,kind:'text',text,created:0}],...(index?{fragment:{index,count:2}}:{})})});
  const send=async frame=>{
    const response=await api(host.im.token,'send',{frame});
    assert.equal(response.statusCode,200);
    return response.body.id;
  };
  const read=async (owner,after=0)=>(await api(owner,'history',{after,chat_version:1})).body;
  const first=step(1,'first');
  const receipt=await send(first);
  const initial=await read(phone);
  const start=initial.rows[0].created;
  advance(3*60000);
  await send(step(2,'ond',2));
  assert.deepEqual((await read(phone,initial.next)).rows,[]);
  advance(60000);
  await send(step(2,'sec',1));
  advance(11*60000);
  await send({...base,id:'end',kind:'result',text:'done'});
  advance(60000);
  assert.equal(await send(first),receipt);
  const page=await read(phone);
  assert.deepEqual(page.rows.map(x=>x.text),['first','second','done']);
  assert.deepEqual(page.rows.map(x=>x.created-start),[0,4*60000,15*60000]);
  if (process.env.STUDIO_TIME_SAMPLE)
    require('node:fs').writeFileSync(process.env.STUDIO_TIME_SAMPLE,JSON.stringify({...page,
      expected:['first','second','done'],expectedTimes:[start,start+240000,start+900000]}));
  assert.ok(page.rows.every(x=>x.expires===start+7*86400000 && x.position===initial.rows[0].position));
  assert.deepEqual((await read(phone,initial.next)).rows,page.rows.slice(1));
  advance(3600000);
  assert.deepEqual((await read(await login())).rows,page.rows);
});

test('standalone workstation images survive ACK as one non-executable seven-day history item',async t=>{
  let puts=0;
  const storage={upload:()=>{ ++puts;return {}; },verify:()=>true,read:()=> 'fixture'};
  const {api,frame,advance,phone,pc,login,authorize}=await deliveryFixture(t,{storage});
  const input=frame('image-alone');
  const attachment={name:'design.png',kind:'image',size:123};
  const image={...input,from:input.to,to:input.from,kind:'attachment',text:'来自 MaiStudio'};
  const begin={frame:image,attachment};
  const file_id=(await api(pc.token,'upload',begin)).body.file_id;
  const send={...begin,file_id};
  const first=await api(pc.token,'send',send);
  assert.equal(first.statusCode,200);
  const id=first.body.id;
  const history=async token=>(await api(token,'history',{chat_version:1})).body.rows;
  assert.equal((await api(phone,'poll')).body.messages.filter(m=>m.file_id===file_id).length,1);
  await api(phone,'ack',{ids:[id]});
  const rows=await history(phone);
  assert.equal(rows.length,1);
  assert.deepEqual([rows[0].kind,rows[0].turnId,rows[0].itemId,rows[0].fileId,rows[0].attachment],
    ['attachment',image.id,image.id,file_id,attachment]);
  assert.equal(rows[0].expires-rows[0].created,7*86400000);
  assert.deepEqual((await api(phone,'history')).body.rows,[]);
  assert.deepEqual((await api(pc.token,'upload',begin)).body,{ok:true,accepted_id:id});
  assert.equal(puts,1);
  assert.equal((await api(pc.token,'send',send)).body.id,id);
  assert.equal((await api(pc.token,'upload',{...begin,frame:{...image,text:'changed'}})).statusCode,409);
  assert.equal((await api(phone,'poll')).body.messages.length,0);
  assert.equal((await api(pc.token,'poll')).body.messages.length,0);
  advance(3600001);
  const fresh=await login();
  const reader=(await authorize(fresh,'new-reader','desktop')).access_token;
  const other=await login('13900000002');
  assert.deepEqual(await history(reader),rows);
  assert.equal((await api(reader,'download',{file_id,history:true})).statusCode,200);
  assert.deepEqual(await history(other),[]);
  assert.equal((await api(other,'download',{file_id,history:true})).statusCode,403);
  advance(7*86400000-3600001);
  const later=await login();
  assert.deepEqual(await history(later),[]);
  assert.equal((await api(later,'download',{file_id,history:true})).statusCode,403);
});


test('an acknowledged standalone image retry after queue expiry reuses the receipt until revocation',async t=>{
  let puts=0;
  const storage={upload:()=>{ ++puts;return {}; },verify:()=>true,read:()=> 'fixture'};
  const {api,host,binding,advance,phone,login,call}=await publicFixture(t,{storage});
  const frame={ns:'maistudio.session',v:1,kind:'attachment',id:randomUUID(),text:'来自 MaiStudio',
    from:{device:host.device_id,session:'room'},to:{device:'owner',session:'inbox'}};
  const begin={frame,attachment:{kind:'image',name:'image.png',size:100}};
  const file_id=(await api(host.im.token,'upload',begin)).body.file_id;
  const sent=await api(host.im.token,'send',{...begin,file_id});
  assert.equal(sent.statusCode,200);
  await api(phone,'ack',{ids:[sent.body.id]});
  advance(3601000);
  const fresh=await login();
  const grant=(await call('studio/renew',binding,host.refresh_token)).body.im;
  const retry=await api(grant.token,'upload',begin);
  assert.deepEqual(retry.body,{ok:true,accepted_id:sent.body.id});
  assert.equal(puts,1);
  assert.deepEqual((await api(grant.token,'send',{...begin,file_id})).body,sent.body);
  assert.equal((await api(grant.token,'upload',{...begin,frame:{...frame,text:'changed'}})).statusCode,409);
  assert.deepEqual((await api(fresh,'poll')).body.messages,[]);
  assert.equal((await api(fresh,'history',{chat_version:1})).body.rows.length,1);
  assert.equal((await call('studio/revoke',binding,fresh)).statusCode,200);
  assert.deepEqual((await api(fresh,'history',{chat_version:1})).body.rows,[]);
  assert.equal((await api(fresh,'download',{file_id,history:true})).statusCode,403);
});

test('MaiIM and Studio enforce media limits before issuing upload tickets', () => {
  const {validFile}=require('./studio-maiim');
  const {attachment}=require('./maiim-chat-media');
  for (const [kind,name,mb] of [['image','a.png',28],['voice','studio-voice-2s.m4a',28],
                                ['file','a.bin',100],['video','a.mp4',100]]) {
    const limit=mb*1024*1024;
    for (const size of [0,limit-1,limit,limit+1]) {
      const valid=size>0 && size<=limit;
      assert.equal(!!validFile({kind:kind==='image'?'image':'file',name,size}),valid);
      const info={kind,name:kind==='voice'?'recording.m4a':name,size,duration:2,sha256:'a'.repeat(64)};
      assert.equal(!!attachment({kind,attachment:info}),valid);
    }
  }
});

// Reproduce a cold phone with more than one small page of unrelated rows.
// The preview must include standalone FC1 records without inventing an input.
test('cold desktop preview and bulk deliver four snapshots alongside text',async t=>{
  const {api,phone,host}=await publicFixture(t);
  const turn='desktop-'+randomUUID();
  const base={ns:'maistudio.session',v:1,replyTo:turn,from:{device:host.device_id,session:'room'},
    to:{device:'owner',session:'inbox'}};
  const send=async frame=>assert.equal((await api(host.im.token,'send',{frame})).statusCode,200);
  for (let i=0;i<45;i++) await send({...base,from:{...base.from,session:'other'},replyTo:'desktop-'+randomUUID(),
    id:randomUUID(),kind:'result',text:'older'});
  await send({...base,id:randomUUID(),kind:'progress',text:JSON.stringify({messageVersion:1,sessionId:'room',
    turnId:turn,id:'before',role:'assistant',seq:1,active:false,parts:[{kind:'text',id:'before',text:'before'}]})});
  const actions=['add','update','rename','delete'];
  const snapshots=[];
  for (const [i,action] of actions.entries()) {
    const id=String(i).repeat(64);
    const file={action,path:'App/File.swift',additions:1,deletions:1};
    if (action==='rename') file.oldPath='App/Old.swift';
    await send({...base,id:randomUUID(),kind:'progress',text:JSON.stringify({messageVersion:1,sessionId:'room',
      turnId:turn,id,role:'assistant',seq:i+2,active:false,created:0,completed:0,
      parts:[{kind:'tool',id,tool:'fileChange',state:'completed',created:0,file}]})});
    const request=(await api(host.im.token,'poll',{detail_version:1})).body.detail_request;
    assert.equal(request.item,id);
    const detail={content:i===0?'行'.repeat(9600):i===3?'old':'@@ -1 +1 @@\n-old\n+new',truncated:i===0};
    snapshots.push(detail);
    assert.equal((await api(host.im.token,'detail-reply',{requestId:request.requestId,detail})).statusCode,200);
  }
  await send({...base,id:randomUUID(),kind:'result',text:'after'});
  const read=async options=>(await api(phone,'history',{chat_version:1,recent_desktop:true,...options})).body;
  const small=await read({});
  assert.equal(small.more,true);
  const batch=await read({history_batch:1});
  assert.equal(batch.rows.length,51);
  const pages=[small,await read({after:small.next}),batch];
  if (process.env.STUDIO_FC1_SAMPLE)
    require('node:fs').writeFileSync(process.env.STUDIO_FC1_SAMPLE,JSON.stringify(pages));
  for (const page of pages) {
    const rows=page.rows.filter(r=>r.turnId===turn);
    assert.deepEqual(rows.filter(r=>!r.kind).map(r=>r.text),['before','after']);
    assert.deepEqual(rows.filter(r=>r.kind==='tool').map(({detail:{content,truncated}})=>({content,truncated})),snapshots);
  }
});

test('recent history includes a Mac chat reply with its input before older tool pages drain',async t=>{
  const {api,phone,host,call,binding}=await publicFixture(t);
  const input={ns:'maistudio.session',v:1,id:'mac-input',kind:'input',text:'original',
    from:{device:'owner',session:'inbox'},to:{device:host.device_id,session:'room'}};
  const send=async(token,frame)=>assert.equal((await api(token,'send',{frame})).statusCode,200);
  const fill=async start=>{
    for (let i=start;i<start+40;i++)
      await send(phone,{...input,id:'other-'+i,to:{...input.to,session:'other'}});
  };
  await fill(0);
  await send(phone,input);
  const reply={...input,from:input.to,to:input.from,replyTo:input.id};
  for (let seq=1;seq<=40;seq++) {
    const id=seq.toString(16).padStart(64,'0');
    const step={messageVersion:1,id,turnId:input.id,sessionId:'room',role:'assistant',seq,active:false,
      created:0,completed:0,parts:[{id,kind:'tool',tool:'commandExecution',created:0,state:'completed',exitCode:0}]};
    await send(host.im.token,{...reply,id,kind:'progress',text:JSON.stringify(step)});
  }
  await send(host.im.token,{...reply,id:'mac-final',kind:'result',text:'answer'});
  await send(phone,{...input,id:'follow-up',text:'next question'});
  const read=async body=>(await api(phone,'history',{chat_version:1,...body})).body;
  const batch=await read({history_batch:1,recent_desktop:true});
  assert.equal(batch.more,false);
  assert.equal(batch.rows.length,83);
  assert.equal(batch.rows.filter(r=>r.kind==='tool').length,40);
  assert.deepEqual((await read({history_batch:1,after:batch.next})).rows,[]);
  const page=await read({recent_desktop:true});
  assert.deepEqual(page.rows.filter(r=>r.session==='room').map(r=>r.text),['original','answer','next question']);
  assert.ok(page.more && page.rows.length<=32);
  assert.equal(page.next,20);
  assert.equal(new Set(page.rows.map(r=>r.itemId)).size,page.rows.length);
  const pages=[page];
  while (pages.at(-1).more) pages.push(await read({after:pages.at(-1).next}));
  assert.equal(new Set(pages.flatMap(p=>p.rows.map(r=>r.itemId))).size,83);
  if(process.env.STUDIO_CHAT_PREVIEW_SAMPLE)
    require('node:fs').writeFileSync(process.env.STUDIO_CHAT_PREVIEW_SAMPLE,JSON.stringify(pages));
  assert.equal((await call('studio/revoke',binding,phone)).statusCode,200);
  assert.deepEqual((await read({recent_desktop:true})).rows,[]);
  assert.deepEqual((await read({history_batch:1})).rows,[]);
});

test('only the active owner can return a one-shot approval to the original Studio input',async t=>{
  const {api,phone,host}=await publicFixture(t);
  const from={device:'owner',session:'inbox'},to={device:host.device_id,session:'room'};
  const input={ns:'maistudio.session',v:1,from,to,id:'original',text:'test',kind:'input'};
  const decision={...input,kind:'approval_decision',id:randomUUID(),approvalId:randomUUID(),replyTo:input.id,text:'allow_once'};
  const send=(frame,extra={})=>api(phone,'send',{frame,target_grant:host.im.grant_id,...extra});
  assert.equal((await send(input)).statusCode,200);
  for (const bad of [{text:'allow_always'},{approvalId:''},{replyTo:'wrong'},{command:'other'},
                     {to:{...to,session:'wrong'}},{from:{...from,device:'peer'}}])
    assert.notEqual((await send({...decision,...bad})).statusCode,200);
  assert.notEqual((await send(decision,{target_grant:'other'})).statusCode,200);
  assert.notEqual((await api(phone,'send',{frame:decision})).statusCode,200);
  assert.notEqual((await api(host.im.token,'send',{frame:decision})).statusCode,200);
  assert.equal((await send(decision)).statusCode,200);
  assert.equal((await send(decision)).statusCode,200);
  const mail=(await api(host.im.token,'poll')).body.messages;
  assert.deepEqual(mail.filter(m=>m.frame.kind==='approval_decision').map(m=>m.frame),[decision]);
  assert.deepEqual((await api(phone,'history',{chat_version:1})).body.rows.map(r=>r.kind),['input']);
});
