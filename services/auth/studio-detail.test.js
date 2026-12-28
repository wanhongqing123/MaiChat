'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createStudioMaiIM}=require('./studio-maiim');
const {setImmediate:step}=require('node:timers/promises');

test('only the original workstation can complete an owner detail read; no writes to mail',async t=>{
  const db=openSessionSyncStore(':memory:'); t.after(()=>db.close());
  const expires=Date.now()+60000;
  const target={device:'desk',grant:'g',session:'room',turn:'input',item:'e'.repeat(64)};
  const owner={account:'A',device:'owner',receiver:'login:a',expires,devices:[
    {device_id:'desk',grant_id:'g',transport:'maiim',expires}]};
  const machine={account:'A',device:'desk',grant_id:'g',receiver:'studio:g',devices:[],expires};
  const server=createStudioMaiIM({db,authorize:async h=>h,json:(status,body)=>({status,body}),now:Date.now});
  const op=(actor,name,b)=>server.handle(name,b,actor);
  const request=()=>op(owner,'detail',target);
  const poll=async()=>{await step();return (await op(machine,'poll',{detail_version:1})).body.detail_request;};
  const detail={command:'echo hello',output:'hello',truncated:false};
  assert.equal((await op(owner,'detail',{...target,grant:'old'})).status,403);
  assert.equal((await op(machine,'detail',target)).status,403);
  const promise=request();
  assert.equal((await op(machine,'poll',{})).body.detail_request,undefined);
  const query=await poll();
  assert.deepEqual({...query,requestId:undefined},{...target,requestId:undefined});
  const ack={requestId:query.requestId,detail};
  for (const key of ['device','account','grant_id'])
    assert.equal((await op({...machine,[key]:'wrong'},'detail-reply',ack)).status,403);
  assert.equal((await op(machine,'detail-reply',ack)).status,200);
  assert.deepEqual(await promise,{status:200,body:{ok:true,...target,...detail}});
  assert.equal((await op(machine,'detail-reply',ack)).status,403);
  const missing=request();
  await op(machine,'detail-reply',{requestId:(await poll()).requestId,detail:null});
  assert.equal((await missing).status,404);
  const expired=request(),last=await poll();
  owner.devices=[];
  await op(machine,'detail-reply',{requestId:last.requestId,detail});
  assert.equal((await expired).status,409);
  assert.equal(db.prepare("SELECT count(*) n FROM maiim_pending").get().n,0);
});
