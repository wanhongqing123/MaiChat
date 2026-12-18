'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {once}=require('node:events');
const {sessionRoutes}=require('./maiim-routes');
const {createServer}=require('./server');
const primary={ip:'192.0.2.10',quic:443,tls:8443,wss:443};
const edge={ip:'192.0.2.11',quic:443,tls:8443,wss:0};

test('only numeric Session nodes with a usable fallback are accepted',()=>{
  assert.equal(sessionRoutes()('account','mac'),undefined);
  for(const nodes of [[],[edge],[primary,primary],[{...primary,tls:65536}],
      [{...primary,ip:'host.invalid'}],[{...primary,wss:80}],[{...primary,quic:'443'}],
      [{...primary,certificate:'other'}]]) assert.throws(()=>sessionRoutes(JSON.stringify(nodes)));
});

test('login and renewal supply stable ordered routes for a device slot without changing other responses',async t=>{
  const routes=sessionRoutes(JSON.stringify([primary,edge]));
  const order=new Set(Array.from({length:60},(_,i)=>routes('test-'+i,'mac')[0].ip));
  assert.equal(order.size,2);
  const fixture=createServer({handle:async({path})=>({
    statusCode:path.endsWith('deny')?401:200,
    body:{user:{id:'user'},device_slot:'ios_phone',access_token:'test',refresh_token:'test'}
  })},routes);
  t.after(()=>fixture.close());
  fixture.listen(0,'127.0.0.1');
  await once(fixture,'listening');
  const call=async path=>(await fetch('http://127.0.0.1:'+fixture.address().port+path,{method:'POST'})).json();
  for(const path of ['/v1/auth/password/login','/v1/auth/refresh','/v1/auth/desktop/claim'])
    assert.deepEqual((await call(path)).maiim_nodes,routes('user','ios_phone'));
  for(const path of ['/v1/auth/deny','/v1/im/credential'])
    assert.equal((await call(path)).maiim_nodes,undefined);
});

test('a larger ingress pool rotates first choice but bounds the dial list and retains both WSS peers',()=>{
  const pool=Array.from({length:24},(_,i)=>({...edge,ip:'192.0.2.'+(i+1),wss:i<2?443:0}));
  const routes=sessionRoutes(JSON.stringify(pool));
  const seen=new Set();
  for(let i=0;i<400;i++) {
    const ordered=routes('test-'+i,'mac');
    assert.equal(ordered.length,8);
    assert.equal(ordered.filter(n=>n.wss).length,2);
    seen.add(ordered[0].ip);
  }
  assert.equal(seen.size,pool.length);
});

test('a large local pool cannot crowd out another region or both WSS alternatives',()=>{
  const nodes=Array.from({length:30},(_,i)=>({...primary,ip:'192.0.2.'+(i+1),
    region:i<28?'west':i===28?'east':'south',wss:i===29?0:443}));
  const routes=sessionRoutes(JSON.stringify(nodes));
  for (const slot of ['ios_phone','mac','windows','android_phone']) {
    const sample=routes('same-user',slot);
    assert.equal(sample.length,8);
    assert.ok(sample.some(n=>n.ip==='192.0.2.29' && n.wss));
    assert.ok(sample.some(n=>n.ip==='192.0.2.30'));
    assert.ok(sample.every(n=>!('region' in n)));
  }
  for (const region of ['',null,123,'a b','a'.repeat(33)])
    assert.throws(()=>sessionRoutes(JSON.stringify([{...primary,region}])));
});
