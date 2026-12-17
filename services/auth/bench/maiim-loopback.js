'use strict';

// Only loopback sockets, a fresh DB, synthetic principals and temporary TLS
// identities. There is intentionally no flag for targeting a remote host.
const fs = require('node:fs');
const https = require('node:https');
const {tmpdir} = require('node:os');
const {join} = require('node:path');
const {execFileSync} = require('node:child_process');
const {once} = require('node:events');
const assert = require('node:assert/strict');
const {WebSocket} = require('ws');
const Database = require('better-sqlite3');
const {createSessionSyncService} = require('../session-sync-service');
const {openSessionSyncStore} = require('../session-sync-store');
const {attachWebSocket} = require('../session-sync-server');
const {createEdge} = require('../maiim-edge');
const {pack} = require('../maiim-wire');

const samples = Number(process.argv[2] || 10000);
assert.ok(Number.isInteger(samples) && samples>=1 && samples<=100000);
const dir = fs.mkdtempSync(join(tmpdir(),'maiim-loop-'));
const db = openSessionSyncStore(join(dir,'projection'));
const agent = new Database(join(dir,'accepted'));
agent.exec('PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; CREATE TABLE input (id TEXT PRIMARY KEY)');
const commit = agent.prepare('INSERT INTO input VALUES(?)');
const auth = async headers=>{
  const parts=/^Bearer (mac|ios_phone)_(\d+)$/.exec(headers.authorization || '');
  if (parts) return {accountId:parts[2],slot:parts[1],loginSessionId:parts[1]+'login'};
};
async function listen(server) {
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  return 'wss://127.0.0.1:'+server.address().port+'/v1/session-sync/ws';
}
async function client(url,tls,slot,account) {
  const ws = new WebSocket(url,{...tls,headers:{Authorization:'Bearer '+slot+'_'+account}});
  const pending = new Map();
  let serial=0;
  ws.on('message',(bytes,binary)=>{
    const frame = JSON.parse(binary?bytes.subarray(8):bytes);
    if (frame.type==='response') {
      assert.equal(frame.status,200);
      pending.get(frame.id)(frame.body);
      pending.delete(frame.id);
    } else if (frame.type==='inbox') {
      for (const row of frame.messages) ws.emit('delivery',row);
    } else if (frame.type==='catalog') ws.emit('directory',frame.sessions);
  });
  await once(ws,'open');
  ws.request=(op,body,opcode)=>new Promise(resolve=>{
    const id=String(++serial);
    pending.set(id,resolve);
    const raw=JSON.stringify({id,op,body});
    ws.send(opcode?pack(1,opcode,Buffer.from(raw)):raw);
  });
  return ws;
}
function summarize(numbers) {
  numbers.sort((a,b)=>a-b);
  const at=p=>Number(numbers[Math.ceil(p*numbers.length)-1].toFixed(2));
  return {p50:at(.5),p95:at(.95),p99:at(.99),max:at(1)};
}
async function run(primary,via,identity,route) {
  const total=[],accept=[],owner=[],out=[],blocks=[];
  let sequence=0;
  const batch=async account=>{
    const n=Math.min(samples-sequence,100);
    if (!n) return;
    sequence+=n;
    const mac=await client(primary,identity,'mac',account);
    const phone=await client(via,route==='edge'?{ca:identity.ca}:identity,'ios_phone',account);
    const presence={name:'test',device_id:'fixture',maiim_version:1,maiim_sync:1,maiim_wire:1};
    await mac.request('presence',{...presence,sessions:[{id:'room',updated_at:1,title:'session'}]});
    const directory=once(phone,'directory');
    await phone.request('presence',{...presence,sessions:[]});
    const [[room]]=await directory;
    const target={session_id:'room',session_epoch:room.session_epoch,to_slot:'mac',to_login_session_id:'maclogin'};
    for(let i=0;i<n;++i) {
      const request_id=route+'_'+account+'_'+i;
      const input=once(mac,'delivery'),receipt=once(phone,'delivery');
      const start=performance.now();
      await phone.request('session.submit',{...target,request_id,text:'x'.repeat(256)},1);
      const accepted=performance.now();
      const [item]=await input;
      assert.equal(item.payload.request_id,request_id);
      commit.run(request_id);
      const stored=performance.now();
      const confirmed=mac.request('session.commit',{request_id,session_id:'room',session_epoch:room.session_epoch,
        from_slot:'ios_phone',from_login_session_id:'ios_phonelogin',input_id:item.id,
        result:{ok:true,user_message_id:'msg_'+request_id}},2);
      const [reply]=await receipt;
      const end=performance.now();
      assert.equal(reply.payload.result.user_message_id,'msg_'+request_id);
      accept.push(accepted-start);owner.push(stored-accepted);out.push(end-stored);total.push(end-start);
      await Promise.all([confirmed,phone.request('ack',{ids:[reply.id]})]);
    }
    for(const ws of [phone,mac]) {ws.close();await once(ws,'close');}
  };
  const start=performance.now();
  let account=route==='direct'?100000:200000;
  while (sequence<samples) {
    const block=[];
    for(let i=0;i<5 && sequence<samples;++i) block.push(batch(++account));
    await Promise.all(block);
    blocks.push(sequence);
  }
  console.log(JSON.stringify({route,samples,groups:blocks.length,elapsed_s:(performance.now()-start)/1000,
    confirmedWithin3s:total.filter(n=>n<=3000).length,submit_ms:summarize(accept),
    owner_ms:summarize(owner),return_ms:summarize(out),total_ms:summarize(total)}));
}

async function main() {
  const certPath=join(dir,'cert.pem'), keyPath=join(dir,'key.pem');
  execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost',
    '-addext','subjectAltName=IP:127.0.0.1','-out',certPath,'-keyout',keyPath],{stdio:'ignore'});
  const cert=fs.readFileSync(certPath), key=fs.readFileSync(keyPath);
  const identity={ca:cert,cert,key};
  const service=createSessionSyncService({db,authorize:auth});
  const writer=attachWebSocket(https.createServer({...identity,requestCert:true,rejectUnauthorized:true}),service,auth);
  const primary=await listen(writer);
  const edge=createEdge({primary,...identity,listenerTLS:{cert,key}});
  const via=await listen(edge);
  try {
    await run(primary,primary,identity,'direct');
    await run(primary,via,identity,'edge');
    assert.equal(agent.prepare('SELECT COUNT(*) FROM input').pluck().get(),samples*2);
  } finally {
    edge.drain();
    await writer.drainSessions();
    await Promise.all([writer,edge].map(server=>new Promise(resolve=>server.close(resolve))));
  }
}
main().finally(()=>{
  agent.close();db.close();fs.rmSync(dir,{recursive:true,force:true});
}).catch(error=>{console.error(error.message);process.exitCode=1;});
