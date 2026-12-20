'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {createAccountAuthorizer}=require('./session-sync-server');
const endpoints=['http://127.0.0.1:9101','http://127.0.0.1:9102'];
const headers={authorization:'Bearer '+'p'.repeat(43)};
const ok=()=>({status:200,json:async()=>({user:{id:'alice'},device_slot:'mac',login_session_id:'first'})});

test('read-only device authorization switches on outage and keeps the working endpoint',async()=>{
  const calls=[];
  const check=createAccountAuthorizer(endpoints,async (url,options)=>{
    calls.push(url);
    assert.equal(options.redirect,'manual');
    assert.equal(options.headers.Authorization,headers.authorization);
    if (url.startsWith(endpoints[0])) throw Error('offline');
    return ok();
  });
  assert.equal((await check(headers)).accountId,'alice');
  assert.equal((await check(headers)).loginSessionId,'first');
  assert.deepEqual(calls,[endpoints[0],endpoints[1],endpoints[1]].map(s=>s+'/v1/auth/me'));
});
test('never shop for a different answer to a denial, malformed success, redirect or throttling',async()=>{
  for (const status of [401,403,429,302,200]) {
    let requests=0;
    const check=createAccountAuthorizer(endpoints,async()=>{
      requests++;
      return {status,json:async()=>({user:{id:'alice'}})};
    });
    if (status===401 || status===403) assert.equal(await check(headers),null);
    else await assert.rejects(check(headers),{code:'AUTH_UNAVAILABLE'});
    assert.equal(requests,1);
  }
});

test('pool requires dedicated origins and rejects ambiguous configuration',()=>{
  const {endpoints,configured}=require('./maiim-origin');
  for (const list of [[],Array(9).fill('https://a'),['https://a','https://a:443/'],
    ['http://a'],['https://a/path'],['https://user@example.org'],['https://a?token=x']])
    assert.throws(()=>endpoints(list));
  assert.throws(()=>configured({single:'https://a',plural:'[]'},'single','plural'));
  assert.throws(()=>configured({plural:'{}'},'single','plural'));
});

test('account gateway failover sees the same rotation and new device login',async t=>{
  const {openStore}=require('./store');
  const {createAuthService}=require('./service');
  const {createServer}=require('./server');
  const {once}=require('node:events');
  const {randomBytes}=require('node:crypto');
  const db=openStore(':memory:');
  let code,time=Date.now();
  const service=createAuthService({db,now:()=>time,sms:{async send(_,value){code=value;}},
    secret:randomBytes(32).toString('hex'),imSecret:randomBytes(32).toString('hex'),sdkAppId:123456789});
  const servers=[createServer(service),createServer(service)];
  t.after(()=>{
    for (const server of servers) {server.close();server.closeAllConnections();}
    db.close();
  });
  const origins=await Promise.all(servers.map(async server=>{
    server.listen(0,'127.0.0.1');
    await once(server,'listening');
    return 'http://127.0.0.1:'+server.address().port;
  }));
  const post=async(origin,path,body)=>{
    const response=await fetch(origin+'/v1/auth/'+path,{method:'POST',
      headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
    assert.equal(response.status,200);
    return response.json();
  };
  const login=async origin=>{
    const params={phone:'13900000001',age_confirmed_14_plus:true};
    const challenge=await post(origin,'sms/challenge',params);
    return post(origin,'sms/verify',{...params,challenge_id:challenge.challenge_id,code,device_slot:'ios_phone'});
  };
  const check=createAccountAuthorizer(origins);
  const authorize=session=>check({authorization:'Bearer '+session.access_token});
  const initial=await login(origins[0]);
  const principal=await authorize(initial);
  assert.equal(principal.slot,'ios_phone');
  const closed=once(servers[0],'close');
  servers[0].close();servers[0].closeAllConnections();await closed;
  const current=await post(origins[1],'refresh',{refresh_token:initial.refresh_token});
  assert.equal(await authorize(initial),null);
  assert.deepEqual(await authorize(current),principal);
  time+=61000;
  const next=await login(origins[1]);
  assert.equal(await authorize(current),null);
  assert.notEqual((await authorize(next)).loginSessionId,principal.loginSessionId);
});

test('directory failover never repeats an uncertain bind and pins the store',async()=>{
  const {directoryPool}=require('./maiim-directory-pool');
  const {randomUUID}=require('node:crypto');
  const calls=[],authority=randomUUID();
  const env={MAIIM_DIRECTORY_URLS:'["https://a","https://b"]'};
  assert.throws(()=>directoryPool(env,{}));
  env.MAIIM_DIRECTORY_ID=authority;
  const pool=directoryPool(env,{},({address})=>({
    async call(op,body){
      calls.push([address,op]);
      if (body.authority!==authority || address==='https://a') throw Error('dropped reply');
      return {authority, routes:[]};
    },close(){}
  }));
  await assert.rejects(pool.call('bind',{}));
  assert.deepEqual((await pool.call('prior',{})).routes,[]);
  assert.deepEqual(calls,[['https://a','bind'],['https://b','prior']]);
  pool.close();
  await assert.rejects(pool.call('view',{}));
  const unrelated=directoryPool(env,{},()=>({call:async()=>({authority:randomUUID()}),close(){}}));
  await assert.rejects(unrelated.call('view',{}));
  unrelated.close();
});

test('pinned directory refuses a missing or foreign file before pruning its members',t=>{
  const {createDirectory}=require('./maiim-directory');
  const {randomUUID}=require('node:crypto');
  const fs=require('node:fs');
  const dir=fs.mkdtempSync(require('node:path').join(require('node:os').tmpdir(),'directory-'));
  t.after(()=>fs.rmSync(dir,{recursive:true,force:true}));
  const file=dir+'/test.db',wrong=randomUUID(),allowed=new Set(['b']);
  assert.throws(()=>createDirectory(Date.now,file,allowed,wrong));
  assert.equal(fs.existsSync(file),false);
  const store=createDirectory(Date.now,file);
  const body={account:'fixture',slot:'mac',previous:null,
    device:{device_slot:'mac',device_id:'mac',login_session_id:'first'},sessions:[]};
  const saved=store.handle('a','bind',body);
  store.close();
  assert.throws(()=>createDirectory(Date.now,file,allowed,wrong),/Unexpected directory/);
  const reopened=createDirectory(Date.now,file,new Set(['a']),store.id);
  try {assert.equal(reopened.handle('a','view',body).routes[0].generation,saved.generation);}
  finally {reopened.close();}
});

test('gateway errors switch read-only checks without following redirects or retrying denials',async()=>{
  const {createFriendAccess}=require('./session-sync-server');
  for (const status of [502,503,504,400,401,403,404,429,307]) {
    const calls=[];
    const access=createFriendAccess(endpoints,async(url,options)=>{
      calls.push({url,redirect:options.redirect,method:options.method});
      if (calls.length===1) return new Response('{}',{status});
      return new Response('{"allowed":true}');
    });
    const result=access(headers,{});
    if ([502,503,504].includes(status)) {
      assert.deepEqual(await result,{allowed:true});
      assert.equal(calls[1].url,endpoints[1]+'/v1/friends/session-access');
    } else {
      if (status===404) assert.equal(await result,null);
      else await assert.rejects(result);
      assert.equal(calls.length,1);
    }
    assert.equal(calls[0].redirect,'manual');
    assert.equal(calls[0].method,'POST');
  }
});
