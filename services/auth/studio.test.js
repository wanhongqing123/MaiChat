// All identities, SMS challenges, witnesses and signatures are local and ephemeral.
'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { randomUUID, randomBytes, createHash } = require('node:crypto');
const { openStore } = require('./store');
const { createAuthService } = require('./service');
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
  const call = (path,body,token) => service.handle({ path:'/v1/auth/'+path,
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
  return { call,login,scan,authorize,imports,advance:n=>{clock+=n;} };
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
