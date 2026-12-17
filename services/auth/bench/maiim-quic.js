'use strict';

// Build the local-only OpenSSL 3.6 probe into a disposable directory. The
// product keeps its existing TLS version. No socket here accepts remote input.
const fs = require('node:fs');
const {join} = require('node:path');
const {tmpdir} = require('node:os');
const {spawn,execFileSync} = require('node:child_process');
const {createInterface} = require('node:readline');
const {once} = require('node:events');
const assert = require('node:assert/strict');
const {createSessionSyncService} = require('../session-sync-service');
const {openSessionSyncStore} = require('../session-sync-store');
const Database = require('better-sqlite3');

async function run(dir,loss,count) {
  const db=openSessionSyncStore(join(dir,'room-'+loss));
  const agent=new Database(join(dir,'owner-'+loss));
  agent.exec('PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; CREATE TABLE messages(id TEXT PRIMARY KEY)');
  const save=agent.prepare('INSERT INTO messages VALUES(?)');
  const sync=createSessionSyncService({db,authorize:async ({slot})=>({slot,accountId:'test',loginSessionId:slot})});
  const call=(slot,op,body={})=>sync.handle({path:'/v1/session-sync/'+op,
    method:['poll','sessions'].includes(op)?'GET':'POST',body,headers:{slot}});
  for (const slot of ['mac','ios_phone']) await call(slot,'presence',{device_id:slot,name:slot,maiim_version:1,
    sessions:slot==='mac'?[{id:'room',title:'fixture',updated_at:1}]:[]});
  const [room]=(await call('ios_phone','sessions')).body.sessions;
  const child=spawn(join(dir,'probe'),[join(dir,'cert.pem'),join(dir,'key.pem'),String(loss)],
    {stdio:['pipe','pipe','inherit']});
  const done=once(child,'exit');
  const lines=createInterface({input:child.stdout})[Symbol.asyncIterator]();
  const relay=async frame=>{
    child.stdin.write(JSON.stringify(frame)+'\n');
    const line=await lines.next();
    assert.equal(line.done,false);
    return JSON.parse(line.value);
  };
  const times=[];
  let renewed=performance.now();
  try {
    for (let i=0;i<count;i++) {
      // Slow packet-loss runs can outlive the 45-second device lease.
      // Renew just like a connected native client, outside the timed operation.
      if (performance.now()-renewed>=15000) {
        for (const slot of ['ios_phone','mac'])
          assert.equal((await call(slot,'heartbeat',{device_id:slot})).statusCode,200);
        renewed=performance.now();
      }
      const request_id='req_'+i;
      const start=performance.now();
      const input=await relay({op:'session.submit',id:request_id,body:{request_id,
        session_id:'room',session_epoch:room.session_epoch,to_slot:'mac',to_login_session_id:'mac',
        text:'x'.repeat(256)}});
      const status=await call('ios_phone',input.op,input.body);
      assert.equal(status.body.state,'accepted',status.body.error);
      const [item]=(await call('mac','poll')).body.messages;
      save.run(item.payload.request_id);
      await call('mac','session.commit',{input_id:item.id,from_slot:item.from_slot,
        from_login_session_id:item.from_login_session_id,request_id,session_epoch:item.session_epoch,
        session_id:item.session_id,result:{ok:true,user_message_id:'msg_'+i}});
      const [notice]=(await call('ios_phone','poll')).body.messages;
      const result=await relay(notice);
      if (i>0) times.push(performance.now()-start);
      assert.equal(result.payload.request_id,request_id);
      assert.equal(result.payload.result.user_message_id,'msg_'+i);
      await call('ios_phone','ack',{ids:[notice.id]});
    }
    times.sort((a,b)=>a-b);
    console.log(JSON.stringify({loss,samples:times.length,within3s:times.filter(n=>n<=3000).length,
      p95_ms:times[Math.ceil(.95*times.length)-1],p99_ms:times[Math.ceil(.99*times.length)-1]}));
  } catch (err) {
    console.error('Incomplete sample group',loss,times.length,err.message);
    throw err;
  } finally {
    child.stdin.end();
    const [code]=await done;
    db.close();agent.close();
    assert.equal(code,0);
  }
}
(async()=>{
  const dir=fs.mkdtempSync(join(tmpdir(),'maiim-quic-'));
  try {
    const ssl=process.env.OPENSSL_PREFIX || '/opt/homebrew/opt/openssl@3';
    execFileSync('clang++',['-std=c++17','-I'+join(ssl,'include'),'-L'+join(ssl,'lib'),'-lssl','-lcrypto',
      join(__dirname,'maiim-quic.cpp'),'-o',join(dir,'probe')]);
    execFileSync(join(ssl,'bin','openssl'),['req','-x509','-newkey','rsa:2048','-nodes','-days','1',
      '-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost','-out',join(dir,'cert.pem'),
      '-keyout',join(dir,'key.pem')],{stdio:'ignore'});
    await run(dir,0,10001);
    await run(dir,10,10001);
  } finally { fs.rmSync(dir,{recursive:true,force:true}); }
})().catch(error=>{console.error(error.message);process.exitCode=1;});
