'use strict';

// Local-only concurrent transport test. Each pair has a separate test account.
// Measure time to a verified owner receipt, not just queue admission.
const assert=require('node:assert/strict');
const {once}=require('node:events');
const {spawn,execFileSync}=require('node:child_process');
const https=require('node:https');
const fs=require('node:fs');
const {join,resolve}=require('node:path');
const {tmpdir}=require('node:os');
const {createInterface}=require('node:readline');
const {openSessionSyncStore}=require('../session-sync-store');
const {createSessionSyncService}=require('../session-sync-service');
const {attachWebSocket}=require('../session-sync-server');

async function run() {
  const [clientPath,gatewayPath,count='12',rounds='100']=process.argv.slice(2);
  const pairs=Number(count),samples=Number(rounds);
  assert.ok(Number.isInteger(pairs) && pairs>0 && pairs<=64);
  assert.ok(Number.isInteger(samples) && samples>0 && samples<=120);
  const directory=fs.mkdtempSync(join(tmpdir(),'maiim-load-'));
  const db=openSessionSyncStore(join(directory,'test.db'));
  const children=new Set();
  const server=https.createServer();
  const certificate=join(directory,'cert.pem'),key=join(directory,'test.key');
  const authorize=async headers=>{
    const match=/^Bearer (ios_phone|mac)_([0-9]+)$/.exec(headers.authorization);
    return match && {accountId:match[2],slot:match[1],loginSessionId:match[1]+'login'};
  };
  let upgrades=0,serial=0;
  function start(port,tcp,name) {
    const proc=spawn(resolve(clientPath),[String(port),certificate,name,join(directory,name+'.db'),String(tcp)],
      {stdio:['pipe','pipe','inherit']});
    children.add(proc);
    const frames=[],pending=[];
    proc.on('exit',()=>{
      children.delete(proc);
      for (const item of pending) item.reject(Error('Unexpected client exit'));
    });
    createInterface({input:proc.stdout}).on('line',line=>{
      const frame=JSON.parse(line);
      if (frame.type==='catalog' && name.startsWith('mac')) return;
      const index=pending.findIndex(p=>p.match(frame));
      if (index<0) frames.push(frame);
      else pending.splice(index,1)[0].done(frame);
    });
    function next(type,filter=()=>true) {
      const match=f=>f.type===type && filter(f);
      const i=frames.findIndex(match);
      if (i>=0) return Promise.resolve(frames.splice(i,1)[0]);
      return new Promise((done,reject)=>{
        const timer=setTimeout(()=>reject(Error('Timeout '+type)),15000);
        timer.unref();
        pending.push({match,reject,done:value=>{ clearTimeout(timer);done(value); }});
      });
    }
    async function request(op,body) {
      const id='r'+(++serial);
      proc.stdin.write(JSON.stringify({op,body,id})+'\n');
      const response=await next('response',x=>x.id===id);
      assert.equal(response.status,200,op);
      return response.body;
    }
    return {next,request,close:()=>proc.stdin.end()};
  }
  try {
    execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost',
      '-addext','subjectAltName=DNS:localhost','-keyout',key,'-out',certificate],{stdio:'ignore'});
    server.setSecureContext({key:fs.readFileSync(key),cert:fs.readFileSync(certificate)});
    server.on('upgrade',request=>{ ++upgrades; request.url=request.url.replace(/^\/api\//,'/'); });
    const probe=require('node:dgram').createSocket('udp4');
    probe.bind(0,'127.0.0.1');
    await once(probe,'listening');
    const port=probe.address().port;
    probe.close();
    attachWebSocket(server,createSessionSyncService({db,authorize}),authorize,{
      quic:{executable:resolve(gatewayPath),certificate,key,port},tcp:{certificate,key,port:0}});
    server.listen(0,'127.0.0.1');
    const [,,tcp]=await Promise.all([once(server,'listening'),server.quicReady,server.tcpReady]);
    for (const [route,address,tcpPort,base] of [
      ['quic',port,0,1000],['tls',server.address().port,tcp,2000],['wss',server.address().port,0,3000]
    ]) {
      const times=[];
      const sessions=await Promise.all(Array.from({length:pairs},async (_,index)=>{
        const account=base+index;
        const owner=start(address,tcpPort,'mac_'+account);
        const viewer=start(address,tcpPort,'ios_phone_'+account);
        await Promise.all([owner.next('connected'),viewer.next('connected')]);
        const common={name:'load',device_id:'test'+account,maiim_version:1,maiim_controls:1,maiim_actions:1};
        await owner.request('presence',{...common,sessions:[{id:'room',title:'test',updated_at:1}]});
        await viewer.request('presence',{...common,sessions:[]});
        const room=(await viewer.next('catalog',x=>x.sessions.length)).sessions[0];
        assert.ok(room.session_epoch);
        return {owner,viewer,account,epoch:room.session_epoch};
      }));
      assert.equal(upgrades,route==='wss'?pairs*2:0);
      const started=performance.now();
      await Promise.all(sessions.map(async ({owner,viewer,account,epoch})=>{
        for (let n=0;n<samples;++n) {
          const request_id='q'+account+'_'+n;
          const mark=performance.now();
          const admitted=await viewer.request('session.submit',{request_id,session_id:'room',
            session_epoch:epoch,to_slot:'mac',to_login_session_id:'maclogin',text:'x'.repeat(256)});
          assert.equal(admitted.state,'accepted');
          const [input]=(await owner.next('inbox')).messages;
          assert.equal(input.payload.request_id,request_id);
          const message='msg_'+request_id;
          await owner.request('session.commit',{request_id,input_id:input.id,session_id:'room',session_epoch:epoch,
            from_slot:'ios_phone',from_login_session_id:'ios_phonelogin',result:{ok:true,user_message_id:message}});
          const [receipt]=(await viewer.next('inbox')).messages;
          assert.equal(receipt.payload.result.user_message_id,message);
          times.push(performance.now()-mark);
          await viewer.request('ack',{ids:[receipt.id]});
        }
        owner.close(); viewer.close();
      }));
      const elapsed=performance.now()-started;
      times.sort((a,b)=>a-b);
      const q=p=>+times[Math.ceil(times.length*p)-1].toFixed(1);
      console.log(JSON.stringify({route,connections:pairs*2,confirmed:times.length,
        perSecond:Math.round(1000*times.length/elapsed),p50:q(.5),p95:q(.95),p99:q(.99),max:q(1)}));
    }
    assert.equal(db.prepare("SELECT count(*) n FROM maiim_session_receipts WHERE state='received'").get().n,pairs*samples*3);
  } finally {
    for (const child of children) child.kill();
    if (server.listening) server.close();
    await server.drainSessions?.();
    db.close();
    fs.rmSync(directory,{recursive:true,force:true});
  }
}
run().catch(error=>{console.error(error.message);process.exitCode=1;});
