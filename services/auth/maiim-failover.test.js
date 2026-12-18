'use strict';

const assert=require('node:assert/strict');
const test=require('node:test');
const {openSessionSyncStore}=require('./session-sync-store');
const {createLedger}=require('./maiim-ledger');
const {createCandidate}=require('./maiim-candidate');

async function setup(t) {
  let now=0;
  const db=openSessionSyncStore(':memory:');
  const ledger=createLedger(db,{ttl:6000,now:()=>now});
  const leaders=new Map(),workers=[],blocked=new Set();
  const add=id=>{
    const node={id};
    node.agent=createCandidate({
      id,now:()=>now,
      authorize:({slot})=>({accountId:'test',slot,loginSessionId:slot+'login'}),
      call:async(op,body)=>{
        if (blocked.has(id)) throw Error('partition');
        const response=ledger(id,op,body);
        if (op==='claim' && response.token) node.token=response.token;
        if (op==='commit' && node.afterCommit) await node.afterCommit();
        return response;
      },
      activate:async service=>{
        node.service=service;
        leaders.set(id,node);
        return {close:()=>leaders.delete(id)};
      }
    });
    node.send=(slot,op,body={})=>node.service.handle({method:op==='sessions'||op==='poll'?'GET':'POST',
      path:'/v1/session-sync/'+op,headers:{slot},body});
    workers.push(node);
    return node;
  };
  t.after(async()=>{for(const n of workers) await n.agent.stop();db.close();});
  const [a,b,c]=['a','b','c'].map(add);
  await a.agent.tick();
  assert.ok(a.agent.active());
  const register=async n=>{
    const presence=async slot=>n.send(slot,'presence',{device_id:slot+'device',name:slot,
      maiim_version:1,maiim_actions:1,maiim_controls:1,sessions:slot==='mac'?[{id:'room',title:'Test',updated_at:1,busy:true,turnId:'turn'}]:[]});
    assert.equal((await presence('mac')).statusCode,200);
    assert.equal((await presence('ios_phone')).statusCode,200);
    const room=(await n.send('ios_phone','sessions')).body.sessions.find(row=>row.id==='room');
    return {to_slot:'mac',to_login_session_id:'maclogin',session_id:'room',session_epoch:room.session_epoch};
  };
  const target=await register(a);
  return {a,b,c,db,target,register,ledger,blocked,expire(){now+=6001;}};
}

test('one of three workers takes over pending input, claimed controls and committed receipts',async t=>{
  const {a,b,c,db,target,register,ledger,expire}=await setup(t);
  const stop={...target,request_id:'stop1',action:'stop',target_id:'turn'};
  const prompt={...target,request_id:'input1',text:'hello'};
  assert.equal((await a.send('ios_phone','session.control',stop)).body.state,'accepted');
  const [item]=(await a.send('mac','poll')).body.messages;
  assert.equal(item.kind,'session.control');
  assert.equal((await a.send('ios_phone','session.submit',prompt)).body.state,'accepted');
  await b.agent.tick();
  assert.ok(!b.agent.active());
  expire();
  await Promise.all([b.agent.tick(),c.agent.tick()]);
  const winner=b.agent.active()?b:c;
  const standby=winner===b?c:b;
  assert.ok(winner.agent.active() && !standby.agent.active() && !a.agent.active());
  assert.deepEqual(ledger('a','commit',{token:a.token,seq:1,changes:[]}),{fenced:true});
  assert.deepEqual(await register(winner),target);
  const inbox=(await winner.send('mac','poll')).body.messages;
  assert.deepEqual(inbox.map(x=>x.kind),['session.input']);
  const receipt={session_id:'room',session_epoch:target.session_epoch,from_slot:'ios_phone',
    from_login_session_id:'ios_phonelogin',request_id:'stop1',input_id:item.id,
    result:{ok:true,action:'stop',target_id:'turn'}};
  assert.deepEqual(await winner.send('mac','session.commit',receipt),{statusCode:200,body:{state:'applied'}});
  expire();
  await standby.agent.tick();
  assert.ok(standby.agent.active());
  assert.deepEqual(await register(standby),target);
  assert.equal((await standby.send('mac','session.commit',receipt)).body.duplicate,true);
  assert.equal((await standby.send('ios_phone','session.submit',prompt)).body.duplicate,true);
  assert.equal((await standby.send('mac','poll')).body.messages.length,0);
  assert.equal((await standby.send('ios_phone','session.query',{...target,request_ids:['stop1']})).body.receipts[0].state,'applied');
  assert.equal(db.prepare("SELECT COUNT(*) n FROM sync_envelopes WHERE kind='session.control'").get().n,1);
});

test('a partition cannot acknowledge a write or notify the other side',async t=>{
  const {a,b,target,blocked,expire,register,db}=await setup(t);
  let notified=0;
  a.service.subscribe({accountId:'test',slot:'mac',loginSessionId:'maclogin'},()=>{notified++;},()=>{});
  blocked.add('a');
  assert.equal((await a.send('ios_phone','session.submit',{...target,text:'lost',request_id:'q'})).statusCode,503);
  assert.equal(notified,0);
  assert.ok(!a.agent.active());
  await b.agent.tick();assert.ok(!b.agent.active());
  expire();await b.agent.tick();await register(b);
  assert.equal(db.prepare('SELECT count(*) n FROM sync_envelopes').get().n,0);
  blocked.delete('a');
  await a.agent.tick();assert.ok(!a.agent.active());
});

test('a lost commit reply fences the stale worker, retry of the same ID does not enqueue twice',async t=>{
  const {a,b,expire,target,register,db}=await setup(t);
  const body={...target,text:'lost response',request_id:'q'};
  a.afterCommit=()=>{throw Error('reply lost');};
  assert.equal((await a.send('ios_phone','session.submit',body)).statusCode,503);
  expire();await b.agent.tick();await register(b);
  assert.equal((await b.send('ios_phone','session.submit',body)).body.duplicate,true);
  assert.equal(db.prepare('SELECT count(*) n FROM sync_envelopes').get().n,1);
});

test('a claimed approval and invocation survive takeover without another execution',async t=>{
  const {a,b,expire,target,register}=await setup(t);
  const approval={...target,action:'permission',target_id:'approval',request_id:'allow1',decision:'approved'};
  assert.equal((await a.send('mac','room.live',{session_id:'room',messages:[],
    permissions:[{id:'approval',tool:'fixture'}]})).statusCode,200);
  const directory=(await a.send('ios_phone','sessions')).body;
  const operation={session_id:'session_lifecycle',to_slot:'mac',to_login_session_id:'maclogin',request_id:'create1',
    invoke_epoch:directory.devices.find(d=>d.device_slot==='mac').invoke_epoch,operation:{action:'session_create'}};
  assert.equal((await a.send('ios_phone','session.control',approval)).body.state,'accepted');
  assert.equal((await a.send('ios_phone','session.invoke',operation)).body.state,'accepted');
  const rows=(await a.send('mac','poll')).body.messages;
  const item=rows.find(m=>m.kind==='session.control');
  const invoke=rows.find(m=>m.kind==='session.invoke');
  assert.ok(item && invoke);
  expire();
  await b.agent.tick();
  await register(b);
  assert.deepEqual((await b.send('mac','poll')).body.messages,[]);
  const commit={session_id:'room',session_epoch:target.session_epoch,from_slot:'ios_phone',
    from_login_session_id:'ios_phonelogin',request_id:'allow1',input_id:item.id,
    result:{ok:true,action:'permission',target_id:'approval'}};
  assert.equal((await b.send('mac','session.commit',commit)).body.state,'applied');
  const result={ok:true,session_id:'created'};
  const resolve={input_id:invoke.id,request_id:invoke.client_message_id,invoke_epoch:invoke.invoke_epoch,result};
  assert.equal((await b.send('mac','session.resolve',resolve)).body.state,'applied');
  assert.deepEqual((await b.send('ios_phone','session.invoke',operation)).body.result,result);
  assert.equal((await b.send('mac','session.commit',commit)).body.duplicate,true);
  assert.deepEqual((await b.send('mac','poll')).body.messages,[]);
});

test('restarting the authority invalidates old tokens and recovery preserves high IDs and all pages',async t=>{
  const {a,db}=await setup(t);
  const {schema,restore}=require('./maiim-ledger');
  const insert=db.prepare('INSERT INTO sync_message_receipts VALUES(?,?,?,?,?,?,?,?,?,?,?)');
  db.transaction(()=>{
    for (let i=0;i<301;i++) insert.run('test','mac','maclogin','r'+i,'ios_phone','ios_phonelogin','s','event','h',i,i);
    db.prepare("INSERT INTO sqlite_sequence(name,seq) VALUES('sync_envelopes',9000)").run();
  })();
  const reboot=createLedger(db);
  assert.deepEqual(reboot('a','commit',{token:a.token,seq:1,changes:[]}),{fenced:true});
  const next=openSessionSyncStore(':memory:');
  try {
    const grant=reboot('b','claim',schema(next));
    await restore(next,(op,body)=>reboot('b',op,{...body,token:grant.token}),grant);
    assert.equal(next.prepare('SELECT COUNT(*) n FROM sync_message_receipts').get().n,301);
    assert.equal(next.prepare("SELECT seq FROM sqlite_sequence WHERE name='sync_envelopes'").pluck().get(),9000);
    reboot('b','ready',{token:grant.token});
    assert.throws(()=>reboot('b','commit',{token:grant.token,seq:1,changes:[
      [3,1,['test','mac','maclogin','r1']],[999,0,[]]]}));
    assert.equal(db.prepare('SELECT COUNT(*) n FROM sync_message_receipts').get().n,301);
  } finally {next.close();}
});

test('lost authority reply cannot leak a live update or expose a half-committed snapshot',async t=>{
  const {a,b,expire,register,db,target}=await setup(t);
  const received=[];
  a.service.observe({accountId:'test',slot:'ios_phone',loginSessionId:'ios_phonelogin'},evt=>received.push(evt));
  assert.equal((await a.send('ios_phone','room.follow',{owner_slot:'mac',owner_login:'maclogin',
    session_id:'room',session_epoch:target.session_epoch})).statusCode,200);
  let resume;
  const suspended=new Promise(resolve=>{resume=resolve;});
  let waiting;
  const committed=new Promise(resolve=>{waiting=resolve;});
  a.afterCommit=async()=>{waiting();await suspended;};
  const write=a.send('mac','room.live',{session_id:'room',messages:[{
    id:'pending',role:'assistant',parts:[{id:'p',kind:'text',text:'test-only'}]}]});
  await committed;
  assert.equal(received.length,0);
  expire();
  await b.agent.tick();
  await register(b);
  resume();
  assert.equal((await write).statusCode,503);
  assert.equal(received.length,0);
  assert.equal(db.prepare('SELECT count(*) n FROM sync_room_messages').get().n,0);
});

test('graceful handoff releases promptly and a restarting candidate cannot preempt the winner',async t=>{
  const {a,b,c,register,target}=await setup(t);
  await a.agent.stop();
  await b.agent.tick();
  assert.ok(b.agent.active());
  assert.deepEqual(await register(b),target);
  await c.agent.tick();
  assert.ok(!c.agent.active());
});
