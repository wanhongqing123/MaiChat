// Launch only the local C++ test binary passed by the build. No user login,
// cloud request, real account data or deployment configuration is involved.
'use strict';
const {spawn} = require('node:child_process');
const {once} = require('node:events');
const {createInterface} = require('node:readline');
const assert = require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createSessionSyncService}=require('./session-sync-service');
const {chatDirectory}=require('./maiim-chat');

async function run() {
  const db=openSessionSyncStore(':memory:');
  const blobs=new Map();
  const link=(owner,id)=>'https://fixture.oss-test.aliyuncs.com/studio-mail/'+owner+'/'+id+'.bin?fixture';
  const storage={
    upload:(owner,id,size)=>({upload_url:link(owner,id),upload_headers:{'Content-Length':String(size),
      'Content-Type':'application/octet-stream','x-oss-forbid-overwrite':'true'}}),
    read:link,verify:(owner,id,size)=>blobs.get(link(owner,id))===size
  };
  const service=createSessionSyncService({db,
    authorize:async h=>({accountId:h.user,imUserId:h.user,slot:'mac',loginSessionId:h.user}),
    chat:{friendAccess:async (h,r)=>[h.user,r.peer_im_id].sort().join()==='alice,bob',
      groupMembers:chatDirectory({team:['alice','bob']}),storage}});
  const child=spawn(process.argv[2],[],{stdio:['pipe','pipe','inherit'],timeout:20000});
  const closed=once(child,'close');
  try {
    for await (const line of createInterface({input:child.stdout})) {
      const {user,action,body}=JSON.parse(line);
      let response;
      if (user==='media') {
        if (action==='PUT') {
          assert(!blobs.has(body.url));
          blobs.set(body.url,body.size);
        }
        response={ok:blobs.get(body.url)===body.size};
      } else {
        response=await service.handle({method:'POST',path:'/v1/session-sync/im/'+action,body,headers:{user}});
      }
      child.stdin.write(JSON.stringify(response)+'\n');
    }
    const [code,signal]=await closed;
    assert.equal(signal,null);
    assert.equal(code,0);
    assert.equal(blobs.size,1);
    console.log('MaiIM SDK + SQLite: direct, quote, media, replay, ACK, history, unread, read receipts, group PASS');
  } finally {
    child.stdin.end();
    db.close();
  }
}
run().catch(error=>{console.error(error);process.exitCode=1;});
