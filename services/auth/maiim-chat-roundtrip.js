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
  const accounts=require('./store').openStore(':memory:');
  const friends=require('./friends').createFriendService({db:accounts,now:Date.now,
    normalizePhone:()=>null,lookupTimes:new Map(),trialAccounts:null});
  for (const id of ['alice','bob'])
    accounts.prepare('INSERT INTO users(id,account_id,im_user_id,created_at,updated_at) VALUES(?,?,?,?,?)')
      .run(id,'account_'+id,id,1,1);
  const blobs=new Map();
  // Optional generated AAC fixture. The SDK and service get metadata only.
  const sample=process.argv[3]?require('node:fs').readFileSync(process.argv[3]):Buffer.alloc(4096,11);
  const sha256=b=>require('node:crypto').createHash('sha256').update(b).digest('hex');
  const voice=new Map();
  const link=(owner,id)=>'https://fixture.oss-test.aliyuncs.com/studio-mail/'+owner+'/'+id+'.bin?fixture';
  const storage={
    upload:(owner,id,size)=>({upload_url:link(owner,id),upload_headers:{'Content-Length':String(size),
      'Content-Type':'application/octet-stream','x-oss-forbid-overwrite':'true'}}),
    read:link,verify:(owner,id,size)=>blobs.get(link(owner,id))===size
  };
  let clock=Date.now();
  const service=createSessionSyncService({db,now:()=>clock,
    authorize:async h=>({accountId:h.user,imUserId:h.user,slot:h.phone?'ios_phone':'mac',
      loginSessionId:h.phone?'bob-mobile':h.user}),
    chat:{friendAccess:async (h,r)=>{
      const rows=friends.handle('GET','/v1/friends',{}, {user_id:h.user}).body.friends;
      return r.action==='chat-users' ? rows.map(row=>({peer:row.account_id,imUserId:row.im_user_id}))
        : rows.some(row=>row.im_user_id===r.peer_im_id);
    },
      groupMembers:chatDirectory({team:['alice','bob']}),storage}});
  const child=spawn(process.argv[2],[],{stdio:['pipe','pipe','inherit'],timeout:20000});
  const closed=once(child,'close');
  try {
    for await (const line of createInterface({input:child.stdout})) {
      const {user,action,body}=JSON.parse(line);
      let response;
      if (user==='clock' && action==='advance') {
        clock+=3100;
        response={ok:true};
      } else if (action==='account') {
        assert(['alice','bob'].includes(user));
        response=friends.handle(body.method,body.path,body.data,{user_id:user});
        assert(response);
      } else if (user==='media' && action==='sample') {
        response={size:sample.length,sha256:sha256(sample)};
      } else if (user==='media') {
        if (action==='PUT') {
          assert(!blobs.has(body.url));
          if (body.sha256) voice.set(body.url,Buffer.from(sample));
          blobs.set(body.url,body.size);
        }
        if (body.sha256) {
          assert.equal(sha256(voice.get(body.url)),body.sha256);
          assert(voice.get(body.url).equals(sample));
        }
        response={ok:blobs.get(body.url)===body.size};
      } else {
        // Two independent installations share Bob's account, never an ACK cursor.
        const headers=user==='bob-mobile'?{user:'bob',phone:true}:{user};
        response=await service.handle({method:'POST',path:'/v1/session-sync/im/'+action,body,headers});
      }
      child.stdin.write(JSON.stringify(response)+'\n');
    }
    const [code,signal]=await closed;
    assert.equal(signal,null);
    assert.equal(code,0);
    assert.equal(blobs.size,3);
    assert.equal(voice.size,2);
    console.log('MaiIM SDK + SQLite: friends, direct, quote, media, voice, replay, ACK, history, unread, read receipts, group PASS');
  } finally {
    child.stdin.end();
    accounts.close();
    db.close();
  }
}
run().catch(error=>{console.error(error);process.exitCode=1;});
