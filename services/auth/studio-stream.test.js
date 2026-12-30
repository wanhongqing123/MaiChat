// Exercise the production grant/transport boundary using local phone and
// workstation flows. No credentials, user messages or externally issued CA.
'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const {randomBytes,createHash}=require('node:crypto');
const {once}=require('node:events');
const {WebSocket}=require('ws');
const {localStudio}=require('./studio-local');

async function fixture(t,mode='wss') {
  const server=localStudio();
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  let live;
  t.after(async()=>{await live?.close(); server.close();});
  const dir=process.env.MAIIM_TEST_BINARY_DIR;
  live=await server.startStudioTransport({mode,executable:dir && dir+'/maiim-quic-gateway'});
  const api=async(path,body,bearer)=>{
    const route=path.startsWith('/')?path:'/v1/auth/studio/'+path;
    const res=await fetch('http://127.0.0.1:'+server.address().port+route,{method:body?'POST':'GET',
      headers:{'content-type':'application/json',...(bearer?{authorization:'Bearer '+bearer}:{})},
      body:JSON.stringify(body)});
    assert.equal(res.status,200,path);
    return res.json();
  };
  const phone=(await api('/__test/phone',{})).access_token;
  async function pair(device='fixture') {
    const proof=randomBytes(32),base={app_id:'maistudio',device_id:device};
    const {request_id,display_code}=await api('request',{...base,platform:'mac',device_name:'Test',
      maiim_version:1,keep_login:true,code_challenge:createHash('sha256').update(proof).digest('base64url')});
    await api('request/'+request_id,undefined,phone);
    await api('approve',{request_id,display_code,maiim_version:1},phone);
    return api('claim',{...base,request_id,verifier:proof.toString('base64url')});
  }
  const host=await pair();
  const owner=(op,body)=>api('maiim/'+op,body,phone);
  const input=id=>({ns:'maistudio.session',v:1,kind:'input',id,text:'input',
    from:{device:'owner',session:'inbox'},to:{device:'fixture',session:'room'}});
  return {owner,host,live,pair,api,phone,input};
}

function messages() {
  const queue=[];
  const push=data=>queue.push(JSON.parse(data.toString()));
  const take=async(type,id)=>{
    for(let i=0;i<500;i++) {
      const pos=queue.findIndex(m=>m.type===type && (!id||m.id===id));
      if(pos>=0) return queue.splice(pos,1)[0];
      await new Promise(resolve=>setTimeout(resolve,10));
    }
    throw Error('Missing local Studio frame: '+type);
  };
  let n=0;
  const bind=send=>async(action,body={},status=200)=>{
    const id='r'+(++n);
    send(JSON.stringify({op:'studio.'+action,id,body}));
    const result=await take('response',id);
    assert.equal(result.status,status,action);
    return result.body;
  };
  return {push,take,bind};
}
async function connect(t,live,token) {
  const socket=new WebSocket(live.url,{ca:live.caPem,headers:{Authorization:'Bearer '+token}});
  const {push,take,bind}=messages();
  socket.on('message',push);
  t.after(()=>socket.terminate());
  await once(socket,'open');
  await take('studio.changed');
  return {take,request:bind(data=>socket.send(data)),socket};
}

async function roundTrip({input,owner,host,live},client,transport) {
  const {take,request}=client;
  const roster=await request('roster');
  assert.equal(roster.self,host.im.self);
  const packet=input('one');
  const {id}=await owner('send',{frame:packet});
  await take('studio.changed');
  const page=await request('poll');
  assert.deepEqual(page.messages.map(m=>m.id),[id]);
  assert.deepEqual(page.messages[0].frame,packet);
  await request('ack',{ids:[id]});
  assert.deepEqual((await request('poll')).messages,[]);
  const result={...packet,kind:'result',id:'final',replyTo:packet.id,text:'done',from:packet.to,to:packet.from};
  const sent=await request('send',{frame:result});
  assert.equal((await request('send',{frame:result})).id,sent.id);
  await request('send',{frame:{...result,text:'conflict'}},409);
  assert.deepEqual((await owner('poll',{})).messages.map(m=>m.frame),[result]);
  assert.equal((await owner('history',{chat_version:1})).rows.length,2);
  assert.deepEqual([...new Set(live.events.map(e=>e.transport))],[transport]);
}

test('owner roster follows the live installation independently of grant expiry',async t=>{
  const {host,live,owner,pair,api}=await fixture(t);
  const sibling=await pair('sibling');
  const status=async()=>Object.fromEntries((await owner('roster',{})).devices.map(d=>[d.device_id,d.online]));
  assert.deepEqual(await status(),{fixture:false,sibling:false});
  const client=await connect(t,live,host.im.token);
  assert.deepEqual(await status(),{fixture:true,sibling:false});
  await client.request('poll');
  const closed=once(client.socket,'close');
  client.socket.close();
  await closed;
  assert.deepEqual(await status(),{fixture:false,sibling:false});
  // A legacy installation can collect mail over HTTP without a socket.
  await api('maiim/poll',{},sibling.im.token);
  assert.deepEqual(await status(),{fixture:false,sibling:true});
  await connect(t,live,host.im.token);
  assert.deepEqual(await status(),{fixture:true,sibling:true});
});

test('workstation WSS round trip with original authorization and receipts',async t=>{
  const f=await fixture(t);
  const client=await connect(t,f.live,f.host.im.token);
  await roundTrip(f,client,'wss');
  await client.request('ack',{ids:new Array(33).fill('x')},400);
  await client.request('send',{frame:{...f.input('oversize'),text:'x'.repeat(13000)}},413);
  const next=await f.pair();
  await client.take('studio.changed');
  await client.request('poll',{},401);
  client.socket.close();
  const fresh=await connect(t,f.live,next.im.token);
  assert.deepEqual((await fresh.request('poll')).messages,[]);
  const closed=once(fresh.socket,'close');
  fresh.socket.send(JSON.stringify({id:'owner',op:'presence',body:{}}));
  await closed;
});

if(process.env.MAIIM_TEST_BINARY_DIR) for(const mode of ['quic','tls','wss']) {
  test('native Studio mailbox over '+mode,async t=>{
    const f=await fixture(t,mode);
    const {live,host}=f;
    const fs=require('node:fs'),path=require('node:path');
    const root=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'studio-quic-'));
    t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
    fs.writeFileSync(path.join(root,'ca.pem'),live.caPem);
    const args=[new URL(live.url).port,path.join(root,'ca.pem'),host.im.token,path.join(root,'test.sqlite')];
    if (mode==='tls') args.push(String(live.tcpPort));
    const child=require('node:child_process').spawn(path.join(process.env.MAIIM_TEST_BINARY_DIR,'maiim-quic-client-test'),
      args,{env:{},stdio:['pipe','pipe','inherit']});
    t.after(()=>child.kill());
    const {push,take,bind}=messages();
    require('node:readline').createInterface({input:child.stdout}).on('line',push);
    await take('connected');
    await take('studio.changed');
    const request=bind(data=>child.stdin.write(data+'\n'));
    await roundTrip(f,{take,request},mode);
    // A mobile revocation has an explicit authorization outcome. A plain
    // transport loss is not enough to decide whether the login is valid.
    await f.api('revoke',{owner_id:host.owner_id,app_id:host.app_id,device_id:host.device_id,
      grant_id:host.im.grant_id},f.phone);
    assert.deepEqual(await take('studio.changed'),{type:'studio.changed'});
    await request('poll',{},401);
    await request('roster',{},401);
    const exited=once(child,'exit');
    child.stdin.end();
    assert.equal((await exited)[0],0);
  });
}

test('reconnect recovers pending and deferred inputs, directory requests and on-demand details',async t=>{
  const {host,live,input,owner}=await fixture(t);
  const token=host.im.token;
  const sent=await owner('send',{frame:input('late')});
  const first=await connect(t,live,token);
  assert.equal((await first.request('poll')).messages[0].id,sent.id);
  await first.request('defer',{ids:[sent.id],delay_ms:1000});
  const gone=once(first.socket,'close');
  const next=await connect(t,live,token);
  await gone;
  assert.deepEqual((await next.request('poll')).messages,[]);
  await next.take('studio.changed');
  assert.equal((await next.request('poll')).messages[0].id,sent.id);
  await next.request('ack',{ids:[sent.id]});

  const changed={ns:'maistudio.session',v:1,id:'revision',kind:'changed',text:'changed',
    from:{device:'fixture',session:'catalog'},to:{device:'owner',session:'inbox'}};
  await next.request('send',{frame:changed});
  await next.take('studio.changed');
  const list=(await next.request('poll')).messages;
  assert.equal(list.length,1);
  assert.equal(list[0].frame.kind,'list');
  await next.request('ack',{ids:[list[0].id]});
  const q={device:'fixture',grant:host.im.grant_id,session:'room',turn:'late',item:'a'.repeat(64)};
  const read=owner('detail',q);
  await next.take('studio.changed');
  const {detail_request:query}=await next.request('poll',{detail_version:1});
  assert.equal(query.item,q.item);
  const detail={command:'echo fixture',output:'fixture',truncated:false};
  await next.request('detail-reply',{requestId:query.requestId,detail});
  assert.equal((await read).output,'fixture');
});

// A missing snapshot during archive is recoverable. A later explicit read
// returns the raw source (including literal +/-) without another model turn.
test('desktop file card on the workstation stream can retry a missed archive',async t=>{
  const {host,live,owner}=await fixture(t);
  const {request,take}=await connect(t,live,host.im.token);
  const turn='desktop-12345678-1234-4111-8123-123456789abc';
  const id='d'.repeat(64),session='room';
  const file={path:'src/new.txt',action:'add',additions:2,deletions:0};
  const step={messageVersion:1,id,turnId:turn,sessionId:session,role:'assistant',active:false,seq:1,
    parts:[{id,kind:'tool',tool:'fileChange',state:'completed',created:0,file}]};
  const frame={ns:'maistudio.session',v:1,id:'step',kind:'progress',replyTo:turn,text:JSON.stringify(step),
    from:{device:host.device_id,session},to:{device:'owner',session:'inbox'},
    conversation:{ns:'mai.conversation',v:1,id,kind:'tool',sessionId:session,turnId:turn,state:'completed',seq:1}};
  await request('send',{frame});
  const poll=async()=>{
    await take('studio.changed');
    return (await request('poll',{detail_version:1})).detail_request;
  };
  const archive=await poll();
  assert.equal(archive.item,id);
  // Simulate a second file published while capture is in flight. A poll
  // can consume its hint early. Completing the first must wake it again.
  const second='e'.repeat(64);
  const removed={path:'src/old.txt',action:'delete',additions:0,deletions:2};
  const deleted={...step,id:second,seq:2,parts:[{...step.parts[0],id:second,file:removed}]};
  await request('send',{frame:{...frame,id:'second',text:JSON.stringify(deleted),
    conversation:{...frame.conversation,id:second,seq:2}}});
  assert.equal(await poll(),undefined);
  await request('detail-reply',{requestId:archive.requestId,detail:null});
  const next=await poll();
  assert.equal(next.item,second);
  const previous={content:'old\ntext\n',truncated:false};
  await request('detail-reply',{requestId:next.requestId,detail:previous});
  const key={device:host.device_id,grant:host.im.grant_id,session,turn,item:id};
  const waiting=owner('detail',key);
  const query=await poll();
  assert.notEqual(query.requestId,archive.requestId);
  const detail={content:'+ literal\n- literal\n',truncated:false};
  await request('detail-reply',{requestId:query.requestId,detail});
  const expected={ok:true,...key,...detail};
  assert.deepEqual(await waiting,expected);
  const history=await owner('history',{chat_version:1});
  assert.deepEqual(history.rows[0].detail,expected);
  assert.deepEqual(history.rows[1].detail,{ok:true,...key,item:second,...previous});
  assert.deepEqual((await owner('poll',{})).messages,[]);
});

test('workstation stream is not an account, refresh or owner-history connection',async t=>{
  const {live,host,phone}=await fixture(t);
  for (const token of [host.refresh_token,phone]) {
    const client=new WebSocket(live.url,{ca:live.caPem,headers:{Authorization:'Bearer '+token}});
    const [error]=await once(client,'error');
    assert.match(error.message,/401/);
  }
  const client=await connect(t,live,host.im.token);
  const closed=once(client.socket,'close');
  client.socket.send(JSON.stringify({id:'history',op:'studio.history',body:{}}));
  await closed;
});

test('native stream and legacy HTTP share one input, file grant, ACK and result ledger',async t=>{
  const {live,host,phone,owner,api,input}=await fixture(t);
  const client=await connect(t,live,host.im.token);
  const data=Buffer.from('owned media'),frame={...input('media'),text:''};
  const attachment={name:'studio-voice-1s.m4a',kind:'file',size:data.length};
  const upload=await owner('upload',{frame,attachment});
  const put=await fetch(upload.upload_url,{method:'PUT',body:data,headers:upload.upload_headers});
  assert.equal(put.status,200);
  const sent=await owner('send',{frame,attachment,file_id:upload.file_id});
  await client.take('studio.changed');
  const page=await client.request('poll',{captionless_input:1});
  assert.equal(page.messages.length,1);
  assert.equal(page.messages[0].frame.text,'');
  const link=await client.request('download',{file_id:upload.file_id});
  assert.deepEqual(Buffer.from(await (await fetch(link.read_url)).arrayBuffer()),data);
  await client.request('ack',{ids:[sent.id]});
  assert.deepEqual((await api('maiim/poll',{},host.im.token)).messages,[]);
  const receipt={...frame,kind:'result',id:'reply',text:'ok',replyTo:frame.id,from:frame.to,to:frame.from};
  const result=await client.request('send',{frame:receipt});
  assert.equal((await api('maiim/send',{frame:receipt},host.im.token)).id,result.id);
  assert.equal((await api('maiim/poll',{},phone)).messages.length,1);
});

test('a renewed workstation replaces the denied socket without losing the grant',async t=>{
  const {host,live,api,owner,input}=await fixture(t);
  const old=await connect(t,live,host.im.token);
  const binding={owner_id:host.owner_id,app_id:host.app_id,device_id:host.device_id,grant_id:host.im.grant_id};
  const renewed=await api('renew',binding,host.refresh_token);
  assert.equal(renewed.im.grant_id,host.im.grant_id);
  assert.deepEqual(await old.take('studio.changed'),{type:'studio.changed'});
  const {id}=await owner('send',{frame:input('pending')});
  assert.deepEqual(await old.request('poll',{},401),{error:'Studio authorization required'});
  await old.request('ack',{ids:[id]},401);
  const gone=once(old.socket,'close',{signal:AbortSignal.timeout(3000)});
  const fresh=await connect(t,live,renewed.im.token);
  await gone;
  assert.deepEqual((await fresh.request('poll')).messages.map(m=>m.id),[id]);
  await fresh.request('ack',{ids:[id]});
  await owner('send',{frame:input('following')});
  await fresh.take('studio.changed');
  assert.equal((await fresh.request('poll')).messages[0].frame.id,'following');
});

test('sibling grants trigger roster refresh on claim, connect, disconnect, renewal and revocation',async t=>{
  const {host,live,pair,api,phone}=await fixture(t);
  const primary=await connect(t,live,host.im.token);
  const refresh=async()=>{
    assert.equal((await primary.take('studio.changed')).roster,true);
    return primary.request('roster');
  };
  const sibling=await pair('sibling');
  assert.equal((await refresh()).peers.sibling,sibling.im.self);
  const other=await connect(t,live,sibling.im.token);
  await refresh();
  other.socket.close();
  await refresh();
  const binding={owner_id:sibling.owner_id,device_id:sibling.device_id,app_id:sibling.app_id,grant_id:sibling.im.grant_id};
  await api('renew',binding,sibling.refresh_token);
  assert.equal((await refresh()).grants.sibling,sibling.im.grant_id);
  await api('revoke',binding,phone);
  assert.equal((await refresh()).peers.sibling,undefined);
});
