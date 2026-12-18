'use strict';

// Disposable real worker processes. Signals below are sent only to the
// fixture's own children. No user accounts, cloud endpoints or live DBs.
const test=require('node:test');
const assert=require('node:assert/strict');
const http=require('node:http');
const net=require('node:net');
const tls=require('node:tls');
const fs=require('node:fs');
const {X509Certificate}=require('node:crypto');
const {join}=require('node:path');
const {tmpdir}=require('node:os');
const {execFileSync,spawn}=require('node:child_process');
const {once}=require('node:events');
const {createInterface}=require('node:readline');
const {setTimeout:pause}=require('node:timers/promises');
const {WebSocket}=require('ws');
const {openSessionSyncStore}=require('./session-sync-store');
const {createLedgerServer,createClient,members,credentials}=require('./maiim-coordination');

function certificates(dir,ids) {
  const file=name=>join(dir,name);
  const openssl=(...args)=>execFileSync('openssl',args,{cwd:dir,stdio:'ignore'});
  openssl('req','-new','-x509','-nodes','-newkey','ec','-pkeyopt','ec_paramgen_curve:prime256v1',
    '-days','1','-subj','/CN=Local Test CA','-addext','basicConstraints=critical,CA:TRUE',
    '-keyout','ca.key','-out','ca.pem');
  fs.writeFileSync(file('ext'),'subjectAltName=IP:127.0.0.1,DNS:localhost\nextendedKeyUsage=serverAuth,clientAuth\n');
  const identities={},pins={};
  for (const id of ids) {
    openssl('req','-new','-nodes','-newkey','ec','-pkeyopt','ec_paramgen_curve:prime256v1',
      '-subj','/CN='+id,'-keyout',id+'.key','-out',id+'.csr');
    openssl('x509','-req','-in',id+'.csr','-CA','ca.pem','-CAkey','ca.key','-CAcreateserial',
      '-days','1','-out',id+'.pem','-extfile','ext');
    identities[id]={MAIIM_CLUSTER_CA:file('ca.pem'),MAIIM_CLUSTER_KEY:file(id+'.key'),MAIIM_CLUSTER_CERT:file(id+'.pem')};
    pins[id]=new X509Certificate(fs.readFileSync(file(id+'.pem'))).fingerprint256;
  }
  return {identities,pins};
}

async function ports(count) {
  const listeners=[];
  try {
    for(let i=0;i<count;++i) {
      const server=net.createServer().listen(0,'127.0.0.1');
      listeners.push(server);
      await once(server,'listening');
    }
    return listeners.map(s=>s.address().port);
  } finally {for(const server of listeners) server.close();}
}
async function until(check,timeout=9000) {
  const deadline=performance.now()+timeout;
  do {
    const value=await check();
    if (value) return value;
    await pause(50);
  } while (performance.now()<deadline);
  throw Error('Timed out waiting for cluster');
}
// Exercise the native post-handshake records from a non-writer node.
// A transport welcome alone does not prove the ledger is reachable.
async function directPresence(port,ca) {
  const socket=tls.connect({host:'127.0.0.1',port,ca,minVersion:'TLSv1.3',ALPNProtocols:['maiim/1']});
  const send=(kind,body)=>{
    const bytes=Buffer.from(body);
    const prefix=Buffer.alloc(5);
    prefix[0]=kind;
    prefix.writeUInt32BE(bytes.length,1);
    socket.write(Buffer.concat([prefix,bytes]));
  };
  try {
    await once(socket,'secureConnect');
    assert.equal(socket.alpnProtocol,'maiim/1');
    const frames=[];
    let input=Buffer.alloc(0);
    socket.on('data',chunk=>{
      input=Buffer.concat([input,chunk]);
      while (input.length>=5 && input.length>=5+input.readUInt32BE(1)) {
        const size=input.readUInt32BE(1);
        frames.push({type:input[0],body:input.subarray(5,5+size)});
        input=input.subarray(5+size);
      }
    });
    send(1,tokens.android_phone);
    await until(()=>frames.some(frame=>frame.type===2));
    send(3,JSON.stringify({op:'presence',id:'native',body:{device_id:'test-phone',
      name:'mobile',maiim_version:1,maiim_sync:1,sessions:[]}}));
    const result=await until(()=>frames.filter(frame=>frame.type===3).map(f=>JSON.parse(f.body))
      .find(frame=>frame.id==='native'));
    assert.equal(result.status,200);
    assert.equal(result.body.login_session_id,'android_phonelogin');
  } finally {socket.destroy();}
}

// With the native harness built, verify that the real client negotiates
// QUIC through a non-writer IP. There is no TCP listener on this port.
const nativeDirectory=process.env.MAIIM_TEST_BINARY_DIR;
async function quicPresence(dir,port) {
  const client=spawn(join(nativeDirectory,'maiim-quic-client-test'),
    [String(port),join(dir,'ca.pem'),tokens.tablet,join(dir,'viewer.sqlite')],
    {env:{},stdio:['pipe','pipe','inherit']});
  const frames=[];
  createInterface({input:client.stdout}).on('line',line=>frames.push(JSON.parse(line)));
  try {
    await until(()=>frames.find(frame=>frame.type==='connected'));
    client.stdin.write(JSON.stringify({id:'native',op:'presence',body:{device_id:'tablet-test',
      name:'tablet',maiim_version:1,maiim_sync:1,sessions:[]}})+'\n');
    const response=await until(()=>frames.find(frame=>frame.type==='response' && frame.id==='native'));
    assert.equal(response.status,200);
    assert.equal(response.body.login_session_id,'tabletlogin');
  } finally {
    client.stdin.end();
    if (client.exitCode===null && !client.signalCode) await once(client,'exit');
  }
}

const tokens={tablet:'t'.repeat(43),mac:'m'.repeat(43),ios_phone:'p'.repeat(43),android_phone:'n'.repeat(43)};
async function client(port,slot,clients) {
  const ws=new WebSocket('ws://127.0.0.1:'+port+'/v1/session-sync/ws',
    {headers:{authorization:'Bearer '+tokens[slot]},handshakeTimeout:2500});
  clients.push(ws);
  const frames=[];
  let sequence=0;
  ws.on('message',data=>frames.push(JSON.parse(data.toString())));
  await once(ws,'open');
  ws.on('error',()=>{});
  return {
    frames,
    async request(op,body) {
      const id='test'+(++sequence);
      ws.send(JSON.stringify({op,body,id}));
      const frame=await until(()=>frames.find(f=>f.type==='response' && f.id===id),4000);
      assert.equal(frame.status,200,op+' status '+frame.status);
      return frame.body;
    },
    delivered() {return frames.filter(f=>f.type==='inbox').flatMap(f=>f.messages);}
  };
}

test('three independent gateways recover after writer SIGKILL and an unresponsive successor',
  {timeout:45000,skip:process.platform==='win32'},async t=>{
  const dir=fs.mkdtempSync(join(tmpdir(),'maiim-ha-'));
  const children=new Map(),clients=[];
  const ids=['a','b','c'];
  const {identities,pins}=certificates(dir,[...ids,'ledger','unlisted']);
  const approved=JSON.stringify(Object.fromEntries(ids.map(id=>[id,pins[id]])));
  const db=openSessionSyncStore(join(dir,'ledger.db'),{exclusive:true});
  const ledger=createLedgerServer({db,identity:credentials(identities.ledger),allowed:members(approved),ttl:1800});
  const auth=http.createServer((req,res)=>{
    const slot=Object.keys(tokens).find(key=>'Bearer '+tokens[key]===req.headers.authorization);
    if (!slot || req.url!=='/v1/auth/me') {res.writeHead(401);return res.end();}
    res.end(JSON.stringify({user:{id:'fixture'},device_slot:slot,login_session_id:slot+'login'}));
  });
  ledger.listen(0,'127.0.0.1');
  auth.listen(0,'127.0.0.1');
  await Promise.all([once(ledger,'listening'),once(auth,'listening')]);
  const address='https://127.0.0.1:'+ledger.address().port;
  const monitor=createClient({address,identity:credentials(identities.a)});
  t.after(async()=>{
    for(const c of clients) c.terminate();
    for(const worker of children.values()) if(worker.exitCode===null && !worker.signalCode) {
      const stopped=once(worker,'exit');worker.kill('SIGKILL');await stopped;
    }
    monitor.close();
    for (const server of [ledger,auth]) {server.close();server.closeAllConnections();}
    db.close();
    fs.rmSync(dir,{recursive:true,force:true});
  });
  const outsider=createClient({address,identity:credentials(identities.unlisted)});
  await assert.rejects(outsider.call('status'));outsider.close();
  const assigned=await ports(12);
  const workers=Object.fromEntries(ids.map((id,i)=>[id,'https://127.0.0.1:'+assigned[i]]));
  const external=id=>assigned[3+ids.indexOf(id)];
  const direct=id=>assigned[6+ids.indexOf(id)];
  const quic=id=>assigned[9+ids.indexOf(id)];
  const status=()=>monitor.call('status');
  const ready=async id=>{
    try {
      const res=await fetch('http://127.0.0.1:'+external(id)+'/health',
        {headers:{connection:'close'},signal:AbortSignal.timeout(500)});
      return res.ok && (await res.json()).ok;
    } catch {return false;}
  };
  async function boot(id) {
    const settings=identities[id];
    const proc=spawn(process.execPath,[join(__dirname,'session-sync-server.js')],{
      env:{...settings,TMPDIR:dir,...(nativeDirectory?{MAIIM_QUIC_PORT:String(quic(id)),
        MAIIM_QUIC_EXECUTABLE:join(nativeDirectory,'maiim-quic-gateway'),
        MAIIM_QUIC_CERT:settings.MAIIM_CLUSTER_CERT,MAIIM_QUIC_KEY:settings.MAIIM_CLUSTER_KEY}:{}),MAIIM_NODE_ID:id,MAIIM_MEMBERS:approved,MAIIM_WORKERS:JSON.stringify(workers),
        MAIIM_WORKER_PORT:String(assigned[ids.indexOf(id)]),MAIIM_LEDGER_URL:address,
        MAIIM_AUTH_ORIGIN:'http://127.0.0.1:'+auth.address().port,
        MAICHAT_SESSION_SYNC_PORT:String(external(id)),MAIIM_TCP_PORT:String(direct(id)),
        MAIIM_TCP_CERT:settings.MAIIM_CLUSTER_CERT,MAIIM_TCP_KEY:settings.MAIIM_CLUSTER_KEY},
      stdio:['ignore','ignore','inherit']});
    children.set(id,proc);
    await until(()=>ready(id));
  }
  await boot('a');await Promise.all([boot('b'),boot('c')]);
  assert.equal((await status()).primary,'a');
  await directPresence(direct('b'),credentials(identities.b).ca);
  const presence=(slot)=>({device_id:slot+'device',name:slot,maiim_version:1,maiim_sync:1,maiim_controls:1,
    maiim_actions:1,sessions:slot==='mac'?[{id:'room',title:'Test',updated_at:1,busy:true,turnId:'turn'}]:[]});
  async function bind(ownerId,viewerId) {
    const owner=await client(external(ownerId),'mac',clients);
    const viewer=await client(external(viewerId),'ios_phone',clients);
    await owner.request('presence',presence('mac'));
    await viewer.request('presence',presence('ios_phone'));
    const row=(await viewer.request('catalog',{})).sessions.find(s=>s.id==='room');
    return {owner,viewer,target:{to_slot:'mac',to_login_session_id:'maclogin',session_id:'room',session_epoch:row.session_epoch}};
  }
  if (nativeDirectory) await quicPresence(dir,quic('c'));
  const {owner,viewer,target}=await bind('b','c');
  const stop={...target,action:'stop',request_id:'stop1',target_id:'turn'};
  await viewer.request('session.control',stop);
  const item=await until(()=>owner.delivered().find(m=>m.kind==='session.control'));
  const a=children.get('a');
  const before=performance.now();
  const exited=once(a,'exit');a.kill('SIGKILL');await exited;
  const next=await until(async()=>{const node=(await status()).primary;return node && node!=='a' && node;});
  await until(async()=>await ready('b') && await ready('c'));
  const again=await bind('b','c');
  await directPresence(direct(next==='b'?'c':'b'),credentials(identities.b).ca);
  t.diagnostic('Automatic takeover after process exit through both surviving IPs: '+Math.round(performance.now()-before)+' ms');
  assert.deepEqual(again.target,target);
  const ack={session_id:'room',session_epoch:target.session_epoch,from_slot:'ios_phone',
    from_login_session_id:'ios_phonelogin',request_id:'stop1',input_id:item.id,
    result:{ok:true,action:'stop',target_id:'turn'}};
  assert.equal((await again.owner.request('session.commit',ack)).state,'applied');
  assert.ok(!again.owner.delivered().some(m=>m.kind==='session.control'));
  const survivor=next==='b'?'c':'b';
  // Resume ordinary traffic through different ingress IPs on the new term.
  await again.viewer.request('room.follow',{session_id:'room',owner_slot:'mac',
    owner_login:'maclogin',session_epoch:target.session_epoch});
  await again.owner.request('room.live',{session_id:'room',messages:[{id:'fresh',role:'assistant',
    parts:[{kind:'text',id:'part',text:'new message'}]}]});
  await until(()=>again.viewer.frames.find(f=>f.type==='room.live' && f.body.messages[0]?.id==='fresh'));
  assert.equal(db.prepare('SELECT COUNT(*) n FROM sync_room_messages').get().n,0);
  // Simulate a viewer retrying concurrent submissions via the new writer.
  const inputs=Array.from({length:12},(_,i)=>({...target,request_id:'input_'+i,text:'fixture '+i}));
  await Promise.all(inputs.map(body=>again.viewer.request('session.submit',body)));
  await until(()=>again.owner.delivered().filter(m=>m.kind==='session.input').length===inputs.length);
  const paused=children.get(next);
  paused.kill('SIGSTOP');
  await until(async()=> (await status()).primary===survivor);
  paused.kill('SIGCONT');
  await until(()=>ready(next));
  if (nativeDirectory) await quicPresence(dir,quic(next));
  const last=await bind(survivor,next);
  assert.equal((await last.viewer.request('session.query',{...target,request_ids:['stop1']})).receipts[0].state,'applied');
  assert.equal((await last.owner.request('session.commit',ack)).duplicate,true);
  assert.equal(db.prepare("SELECT count(*) n FROM sync_envelopes WHERE kind='session.control'").get().n,1);
  await boot('a');
  assert.equal((await status()).primary,survivor);
  for (const body of inputs) assert.equal((await last.viewer.request('session.submit',body)).duplicate,true);
  assert.equal(db.prepare("SELECT count(*) n FROM sync_envelopes WHERE kind='session.input'").get().n,inputs.length);
  assert.ok(!last.owner.delivered().some(m=>m.kind==='session.input'));
  assert.ok(!last.owner.delivered().some(m=>m.kind==='session.control'));
});
