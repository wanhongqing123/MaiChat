// Use the two production HTTP routers, a child account process and the
// message process in the test runner. No provider, real login or public port.
'use strict';
const {fork}=require('node:child_process');
const {once}=require('node:events');
const {randomBytes,createHash}=require('node:crypto');
const {join}=require('node:path');
const test=require('node:test');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
const {createServer,createAccountAuthorizer,createStudioAuthorizer}=require('./session-sync-server');

test('two processes isolate account data, share one IM writer, and fail closed without authority',async t=>{
  const child=fork(join(__dirname,'fixtures/maiim-account-process.js'),[],{stdio:['ignore','ignore','inherit','ipc']});
  t.after(()=>{if (child.connected) child.disconnect();});
  const [{port,token}]=await once(child,'message');
  assert.ok(token);
  const auth='http://127.0.0.1:'+port;
  const db=openSessionSyncStore(':memory:');
  const authorize=createAccountAuthorizer(auth);
  const sync=createSessionSyncService({db,authorize,studio:{authorize:createStudioAuthorizer(auth)}});
  const server=createServer(sync,authorize);
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  t.after(async()=>{await server.drainSessions();await new Promise(resolve=>server.close(resolve));db.close();});
  const messages='http://127.0.0.1:'+server.address().port;
  async function call(origin,path,body,access,status=200) {
    const response=await fetch(origin+path,{method:body?'POST':'GET',
      headers:{'content-type':'application/json',...(access?{authorization:'Bearer '+access}:{})},
      body:body?JSON.stringify(body):undefined});
    assert.equal(response.status,status,path);
    return response.json();
  }
  const prefix='/v1/auth/studio/';
  const mail=(op,body,access,status)=>call(messages,prefix+'maiim/'+op,body,access,status);
  const device_id='workstation';
  const proof=randomBytes(32);
  const scan={app_id:'maistudio',device_id};
  const start=await call(auth,prefix+'request',{...scan,platform:'windows',device_name:'Synthetic',
    code_challenge:createHash('sha256').update(proof).digest('base64url'),maiim_version:1,maiim_required:true});
  const {request_id,display_code}=start;
  await call(auth,prefix+'request/'+request_id,null,token);
  await call(auth,prefix+'approve',{request_id,display_code,maiim_version:1},token);
  const {im}=await call(auth,prefix+'claim',{...scan,request_id,verifier:proof.toString('base64url')});
  await call(auth,prefix+'maiim/poll',{},token,404);
  await call(messages,'/v1/session-sync/presence',{name:'Phone',device_id:'phone',sessions:[],
    maiim_version:1,maiim_sync:1,maiim_local:1,maiim_resume:1,maiim_mailbox:1,maiim_all_rooms:1},token);
  await call(messages,'/v1/session-sync/sessions',null,im.token,401);
  const roster=await mail('roster',{},token);
  assert.equal(roster.grants[device_id],im.grant_id);
  const frame={ns:'maistudio.session',v:1,id:'one',kind:'input',text:'sample',
    from:{device:'owner',session:'inbox'},to:{device:device_id,session:'work'}};
  const sent=await mail('send',{frame,target_grant:im.grant_id},token);
  assert.equal((await mail('poll',{},im.token)).messages[0].id,sent.id);
  await mail('ack',{ids:[sent.id]},im.token);
  assert.deepEqual((await mail('poll',{},im.token)).messages,[]);
  assert.equal(db.prepare('SELECT count(*) n FROM sync_devices').get().n,1);
  assert.equal(db.prepare('SELECT count(*) n FROM maiim_pending').get().n,1);
  assert.equal(db.prepare("SELECT count(*) n FROM sqlite_master WHERE name IN ('users','sessions','studio_devices')").get().n,0);
  const reply=once(child,'message');
  child.send('inspect');
  assert.deepEqual((await reply)[0],[]);
  // A workstation opens its own route against the separate account
  // process. Changing the roster never creates a regular account session.
  const ready=once(child,'message');
  child.send({syncPort:server.address().port});
  assert.equal((await ready)[0].ready,true);
  const ws=new (require('ws').WebSocket)('ws://127.0.0.1:'+server.address().port+'/v1/session-sync/ws',
    {headers:{authorization:'Bearer '+im.token}});
  const wait=async type=>{
    const signal=AbortSignal.timeout(5000);
    for (;;) {
      const [packet]=await once(ws,'message',{signal});
      const row=JSON.parse(packet);
      if (row.type===type) return row;
    }
  };
  const first=wait('studio.changed');
  await once(ws,'open');
  await first;
  const command=async id=>{
    const response=wait('response');
    ws.send(JSON.stringify({op:'studio.roster',id,body:{}}));
    return response;
  };
  assert.equal((await command('initial')).body.self,im.self);
  const path=messages+'/internal/maiim/studio-roster';
  for (const headers of [{origin:'http://invalid'},{'x-forwarded-for':'127.0.0.1'},{'x-real-ip':'127.0.0.1'}])
    assert.equal((await fetch(path,{method:'POST',headers,body:JSON.stringify({scope:'0'.repeat(64)})})).status,403);
  const sibling={...scan,device_id:'new-workstation'};
  const newRequest=await call(auth,prefix+'request',{...sibling,platform:'mac',device_name:'Other',
    code_challenge:createHash('sha256').update(proof).digest('base64url'),maiim_version:1,maiim_required:true});
  await call(auth,prefix+'request/'+newRequest.request_id,null,token);
  await call(auth,prefix+'approve',{request_id:newRequest.request_id,display_code:newRequest.display_code,maiim_version:1},token);
  const hinted=wait('studio.changed');
  const other=await call(auth,prefix+'claim',{...sibling,request_id:newRequest.request_id,verifier:proof.toString('base64url')});
  assert.equal((await hinted).roster,true);
  assert.equal((await command('peers')).body.peers[sibling.device_id],other.im.self);
  assert.equal(db.prepare('SELECT count(*) n FROM sync_devices').get().n,1);
  const stopped=once(child,'exit');
  child.disconnect();
  await stopped;
  await mail('poll',{},im.token,503);
  assert.equal((await command('offline')).status,503);
  ws.close();
});
