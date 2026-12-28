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
async function directPresence(port,ca,local=false) {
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
      name:'mobile',maiim_version:1,maiim_sync:1,maiim_local:local?1:undefined,sessions:[]}}));
    const result=await until(()=>frames.filter(frame=>frame.type===3).map(f=>JSON.parse(f.body))
      .find(frame=>frame.id==='native'));
    assert.equal(result.status,200);
    assert.equal(result.body.login_session_id,'android_phonelogin');
  } finally {socket.destroy();}
}

// With the native harness built, verify that the real client negotiates
// QUIC through a non-writer IP. There is no TCP listener on this port.
const nativeDirectory=process.env.MAIIM_TEST_BINARY_DIR;
async function quicPresence(dir,port,local=false,exercise,studio=false) {
  const client=spawn(join(nativeDirectory,'maiim-quic-client-test'),
    [String(port),join(dir,'ca.pem'),tokens.tablet,join(dir,'viewer.sqlite')],
    {env:{},stdio:['pipe','pipe','inherit']});
  const frames=[];
  createInterface({input:client.stdout}).on('line',line=>frames.push(JSON.parse(line)));
  try {
    await until(()=>frames.find(frame=>frame.type==='connected'));
    client.stdin.write(JSON.stringify({id:'native',op:'presence',body:{device_id:'tablet-test',
      name:'tablet',maiim_version:1,maiim_sync:1,studio_catalog:studio?1:undefined,maiim_local:local?1:undefined,sessions:[]}})+'\n');
    const response=await until(()=>frames.find(frame=>frame.type==='response' && frame.id==='native'));
    assert.equal(response.status,200);
    assert.equal(response.body.login_session_id,'tabletlogin');
    if (exercise) await exercise((op,id,body)=>{
      client.stdin.write(JSON.stringify({id,op,body})+'\n');
      return until(()=>frames.find(frame=>frame.type==='response' && frame.id===id));
    },frames);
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
    async request(op,body,expected=200) {
      const id='test'+(++sequence);
      ws.send(JSON.stringify({op,body,id}));
      const frame=await until(()=>frames.find(f=>f.type==='response' && f.id===id),4000);
      assert.equal(frame.status,expected,op+' status '+frame.status);
      return frame.body;
    },
    delivered() {return frames.filter(f=>f.type==='inbox').flatMap(f=>f.messages);}
  };
}

test('peer routes reject old heartbeats, removals, conflicting registrations and expired logins',t=>{
  let time=1000;
  const {handle,close}=require('./maiim-directory').createDirectory(()=>time);
  t.after(close);
  const body={account:'fixture',slot:'mac',previous:null,device:{device_id:'host',device_slot:'mac',
    login_session_id:'login',access_token:'omit'},sessions:[{id:'room',messages:['omit']}]};
  const first=handle('a','bind',body);
  assert.ok(first.generation);
  assert.ok(handle('b','bind',body).stale);
  const previous={...body,previous:first.generation};
  const second=handle('b','bind',previous);
  assert.notEqual(second.generation,first.generation);
  for (const op of ['leave','renew','update']) assert.ok(handle('a',op,previous).stale);
  assert.ok(handle('a','renew',{...body,previous:second.generation}).stale);
  assert.equal(handle('b','view',body).routes[0].node,'b');
  assert.ok(!JSON.stringify(handle('b','catalog',body)).includes('omit'));
  assert.deepEqual(handle('b','view',{account:'other'}).routes,[]);
  time+=45000;
  assert.deepEqual(handle('b','view',body).routes,[]);
  assert.ok(handle('b','renew',{...body,previous:second.generation}).stale);
});

test('directory recovery never extends the registration or admits a removed member',t=>{
  const {createDirectory}=require('./maiim-directory');
  const dir=fs.mkdtempSync(join(tmpdir(),'maiim-routes-'));
  const file=join(dir,'index.db');
  let time=1000;
  const open=()=>createDirectory(()=>time,file,new Set(['a','b']));
  let directory=open();
  t.after(()=>{directory.close();fs.rmSync(dir,{recursive:true,force:true});});
  const body={account:'fixture',slot:'mac',previous:null,device:{device_slot:'mac',device_id:'test',login_session_id:'login'},sessions:[]};
  const {generation}=directory.handle('a','bind',body);
  directory.close();
  time+=44999;
  directory=open();
  assert.equal(directory.handle('a','view',body).routes[0].generation,generation);
  ++time;
  assert.deepEqual(directory.handle('a','view',body).routes,[]);
  assert.ok(directory.handle('a','renew',{...body,previous:generation}).stale);
  directory.handle('a','bind',body);
  directory.close();
  directory=createDirectory(()=>time,file,new Set(['b']));
  assert.deepEqual(directory.handle('b','view',body).routes,[]);
});

test('handoff checks login, installation, session and expiry before binding a delivered marker',t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  let time=1000;
  const handoff=require('./maiim-handoff').createHandoff(db,()=>time);
  const viewer={device:{device_slot:'ios_phone',login_session_id:'watch',device_id:'phone'}};
  const device={device_slot:'mac',login_session_id:'host',device_id:'mac'};
  const prior={node:'b',device,sessions:[{id:'room',session_epoch:'first'}]};
  const fresh=[{id:'room',session_epoch:'second'}];
  const row={sender_slot:'ios_phone',sender_login:'watch',sender_device:'phone',request_id:'test',
    owner_slot:'mac',owner_login:'host',session_id:'room',epoch:'first',envelope_id:12,
    content_hash:'a'.repeat(64),state:'accepted',result:null,created_at:500,reserve_until:1500,
    operation:'prompt',target_id:'',delivered_at:900,result_key:null};
  assert.equal(handoff.remember('fixture',prior,viewer,{...row,payload:'private'}),false);
  assert.equal(handoff.remember('fixture',prior,viewer,row),true);
  assert.equal(handoff.remember('fixture',prior,viewer,{...row,content_hash:'b'.repeat(64)}),false);
  const count=()=>db.prepare('SELECT COUNT(*) FROM maiim_session_receipts').pluck().get();
  handoff.adopt('other',prior,device,fresh);
  handoff.adopt('fixture',prior,{...device,device_id:'other'},fresh);
  handoff.adopt('fixture',prior,{...device,login_session_id:'replaced'},fresh);
  handoff.adopt('fixture',{...prior,sessions:fresh},device,fresh);
  handoff.adopt('fixture',prior,device,[]);
  assert.equal(count(),0);
  handoff.adopt('fixture',prior,device,fresh);
  handoff.adopt('fixture',prior,device,fresh);
  assert.equal(count(),1);
  const commit={input_id:12,request_id:'test',session_id:'room',session_epoch:'first',
    from_slot:'ios_phone',from_login_session_id:'watch'};
  const user={accountId:'fixture',slot:'mac',loginSessionId:'host'};
  const translated=handoff.translate(user,'session.commit',commit);
  assert.equal(translated.body.session_epoch,'second');
  assert.notEqual(translated.body.input_id,12);
  assert.equal(handoff.translate(user,'session.submit',commit),undefined);
  time=1500;
  assert.equal(handoff.translate(user,'session.commit',commit),undefined);
  handoff.cleanup();
  assert.equal(db.prepare('SELECT COUNT(*) FROM maiim_peer_checkout').pluck().get(),0);
});

test('two peer gateways deliver directly on demand, reuse mTLS and keep separate host ledgers',
  {timeout:25000,skip:process.platform==='win32'},async t=>{
  const {createDirectoryServer}=require('./maiim-directory');
  const {createPeerNode}=require('./maiim-peer');
  const {routes}=require('./maiim-cluster');
  const dir=fs.mkdtempSync(join(tmpdir(),'maiim-peer-'));
  const clients=[],nodes=new Map(),stores=new Map();
  const {identities,pins}=certificates(dir,['a','b','index','unknown']);
  const allowed=members(JSON.stringify({a:pins.a,b:pins.b}));
  const index=createDirectoryServer({identity:credentials(identities.index),allowed});
  t.after(async()=>{
    for (const socket of clients) socket.terminate();
    await Promise.all([...nodes.values()].map(node=>node.close()));
    index.close();index.closeAllConnections();
    for (const db of stores.values()) db.close();
    fs.rmSync(dir,{recursive:true,force:true});
  });
  index.listen(0,'127.0.0.1');await once(index,'listening');
  const address='https://127.0.0.1:'+index.address().port;
  const outsider=createClient({address,identity:credentials(identities.unknown)});
  await assert.rejects(outsider.call('view',{account:'fixture'}));
  outsider.close();
  const [first,second]=await ports(2);
  const workers=routes(JSON.stringify({a:'https://127.0.0.1:'+first,b:'https://127.0.0.1:'+second}),allowed);
  const authorize=async headers=>{
    const slot=Object.keys(tokens).find(name=>'Bearer '+tokens[name]===headers.authorization);
    return slot?{accountId:slot==='android_phone'?'other':'fixture',slot,loginSessionId:slot+'login'}:null;
  };
  const connections={a:0,b:0};
  for (const id of ['a','b']) {
    const identity=credentials(identities[id]);
    const db=openSessionSyncStore(join(dir,id+'.db'),{exclusive:true});
    stores.set(id,db);
    const node=createPeerNode({id,db,authorize,identity,allowed,workers,directory:createClient({address,identity})});
    nodes.set(id,node);
    node.internal.on('secureConnection',()=>++connections[id]);
    node.internal.listen(Number(workers.get(id).url.port),'127.0.0.1');
    node.server.listen(0,'127.0.0.1');
    await Promise.all([once(node.internal,'listening'),once(node.server,'listening')]);
  }
  const login=async(id,slot)=>{
    const peer=await client(nodes.get(id).server.address().port,slot,clients);
    await peer.request('presence',{name:slot,device_id:slot+'device',maiim_version:1,maiim_local:1,
      maiim_sync:1,maiim_controls:1,maiim_actions:1,sessions:slot==='mac'?
        [{id:'room',title:'Test',updated_at:1,busy:true,turnId:'turn'}]:[]});
    return peer;
  };
  const phone=await login('a','ios_phone'),mac=await login('b','mac');
  const other=await login('a','android_phone');
  const row=(await phone.request('catalog',{})).sessions[0];
  assert.equal(row.device_slot,'mac');
  const target={to_slot:'mac',to_login_session_id:'maclogin',session_id:'room',session_epoch:row.session_epoch};
  const prompt={...target,text:'example',request_id:'input1'};
  await other.request('session.submit',prompt,409);
  assert.deepEqual(connections,{a:0,b:0});
  assert.equal((await phone.request('session.submit',prompt)).state,'accepted');
  assert.equal((await phone.request('session.submit',prompt)).duplicate,true);
  const input=await until(()=>mac.delivered().find(item=>item.kind==='session.input'));
  assert.deepEqual(connections,{a:1,b:1});
  const commit={session_id:'room',session_epoch:row.session_epoch,from_slot:'ios_phone',
    from_login_session_id:'ios_phonelogin',request_id:'input1',input_id:input.id,
    result:{ok:true,user_message_id:'message1'}};
  await mac.request('session.commit',commit);
  const receipt=await until(()=>phone.delivered().find(item=>item.kind==='session.receipt'));
  assert.equal(receipt.payload.state,'received');
  await phone.request('ack',{ids:[receipt.id]});
  assert.equal((await phone.request('session.query',{...target,request_ids:['input1']})).receipts[0].state,'received');
  await phone.request('room.follow',{session_id:'room',owner_slot:'mac',owner_login:'maclogin',session_epoch:row.session_epoch});
  await mac.request('room.live',{session_id:'room',messages:[{id:'fresh',role:'assistant',
    parts:[{kind:'text',id:'part',text:'new message'}]}]});
  await until(()=>phone.frames.find(frame=>frame.type==='room.live' && frame.body.messages[0]?.id==='fresh'));
  assert.deepEqual(connections,{a:1,b:1});
  assert.equal(mac.delivered().filter(item=>item.kind==='session.input').length,1);
  assert.equal(stores.get('a').prepare('SELECT COUNT(*) FROM maiim_session_receipts').pluck().get(),0);
  assert.equal(stores.get('b').prepare('SELECT COUNT(*) FROM maiim_session_receipts').pluck().get(),1);
  assert.ok(stores.get('b').prepare("SELECT acked_at FROM sync_envelopes WHERE kind='session.receipt'").pluck().get());
  const stop={...target,action:'stop',target_id:'turn',request_id:'stop1'};
  await phone.request('session.control',stop);
  const control=await until(()=>mac.delivered().find(item=>item.kind==='session.control'));
  assert.equal((await phone.request('session.control',stop)).duplicate,true);
  await mac.request('session.commit',{...commit,input_id:control.id,request_id:'stop1',
    result:{ok:true,action:'stop',target_id:'turn'}});
  assert.equal((await phone.request('session.query',{...target,request_ids:['stop1']})).receipts[0].state,'applied');
  assert.equal(mac.delivered().filter(item=>item.kind==='session.control').length,1);
  const lookup={to_slot:'mac',to_login_session_id:'maclogin',session_id:'room',invoke_epoch:row.invoke_epoch,
    request_id:'view1'};
  await phone.request('session.invoke',{...lookup,operation:{action:'get_session'}});
  const invocation=await until(()=>mac.delivered().find(item=>item.kind==='session.invoke'));
  await mac.request('session.resolve',{request_id:'view1',input_id:invocation.id,invoke_epoch:row.invoke_epoch,
    result:{ok:true,text:'private'}});
  const result=await until(()=>phone.delivered().find(item=>item.kind==='session.result'));
  assert.equal(result.payload.result.text,'private');
  const witnesses=stores.get('a').prepare('SELECT witness FROM maiim_peer_checkout').pluck().all();
  assert.equal(witnesses.length,3);
  assert.ok(!witnesses.some(entry=>entry.includes('private') || entry.includes('example')));
  assert.equal((await phone.request('session.lookup',lookup)).result.text,'private');
  await phone.request('ack',{ids:[result.id]});
  assert.equal((await phone.request('session.lookup',lookup)).result,undefined);
  const offline={...prompt,request_id:'offline'};
  await phone.request('session.submit',offline);
  const pending=await until(()=>mac.delivered().find(item=>item.payload.request_id==='offline'));
  clients[0].terminate();
  await until(async()=>!(await mac.request('catalog',{})).devices.some(device=>device.device_slot==='ios_phone'));
  assert.equal((await mac.request('session.commit',{...commit,request_id:'offline',input_id:pending.id})).state,'received');
  const reconnected=await login('a','ios_phone');
  assert.equal((await reconnected.request('session.query',{...target,request_ids:['offline']})).receipts[0].state,'received');
  // Leave the A -> B admission path up, break only B -> A witness traffic.
  const ingress=nodes.get('a').internal;
  const shutdown=once(ingress,'close');
  ingress.close();ingress.closeAllConnections();await shutdown;
  const uncertain={...prompt,request_id:'unconfirmed'};
  await reconnected.request('session.submit',uncertain);
  await until(async()=>{
    const status=await reconnected.request('session.query',{...target,request_ids:['unconfirmed']});
    return status.receipts[0].state==='unknown';
  });
  const retry=await reconnected.request('session.submit',uncertain);
  assert.equal(retry.duplicate,true);
  assert.equal(retry.state,'unknown');
  assert.ok(!mac.delivered().some(row=>row.payload.request_id==='unconfirmed'));
  const replacement=await login('b','ios_phone');
  await reconnected.request('session.submit',{...prompt,request_id:'stale'},409);
  await nodes.get('a').close();nodes.delete('a');
  assert.equal((await replacement.request('session.submit',prompt)).duplicate,true);
  await replacement.request('session.submit',{...prompt,request_id:'local'});
  await until(()=>mac.delivered().some(item=>item.payload.request_id==='local'));
  assert.deepEqual(connections,{a:1,b:1});
});

test('peer process restart retains checked-out controls; surviving peer admits local traffic',
  {timeout:25000,skip:process.platform==='win32'},async t=>{
  const dir=fs.mkdtempSync(join(tmpdir(),'maiim-peer-process-'));
  const {identities,pins}=certificates(dir,['a','b','index']);
  const membersConfig=JSON.stringify({a:pins.a,b:pins.b});
  const [indexPort,first,second,frontA,frontB,tcpPort,quicPort,standbyPort]=await ports(8);
  const internal={a:first,b:second},external={a:frontA,b:frontB};
  const workers=JSON.stringify({a:'https://127.0.0.1:'+first,b:'https://127.0.0.1:'+second});
  const children=new Map(),clients=[];
  const filename=join(dir,'directory.db');
  const seed=require('./maiim-directory').createDirectory(Date.now,filename);
  const directoryId=seed.id;
  seed.close();
  const openDirectory=port=>require('./maiim-directory').startDirectory({...identities.index,MAIIM_PEER_PREVIEW:'1',
    MAIIM_DIRECTORY_DB:filename,MAIIM_DIRECTORY_ID:directoryId,MAIIM_DIRECTORY_PORT:port,MAIIM_MEMBERS:membersConfig});
  let directory=openDirectory(indexPort);
  const authHandler=(req,res)=>{
    const slot=Object.keys(tokens).find(key=>'Bearer '+tokens[key]===req.headers.authorization);
    if (!slot || req.url!=='/v1/auth/me') {res.writeHead(401);return res.end();}
    res.end(JSON.stringify({user:{id:'fixture'},device_slot:slot,login_session_id:slot+'login'}));
  };
  const auth=http.createServer(authHandler),backup=http.createServer(authHandler);
  const stop=async id=>{
    const child=children.get(id);
    if (child && child.exitCode===null && !child.signalCode) {
      const exited=once(child,'exit');child.kill('SIGKILL');await exited;
    }
  };
  t.after(async()=>{
    for (const socket of clients) socket.terminate();
    await Promise.all([...children.keys()].map(stop));
    for (const server of [directory,auth,backup]) {server.close();server.closeAllConnections();}
    fs.rmSync(dir,{recursive:true,force:true});
  });
  auth.listen(0,'127.0.0.1');
  backup.listen(0,'127.0.0.1');
  await Promise.all([directory,auth,backup].map(server=>once(server,'listening')));
  const origins=JSON.stringify([auth,backup].map(server=>'http://127.0.0.1:'+server.address().port));
  async function boot(id) {
    const child=spawn(process.execPath,[join(__dirname,'session-sync-server.js')],{
      env:{...identities[id],TMPDIR:dir,MAIIM_NODE_ID:id,MAIIM_PEER_PREVIEW:'1',MAIIM_MEMBERS:membersConfig,
        ...(id==='a'?{MAIIM_TCP_PORT:String(tcpPort),MAIIM_TCP_CERT:identities.a.MAIIM_CLUSTER_CERT,
          MAIIM_TCP_KEY:identities.a.MAIIM_CLUSTER_KEY}:{}),
        ...(id==='a' && nativeDirectory?{MAIIM_QUIC_PORT:String(quicPort),
          MAIIM_QUIC_EXECUTABLE:join(nativeDirectory,'maiim-quic-gateway'),
          MAIIM_QUIC_CERT:identities.a.MAIIM_CLUSTER_CERT,MAIIM_QUIC_KEY:identities.a.MAIIM_CLUSTER_KEY}:{}),
        MAIIM_WORKERS:workers,MAIIM_PEER_DB:join(dir,id+'.db'),MAIIM_WORKER_PORT:String(internal[id]),
        MAIIM_DIRECTORY_ID:directoryId,MAIIM_DIRECTORY_URLS:JSON.stringify(
          [indexPort,standbyPort].map(port=>'https://127.0.0.1:'+port)),
        MAICHAT_SESSION_SYNC_PORT:String(external[id]),MAIIM_AUTH_ORIGINS:origins},stdio:['ignore','ignore','inherit']});
    children.set(id,child);
    await until(async()=>{
      if (child.exitCode!==null) throw Error('Peer startup failed');
      try {return (await fetch('http://127.0.0.1:'+external[id]+'/health',{headers:{connection:'close'}})).ok;}
      catch {return false;}
    });
  }
  const login=async(id,slot)=>{
    const peer=await client(external[id],slot,clients);
    await peer.request('presence',{device_id:slot+'device',name:slot,maiim_version:1,maiim_controls:1,maiim_actions:1,
      maiim_sync:1,maiim_local:1,sessions:[{id:slot,title:'Test',updated_at:1,busy:true,turnId:'turn'}]});
    return peer;
  };
  await Promise.all([boot('a'),boot('b')]);
  await directPresence(tcpPort,credentials(identities.a).ca,true);
  let phone=await login('a','ios_phone');
  const mac=await login('b','mac');
  const target=async slot=>({to_slot:slot,to_login_session_id:slot+'login',session_id:slot,
    session_epoch:(await phone.request('catalog',{})).sessions.find(row=>row.device_slot===slot).session_epoch});
  const original=await target('mac');
  // Crash the viewer gateway, keep the owner publishing, then move the
  // installation twice. Neither a partial turn nor an obsolete ACK can win.
  const follow={owner_slot:'mac',owner_login:'maclogin',session_id:'mac',
    session_epoch:original.session_epoch,mailbox:1};
  const publish=(text,active=false)=>mac.request('room.live',{session_id:'mac',
    messages:[{id:'reply',role:'assistant',active,parts:[{kind:'text',id:'part',text}]}]});
  assert.equal((await phone.request('room.follow',follow)).mail,undefined);
  await stop('a');
  await publish('partial',true);
  await publish('complete');
  const viewer=await login('b','ios_phone');
  const mail=(await viewer.request('room.follow',follow)).mail;
  assert.deepEqual(mail.messages.map(row=>row.parts[0].text),['complete']);
  await publish('edited');
  await boot('a');
  phone=await login('a','ios_phone');
  await phone.request('room.follow',{...follow,received:mail.receipts});
  const updated=(await phone.request('room.follow',follow)).mail;
  assert.deepEqual(updated.messages.map(row=>row.parts[0].text),['edited']);
  await phone.request('room.follow',{...follow,received:updated.receipts});
  assert.equal((await phone.request('room.follow',follow)).mail,undefined);
  if (nativeDirectory) await quicPresence(dir,quicPort,true,async(request,frames)=>{
    const sent=await request('session.submit','send',{...original,request_id:'quic',text:'test'});
    assert.equal(sent.status,200);
    const incoming=await until(()=>mac.delivered().find(row=>row.payload.request_id==='quic'));
    await mac.request('session.commit',{request_id:'quic',input_id:incoming.id,session_id:'mac',
      session_epoch:original.session_epoch,from_slot:'tablet',from_login_session_id:'tabletlogin',
      result:{ok:true,user_message_id:'native'}});
    await until(()=>frames.some(frame=>frame.type==='inbox' && frame.messages.some(row=>
      row.payload.request_id==='quic' && row.payload.result?.user_message_id==='native')));
    const receipt=await request('session.query','read',{...original,request_ids:['quic']});
    assert.equal(receipt.body.receipts[0].state,'received');
  });
  const stopRequest={...original,request_id:'stop1',action:'stop',target_id:'turn'};
  await phone.request('session.control',stopRequest);
  const item=await until(()=>mac.delivered().find(row=>row.kind==='session.control'));
  await stop('b');
  await phone.request('session.control',stopRequest,503);
  const tablet=await login('a','tablet');
  await phone.request('session.submit',{...await target('tablet'),request_id:'local',text:'hello'});
  await until(()=>tablet.delivered().find(row=>row.kind==='session.input'));
  await boot('b');
  const restored=await login('b','mac');
  assert.deepEqual(await target('mac'),original);
  assert.equal((await phone.request('session.control',stopRequest)).duplicate,true);
  const commit={request_id:'stop1',input_id:item.id,session_id:'mac',session_epoch:original.session_epoch,
    from_slot:'ios_phone',from_login_session_id:'ios_phonelogin',result:{ok:true,action:'stop',target_id:'turn'}};
  assert.equal((await restored.request('session.commit',commit)).state,'applied');
  assert.equal((await phone.request('session.query',{...original,request_ids:['stop1']})).receipts[0].state,'applied');
  assert.ok(!restored.delivered().some(row=>row.kind==='session.control'));
  await login('a','mac');
  const moved=await target('mac');
  assert.notEqual(moved.session_epoch,original.session_epoch);
  await phone.request('session.control',stopRequest,409);
  await login('b','mac');
  const returned=await target('mac');
  assert.notEqual(returned.session_epoch,original.session_epoch,'returning must not revive the old grant');
  await phone.request('session.control',{...stopRequest,request_id:'old-epoch'},409);
  const live=await login('b','mac');
  const transfer={...returned,request_id:'interrupted',action:'stop',target_id:'turn'};
  const invokeEpoch=(await phone.request('catalog',{})).sessions.find(row=>row.device_slot==='mac').invoke_epoch;
  const lookup={to_slot:'mac',to_login_session_id:'maclogin',session_id:'mac',invoke_epoch:invokeEpoch,request_id:'read'};
  await phone.request('session.invoke',{...lookup,operation:{action:'get_session'}});
  const operation=await until(()=>live.delivered().find(row=>row.kind==='session.invoke'));
  await phone.request('session.submit',{...returned,request_id:'durable',text:'must not appear in the witness'});
  const pending=await until(()=>live.delivered().find(row=>row.payload.request_id==='durable'));
  await live.request('session.commit',{...commit,session_epoch:returned.session_epoch,request_id:'durable',
    input_id:pending.id,result:{ok:true,user_message_id:'msg'}});
  await until(()=>phone.delivered().find(row=>row.payload.request_id==='durable'));
  await phone.request('session.control',transfer);
  const taken=await until(()=>live.delivered().find(row=>row.payload.request_id==='interrupted'));
  // Ensure that the old wire id belongs to an unrelated live input on A.
  const local=await target('tablet');
  const occupied=await Promise.all(Array.from({length:12},(_,index)=>phone.request('session.submit',
    {...local,request_id:'occupy'+index,text:'local'})));
  assert.ok(occupied.some(row=>row.id===taken.id));
  await stop('b');
  await stop('a');
  const closed=once(directory,'close');
  directory.close();directory.closeAllConnections();await closed;
  // The old writer is fenced before reopening the same durable directory.
  // Leave both original endpoints down while checking out outstanding work.
  const authClosed=once(auth,'close');
  auth.close();auth.closeAllConnections();await authClosed;
  directory=openDirectory(standbyPort);await once(directory,'listening');
  await boot('a');
  phone=await login('a','ios_phone');
  const migrated=await login('a','mac');
  const late={...commit,request_id:'interrupted',input_id:taken.id,session_epoch:returned.session_epoch};
  await migrated.request('session.commit',{...late,input_id:taken.id+1},409);
  await migrated.request('session.commit',{...late,from_login_session_id:'wrong'},409);
  assert.equal((await migrated.request('session.commit',late)).state,'applied');
  assert.equal((await migrated.request('session.commit',late)).duplicate,true);
  const recovered=await phone.request('session.query',{...returned,request_ids:['interrupted','durable','absent']});
  assert.equal(recovered.receipts[0].state,'applied');
  assert.equal(recovered.receipts[1].result.user_message_id,'msg');
  assert.equal(recovered.receipts[2].state,'unknown');
  const answer={input_id:operation.id,request_id:'read',invoke_epoch:invokeEpoch,result:{ok:true,text:'short-lived'}};
  assert.equal((await migrated.request('session.resolve',answer)).state,'applied');
  assert.equal((await migrated.request('session.resolve',answer)).duplicate,true);
  const saved=await phone.request('session.lookup',lookup);
  assert.equal(saved.id,operation.id);
  assert.equal(saved.result.text,'short-lived');
  const notice=await until(()=>phone.delivered().find(row=>row.kind==='session.result'));
  assert.equal(notice.payload.invoke_epoch,invokeEpoch);
  await phone.request('ack',{ids:[notice.id]});
  assert.equal((await phone.request('session.lookup',lookup)).result,undefined);
  await phone.request('session.control',transfer,409);
  await phone.request('session.control',{...transfer,...await target('mac'),request_id:'second-stop'},409);
  assert.ok(!migrated.delivered().some(row=>['session.input','session.invoke','session.control','peer.checkout'].includes(row.kind)));
  await stop('a');
  const disk=new (require('better-sqlite3'))(join(dir,'a.db'),{readonly:true});
  try {
    const collision=disk.prepare('SELECT to_slot,acked_at FROM sync_envelopes WHERE id=?').get(taken.id);
    assert.deepEqual(collision,{to_slot:'tablet',acked_at:null});
  } finally {disk.close();}
});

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

// No listener on the client's TCP port. This exercises native UDP framing,
// including the independent catalog and updates after the owner disconnected.
if (nativeDirectory) test('native QUIC delivers offline creator, connector and Studio catalogs',async t=>{
  const dir=fs.mkdtempSync(join(tmpdir(),'studio-quic-'));
  const {identities:{fixture}}=certificates(dir,['fixture']);
  const [port]=await ports(1);
  const path=join(dir,'catalog.sqlite');
  const self={accountId:'owner',slot:'mac',loginSessionId:'maclogin'};
  const principal={accountId:'owner',slot:'tablet',loginSessionId:'tabletlogin'};
  const authorize=async h=>h.authorization==='mac'?self:principal;
  const studio={authorize:async()=>({account:'owner',device:'studio',sender:'worker',human:'human',
    receiver:'studio:grant',grant_id:'grant',expires:Date.now()+3600000,
    devices:[{device_id:'studio',device_name:'Mac',platform:'mac',transport:'maiim',grant_id:'grant',
      im_user_id:'worker',expires:Date.now()+3600000}]})};
  const open=db=>require('./session-sync-service').createSessionSyncService({db,authorize,studio});
  let db=openSessionSyncStore(path),service=open(db),seq=0;
  const post=(op,body)=>service.handle({method:'POST',path:'/v1/auth/studio/maiim/'+op,body,headers:{}});
  async function publish(title) {
    const send=(kind,session,replyTo,text)=>post('send',{frame:{id:'e'+(++seq),ns:'maistudio.session',v:1,kind,
      from:{device:'studio',session},to:{device:'owner',session:'inbox'},replyTo,text}});
    await send('changed','catalog',undefined,'changed');
    const list=(await post('poll',{})).body.messages.at(-1);
    const request=list.frame.id;
    await post('ack',{ids:[list.id]});
    await send('session','room',request,title);
    await send('end','catalog',request,'end');
  }
  const rows=['creator','hcx_connector'].map(id=>({id,title:id,updated_at:1}));
  assert.equal((await service.handle({method:'POST',path:'/v1/session-sync/presence',headers:{authorization:'mac'},
    body:{device_id:'computer',name:'Mac',sessions:rows,maiim_version:1,maiim_actions:1}})).statusCode,200);
  await publish('before');
  db.close();db=openSessionSyncStore(path);service=open(db);
  const server=require('./session-sync-server').createServer(service,authorize,{quic:{
    port,executable:join(nativeDirectory,'maiim-quic-gateway'),certificate:fixture.MAIIM_CLUSTER_CERT,key:fixture.MAIIM_CLUSTER_KEY}});
  t.after(async()=>{await new Promise(resolve=>server.close(resolve));await server.drainSessions();db.close();fs.rmSync(dir,{recursive:true,force:true});});
  server.listen(0,'127.0.0.1');await once(server,'listening');await server.quicReady;
  await quicPresence(dir,port,true,async(_request,frames)=>{
    const catalog=await until(()=>frames.find(x=>x.type==='catalog' && x.sessions.length===2));
    assert.deepEqual(catalog.sessions.map(x=>x.id).sort(),['creator','hcx_connector']);
    assert.ok(catalog.sessions.every(x=>!x.online));
    const first=await until(()=>frames.find(x=>x.type==='studio.catalog'));
    assert.equal(first.entry.titles.room,'before');
    await publish('after');
    await until(()=>frames.find(x=>x.type==='studio.catalog' && x.entry.titles.room==='after'));
  },true);
});
