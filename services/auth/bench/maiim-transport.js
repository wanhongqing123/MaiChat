'use strict';

// Product client + product ingress. The proxy only forwards local packets.
// Every run owns its test identities, credentials and in-memory Session DB.
const fs=require('node:fs'), https=require('node:https'), dgram=require('node:dgram');
const {join,resolve}=require('node:path');
const {once}=require('node:events');
const {execFileSync,spawn}=require('node:child_process');
const {createInterface}=require('node:readline');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('../session-sync-store');
const {createSessionSyncService}=require('../session-sync-service');
const {attachWebSocket}=require('../session-sync-server');

async function run() {
  const profile=process.argv[4]===undefined?null:require('./maiim-transport-loss').lossProfile(
    Number(process.argv[4]),Number(process.argv[5]),process.argv[6]);
  const dir=fs.mkdtempSync(join(require('node:os').tmpdir(),'maiim-tls-'));
  const db=openSessionSyncStore(':memory:');
  const children=[],sockets=[];
  const server=https.createServer();
  const udp=async port=>{
    const s=dgram.createSocket('udp4');
    sockets.push(s);
    s.bind(port,'127.0.0.1');
    await once(s,'listening');
    return s;
  };
  let wss=0,seq=0,dropped=0,packets=0,blocked=false,loss=false;
  function client(name,port,ca,tcpPort=0) {
    const proc=spawn(resolve(process.argv[2]),[String(port),ca,name,join(dir,name+'.sqlite'),String(tcpPort)],{stdio:['pipe','pipe','inherit']});
    children.push(proc);
    const frames=[],waiters=[];
    createInterface({input:proc.stdout}).on('line',text=>{
      const item=JSON.parse(text);
      const i=waiters.findIndex(w=>w.match(item));
      if (i<0) frames.push(item);
      else waiters.splice(i,1)[0].done(item);
    });
    function next(label,match=x=>x.type===label,timeoutMs=12000) {
      const i=frames.findIndex(match);
      if (i>=0) return Promise.resolve(frames.splice(i,1)[0]);
      return new Promise((done,fail)=>{
        const timer=setTimeout(()=>fail(Error(name+' timeout '+label+' wss='+wss+' frames='+frames.map(x=>x.type))),timeoutMs);
        if (profile) timer.unref();
        waiters.push({match,done:x=>{clearTimeout(timer);done(x);}});
      });
    }
    async function request(op,body) {
      const id='q'+(++seq);
      proc.stdin.write(JSON.stringify({op,id,body})+'\n');
      const response=await next(op,x=>x.type==='response' && x.id===id);
      assert.equal(response.status,200,op+' '+response.status);
      return response.body;
    }
    const presence=()=>request('presence',{device_id:'install-'+name,name,maiim_version:1,maiim_controls:1,
      maiim_parts:1,maiim_actions:1,sessions:name==='owner'?[{id:'room',title:'Test',updated_at:1}]:[]});
    return {next,request,presence,exit:()=>{const done=once(proc,"exit");proc.stdin.end();return done;},close:()=>proc.stdin.end(),
      send:(op,body)=>proc.stdin.write(JSON.stringify({op,id:'q'+(++seq),body})+'\n')};
  }
  try {
    const certificate=join(dir,'public.pem'),key=join(dir,'key.pem');
    execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost',
      '-addext','subjectAltName=DNS:localhost,DNS:session-test.invalid','-keyout',key,'-out',certificate],{stdio:'ignore'});
    server.setSecureContext({key:fs.readFileSync(key),cert:fs.readFileSync(certificate)});
    let authorizations=0;
    const authorize=async ({authorization})=>{
      ++authorizations;
      const name=authorization?.slice(7);
      if (!['owner','phone','cold'].includes(name)) return null;
      return {accountId:'fixture',slot:name==='owner'?'windows':name==='cold'?'android_phone':'ios_phone',loginSessionId:name};
    };
    const service=createSessionSyncService({db,authorize});
    // Fail the run if the product client issues a remote transcript read,
    // even if the service would have returned an empty page.
    let remoteReads=0;
    const handle=service.handle;
    service.handle=request=>{
      if (/\/(history|room\.sync)(\?|$)/.test(request.path)) ++remoteReads;
      return handle(request);
    };
    const temp=await udp(0);
    const port=temp.address().port;
    temp.close(); sockets.pop();
    server.on('upgrade',req=>{ ++wss; req.url=req.url.replace(/^\/api\//,'/'); });
    attachWebSocket(server,service,authorize,{tcp:{port:0,certificate,key},quic:{port,executable:resolve(process.argv[3]),certificate,key}});
    server.listen(0,'127.0.0.1');
    await Promise.all([once(server,'listening'),server.quicReady]);
    const publicPort=server.address().port;
    const tcpPort=await server.tcpReady;
    const proxy=await udp(publicPort);
    let source,requests=0,replies=0;
    proxy.on('message',(data,peer)=>{
      if (peer.address!=='127.0.0.1' || blocked) return;
      // Assert that the actual gateway speaks the same probe protocol as
      // the product client before the first authenticated phone session.
      if (data.length===17 && data[0]===0x19) {
        if (peer.port===port && data.toString('ascii',1,4)==='MR1') ++replies;
        if (peer.port!==port && data.toString('ascii',1,4)==='MP1') ++requests;
      }
      if (peer.port!==port) source=peer.port;
      if (loss && (profile?profile.drop(peer.port===port?'down':'up'):++packets%10===1)) {++dropped;return;}
      proxy.send(data,peer.port===port?source:port,'127.0.0.1');
    });
    if (!profile) {
      // The direct listener has no WSS on its port. An untrusted certificate
      // must never receive a bearer, and a rejected login must not open a route.
      const other=join(dir,'other.pem');
      execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost',
        '-keyout',join(dir,'other.key'),'-out',other],{stdio:'ignore'});
      const untrusted=client('owner',port,other);
      await untrusted.next('error');
      untrusted.close();
      assert.equal(authorizations,0);
      const denied=client('invalid',port,certificate);
      await denied.next('error');
      denied.close();
      assert.equal(authorizations,1);
      console.log('Untrusted certificate and unauthorized login refused');
    }
    const owner=client('owner',port,certificate);
    await owner.next('connected');
    await owner.presence();
    const coldStart=performance.now();
    loss=profile?.stats.mode==='cold';
    const phone=client('phone',publicPort,certificate);
    await phone.next('connected');
    assert.equal((await phone.presence()).maiim_wire,1);
    if (loss) {
      console.log(JSON.stringify({...profile.stats,upgrades:wss,elapsed:Math.round(performance.now()-coldStart)}));
      return;
    }
    if (process.env.MAIIM_TEST_IP_ROUTES) {
      assert.equal(requests,3);
      assert.equal(replies,3);
    }
    const catalog=await phone.next('room',x=>x.type==='catalog' && x.sessions.some(s=>s.id==='room'));
    const epoch=catalog.sessions.find(s=>s.id==='room').session_epoch;
    assert.ok(epoch);
    assert.equal(wss,0);
    if (!profile) console.log('Two authenticated QUIC peers, no WSS upgrades');
    const localPage={owner_slot:'windows',session_id:'room',limit:8,before:''};
    const text='live'.repeat(128);
    const sendRow=async (id,text)=>owner.request('publish',{session_id:'room',messages:[{
      id,turnId:id,role:'assistant',created:1,completed:2,active:false,parts:[{id:'part_1',kind:'text',text}]}],
      busy:false,turnId:'',outcome:{ns:'mai.conversation',v:1,kind:'result',sessionId:'room',turnId:id,id,state:'completed'}});
    // Current clients negotiate the account inbox. Wait for a committed
    // pre-open delivery, then remove it before the isolated loss scenarios.
    await sendRow('msg_old','prior to opening');
    await phone.next('pre-open unread',x=>x.type==='room.unread' && x.count===1 && x.notify);
    assert.deepEqual((await phone.request('history',localPage)).messages.map(x=>x.id),['msg_old']);
    await phone.next('pre-open read',x=>x.type==='room.unread' && x.count===0);

    await owner.request('publish',{session_id:'room',session_epoch:epoch,messages:[],removed_ids:['msg_old']});
    await phone.next('pre-open removal',x=>x.type==='room.update' && x.body.deleted?.includes('msg_old'));
    assert.deepEqual((await phone.request('history',localPage)).messages,[]);
    await owner.request('publish',{session_id:'room',messages:[{id:'msg_1',role:'assistant',created:1,completed:2,
      active:false,parts:[{id:'part_1',kind:'text',text}]}],busy:true,turnId:'turn'});
    await phone.next('live row',x=>x.type==='room.update' && x.body.messages[0]?.id==='msg_1');
    assert.equal((await phone.request('history',localPage)).messages.length,1);
    assert.equal(remoteReads,0);
    for (const table of ['sync_room_messages','maiim_room_changes'])
      assert.equal(db.prepare('SELECT count(*) n FROM '+table).get().n,0);
    assert.equal(db.prepare('SELECT count(*) n FROM sync_envelopes WHERE publication=1').get().n,0);
    if (process.env.MAIIM_TEST_REJOIN) {
      // Use the same installation database across real process exits.
      // Each successful turn is one complete row. A retry is not another turn.
      const reopen=async()=>{
        const viewer=client('phone',publicPort,certificate);
        await viewer.next('connected');
        assert.equal((await viewer.presence()).maiim_resume,1);
        await viewer.next('catalog',x=>x.type==='catalog' && x.sessions.some(s=>s.id==='room'));
        return viewer;
      };
      const unread=(viewer,n)=>viewer.next('unread '+n,x=>x.type==='room.unread' && x.count===n);
      await phone.request('local.watch',{id:'room',device_slot:'windows',session_epoch:epoch,visible:false});
      await sendRow('msg_2','second turn');
      assert.equal((await unread(phone,1)).notify,true);
      await sendRow('msg_2','second turn');
      await phone.request('local.watch',{id:'room',device_slot:'windows',session_epoch:epoch,visible:true});
      await unread(phone,0);
      await phone.next('restored',x=>x.type==='room.update' && x.body.messages.some(m=>m.id==='msg_2'));
      await phone.exit();
      for (let i=10;i<34;++i) await sendRow('msg_'+i,'completed '+i);
      await sendRow('msg_33','revised');
      await owner.request('publish',{session_id:'room',session_epoch:epoch,messages:[],
        removed_ids:['msg_2'],busy:false,turnId:''});
      const back=await reopen();
      assert.equal((await unread(back,24)).notify,false);
      const page=await back.request('history',{...localPage,limit:64});
      assert.equal(page.messages.length,25);
      assert.ok(!page.messages.some(m=>m.id==='msg_2'));
      assert.equal(page.messages.find(m=>m.id==='msg_33').parts[0].text,'revised');
      assert.equal(new Set(page.messages.map(m=>m.id)).size,25);
      await unread(back,0);
      await back.exit();
      const again=await reopen();
      await sendRow('msg_34','another turn');
      await unread(again,1);
      assert.equal((await again.request('history',{...localPage,limit:64})).messages.length,26);
      const pending=()=>db.prepare('SELECT count(*) n FROM maiim_pending').get().n;
      const drain=async()=>{
        for (let i=0; i<100 && pending(); i++) await new Promise(r=>setTimeout(r,20));
        assert.equal(pending(),0);
      };
      await drain();
      await again.exit();
      await sendRow('msg_35','last reply before owner shutdown');
      assert.equal(pending(),1);
      await owner.exit();
      const orphan=await reopen();
      await unread(orphan,1);
      const restored=await orphan.request('history',{...localPage,limit:64});
      assert.equal(restored.messages.filter(m=>m.id==='msg_35').length,1);
      await drain();
      console.log('Owner offline: final message committed on viewer and ACKed');
      assert.equal(remoteReads,0);
      for (const table of ['sync_room_messages','maiim_room_changes'])
        assert.equal(db.prepare('SELECT count(*) n FROM '+table).get().n,0);
      console.log('Rejoin and unread PASS: 24 offline turns, 2 pages, 1 revision, 1 deletion, 2 restarts, no cloud history');
      return;
    }
    const route={to_slot:'windows',to_login_session_id:'owner',session_id:'room',session_epoch:epoch};
    loss=true;
    if (profile) {
      await profile.measure({phone,owner,route,text,db,upgrades:()=>wss});
      assert.equal(remoteReads,0);
      return;
    }
    const history=phone.request('history',{owner_slot:'windows',session_id:'room',limit:8,before:''});
    const stopStart=performance.now();
    const stop=await phone.request('session.control',{...route,action:'stop',target_id:'turn',request_id:'stop1'});
    assert.equal(stop.state,'accepted');
    const input=(await owner.next('control',x=>x.type==='inbox' && x.messages.some(m=>m.kind==='session.control')))
      .messages.find(m=>m.kind==='session.control');
    assert.equal(input.payload.turnId,'turn');
    await owner.request('session.commit',{session_epoch:epoch,input_id:input.id,from_slot:'ios_phone',
      from_login_session_id:'phone',session_id:'room',request_id:'stop1',result:{ok:true,action:'stop',target_id:'turn'}});
    await phone.next('receipt',x=>x.type==='inbox' && x.messages.some(m=>m.payload.state==='applied'));
    console.log('Stop to applied receipt',Math.round(performance.now()-stopStart),'ms');
    assert.equal((await history).messages[0].parts[0].text,text);
    const times=[];
    for (let i=0;i<20;++i) {
      const start=performance.now(), request_id='prompt'+i;
      const prompt={...route,request_id,text:'test '+i};
      assert.equal((await phone.request('session.submit',prompt)).state,'accepted');
      const row=(await owner.next('input',x=>x.type==='inbox' &&
        x.messages.some(m=>m.payload.request_id===request_id))).messages.find(m=>m.payload.request_id===request_id);
      assert.equal(row.kind,'session.input');
      assert.equal(row.payload.text,prompt.text);
      await owner.request('session.commit',{request_id,session_epoch:epoch,input_id:row.id,
        from_slot:'ios_phone',from_login_session_id:'phone',session_id:'room',
        result:{ok:true,user_message_id:'user_'+i}});
      await phone.next('commit',x=>x.type==='inbox' && x.messages.some(m=>
        m.payload.request_id===request_id && m.payload.result.user_message_id==='user_'+i));
      times.push(performance.now()-start);
      if (!i) assert.equal((await phone.request('session.submit',prompt)).duplicate,true);
    }
    times.sort((a,b)=>a-b);
    assert.equal(db.prepare("SELECT count(*) n FROM sync_envelopes WHERE kind='session.input'").get().n,20);
    console.log('20 inputs, one duplicate retried, 20 deliveries. Receipt p50/p95 ms',Math.round(times[9]),Math.round(times[18]));
    assert.equal(wss,0);
    assert.equal(db.prepare("SELECT count(*) n FROM sync_envelopes WHERE kind='session.input' AND json_extract(payload,'$.text') IS NOT NULL").get().n,0);
    assert.ok(dropped>0);
    console.log('Local timeline and stop receipt intact under loss', {packets,dropped});
    loss=false;
    blocked=true;
    const query={...route,request_ids:['stop1']};
    const started=performance.now();
    phone.send('session.query',query);
    await phone.next('disconnected');
    await phone.next('connected');
    assert.equal(wss,1);
    await phone.presence();
    assert.equal((await phone.request('session.query',query)).receipts[0].state,'applied');
    assert.equal(db.prepare("SELECT count(*) n FROM sync_envelopes WHERE kind='session.control'").get().n,1);
    await phone.next('restored catalog',x=>x.type==='catalog' && x.sessions.some(s=>s.id==='room'));
    assert.equal((await phone.request('history',localPage)).messages[0].parts[0].text,text);
    assert.equal(remoteReads,0);
    console.log('UDP blackhole -> WSS, original receipt recovered, no control replay',Math.round(performance.now()-started),'ms');
    const direct=client('cold',publicPort,certificate,tcpPort);
    await direct.next('connected');
    assert.equal((await direct.presence()).maiim_local,1);
    assert.equal((await direct.request('catalog',{})).sessions[0].id,'room');
    assert.equal(wss,1);
    direct.close();
    console.log('Silent UDP port -> direct TCP/TLS with presence and catalog, no HTTP upgrade');
    const start=performance.now();
    const cold=client('cold',publicPort,certificate);
    await cold.next('connected');
    await cold.presence();
    assert.equal(wss,2);
    console.log('Silent UDP port -> WSS cold login',Math.round(performance.now()-start),'ms');
  } finally {
    for (const proc of children) if (!proc.stdin.writableEnded) proc.stdin.end();
    sockets.forEach(s=>s.close());
    if (server.listening) server.close();
    await server.drainSessions?.();
    db.close();
    fs.rmSync(dir,{recursive:true,force:true});
  }
}
run().catch(error=>{console.error(error);process.exitCode=1;});
