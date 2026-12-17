'use strict';

const assert = require('node:assert/strict');
const {once, EventEmitter} = require('node:events');
const {mkdtempSync,rmSync} = require('node:fs');
const {tmpdir} = require('node:os');
const {join} = require('node:path');
const test = require('node:test');
const {WebSocket} = require('ws');
const {createServer} = require('./session-sync-server');
const {createSessionSyncService} = require('./session-sync-service');
const {openSessionSyncStore} = require('./session-sync-store');
const {pack,wireFor} = require('./maiim-wire');
const {createEdge} = require('./maiim-edge');
const {snapshot} = require('./maiim-backup');

async function listen(server) {
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  return 'ws://127.0.0.1:'+server.address().port+'/v1/session-sync/ws';
}

async function connect(url,token) {
  const ws = new WebSocket(url,{headers:{Authorization:'Bearer '+token}});
  const inbox = [], notifications = new EventEmitter();
  ws.on('message',(data,binary)=>{
    inbox.push(binary?data:JSON.parse(data));
    notifications.emit('arrived');
  });
  await once(ws,'open');
  async function take(matches) {
    const signal = AbortSignal.timeout(4000);
    for (;;) {
      const index=inbox.findIndex(matches);
      if (index>=0) return inbox.splice(index,1)[0];
      await once(notifications,'arrived',{signal});
    }
  }
  function request(id,op,body,opcode) {
    const bytes = JSON.stringify({id,op,body});
    ws.send(opcode?pack(1,opcode,Buffer.from(bytes)):bytes);
    return take(f=>Buffer.isBuffer(f) ? f[1]===2 && JSON.parse(f.subarray(8)).id===id : f.id===id)
      .then(f=>Buffer.isBuffer(f)?JSON.parse(f.subarray(8)):f);
  }
  return {ws,take,request};
}

test('binary history has bounded credit, rejects malformed frames and preserves bytes', () => {
  const ws = new EventEmitter(), chunks=[];
  ws.readyState=1;
  ws.send=data=>chunks.push(data);
  const wire=wireFor(ws);
  try {
    assert.throws(()=>wire.receive(pack(1,1,Buffer.from('{"op":"session.commit"}'))));
    assert.throws(()=>wire.receive(Buffer.alloc(2)));
    const payload={id:'x',body:'很长的消息'.repeat(5000)};
    wire.respond('room.sync',payload);
    assert.equal(chunks.length,1);
    assert.equal(chunks[0].length,3072+12);
    assert.throws(()=>wire.receive(pack(5,4,Buffer.alloc(4))));
    for (let index=0; index<chunks.length; ++index) {
      const chunk=chunks[index];
      assert.equal(chunk.readUInt32BE(8),index+1);
      wire.receive(pack(5,4,chunk.subarray(8,12)));
    }
    assert.equal(chunks.at(-1)[1],4);
    assert.deepEqual(JSON.parse(Buffer.concat(chunks.map(b=>b.subarray(12)))),payload);
  } finally { ws.emit('close'); }
});

test('edge loss mid-history leaves one authoritative input, recoverable on primary and from backup', async t => {
  const dir=mkdtempSync(join(tmpdir(),'maiim-edge-'));
  const path=join(dir,'primary'), db=openSessionSyncStore(path);
  const auth=async h=>{
    const slot=h.authorization.slice(7);
    return ['ios_phone','mac'].includes(slot) ? {accountId:'test',slot,loginSessionId:slot+'login'} : null;
  };
  const service=createSessionSyncService({db,authorize:auth});
  const left = new EventEmitter();
  const server=createServer({...service,markDisconnected(p){
    service.markDisconnected(p);
    left.emit(p.slot);
  }},auth);
  const primary=await listen(server);
  assert.throws(()=>createEdge({primary}));
  const edge=createEdge({primary,loopbackTest:true}), via=await listen(edge);
  const clients=[];
  t.after(async ()=>{
    for (const c of clients) {
      if (c.ws.readyState!==WebSocket.OPEN) continue;
      const done=once(left,c.slot,{signal:AbortSignal.timeout(3000)});
      c.ws.close();
      await done;
    }
    edge.drain();
    await Promise.all([edge,server].map(s=>new Promise(resolve=>s.close(resolve))));
    db.close(); rmSync(dir,{recursive:true,force:true});
  });
  async function joinClient(url,slot,sessions=[]) {
    const c=await connect(url,slot);
    clients.push(Object.assign(c,{slot}));
    const presence=await c.request('p','presence',{name:slot,device_id:slot,sessions,
      maiim_version:1,maiim_controls:1,maiim_sync:1,maiim_wire:1});
    assert.equal(presence.body.maiim_wire,1);
    return c;
  }
  const mac=await joinClient(primary,'mac',[{id:'room',title:'Room',updated_at:1,busy:true,turnId:'turn'}]);
  const phone=await joinClient(via,'ios_phone');
  const catalog=await phone.take(f=>f.type==='catalog');
  const epoch=catalog.sessions[0].session_epoch;
  const target={session_id:'room',to_slot:'mac',to_login_session_id:'maclogin',session_epoch:epoch};
  const prompt={...target,request_id:'intent',text:'hello'};
  const published=await mac.request('pub','publish',{session_id:'room',messages:[{id:'m',role:'assistant',
    parts:[{id:'p',kind:'text',text:'x'.repeat(64000)}]}]});
  assert.equal(published.status,200);
  const hint=await phone.take(f=>f.type==='catalog.delta');
  assert.equal(hint.base,catalog.revision);
  assert.equal(hint.sessions.length,1);
  assert.equal(db.prepare('SELECT COUNT(*) FROM sync_envelopes WHERE publication=1').pluck().get(),0);
  const history={owner_slot:'mac',owner_login:'maclogin',session_epoch:epoch,session_id:'room'};
  phone.ws.send(pack(1,4,Buffer.from(JSON.stringify({id:'read',op:'room.sync',body:history}))));
  const chunk=await phone.take(f=>Buffer.isBuffer(f) && f[1]===3);
  assert.ok(chunk.length<=3084);
  // Deliberately withhold credit. A submit and a receipt must pass this transfer.
  assert.equal((await phone.request('s','session.submit',prompt,1)).body.state,'accepted');
  const [input]=(await mac.take(f=>f.type==='inbox')).messages;
  assert.equal(input.kind,'session.input');
  const commit={from_slot:input.from_slot,from_login_session_id:input.from_login_session_id,input_id:input.id,
    session_epoch:epoch,session_id:'room',request_id:'intent',result:{ok:true,user_message_id:'msg'}};
  assert.equal((await mac.request('c','session.commit',commit,2)).body.state,'received');
  const [notice]=(await phone.take(f=>f.type==='inbox')).messages;
  assert.equal(notice.kind,'session.receipt');
  // Control request #6 must pass the blocked history stream via B as well.
  const control={...target,request_id:'stop1',action:'stop',target_id:'turn'};
  assert.equal((await phone.request('stop','session.control',control,6)).body.state,'accepted');
  const [stop]=(await mac.take(f=>f.type==='inbox')).messages;
  assert.equal(stop.kind,'session.control');
  assert.equal(stop.payload.turnId,'turn');
  const disconnected=once(left,'ios_phone',{signal:AbortSignal.timeout(3000)});
  edge.drain();
  await disconnected;
  const applied=await mac.request('apply','session.commit',{...commit,input_id:stop.id,request_id:'stop1',
    result:{ok:true,action:'stop',target_id:'turn'}},2);
  assert.equal(applied.body.state,'applied');
  const back=await joinClient(primary,'ios_phone');
  const recovered=await back.request('controlStatus','session.query',{...target,request_ids:['stop1']},3);
  assert.equal(recovered.body.receipts[0].state,'applied');
  assert.equal((await back.request('again','session.control',control,6)).body.duplicate,true);
  assert.equal(db.prepare("SELECT COUNT(*) FROM sync_envelopes WHERE kind='session.control'").pluck().get(),1);
  const query={...target,request_ids:['intent']};
  const saved=(await back.request('q','session.query',query,3)).body.receipts[0];
  assert.equal(saved.result.user_message_id,'msg');
  assert.equal((await back.request('retry','session.submit',prompt,1)).body.duplicate,true);
  assert.equal(db.prepare("SELECT COUNT(*) FROM sync_envelopes WHERE kind='session.input'").pluck().get(),1);
  const backup=join(dir,'backup'), restored=join(dir,'restored');
  await snapshot(path,backup);
  await assert.rejects(snapshot(path,backup));
  await snapshot(backup,restored);
  const copy=openSessionSyncStore(restored);
  try {
    const recovery=createSessionSyncService({db:copy,authorize:auth});
    const result=await recovery.handle({method:'POST',path:'/v1/session-sync/session.query',
      headers:{authorization:'Bearer ios_phone'},body:query});
    assert.deepEqual(result.body.receipts,[saved]);
  } finally { copy.close(); }
});
