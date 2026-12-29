'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const {randomUUID} = require('node:crypto');
const {mkdtempSync,rmSync} = require('node:fs');
const {tmpdir} = require('node:os');
const {join} = require('node:path');
const {openSessionSyncStore} = require('./session-sync-store');
const {createSessionSyncService} = require('./session-sync-service');
const {openStore} = require('./store');
const {createCloudDriveService} = require('./cloud-drive-service');
const week = 7*86400000;

test('chat and workstation originals survive until expiry, then retry after metadata deletion and restart',async t=>{
  const dir=mkdtempSync(join(tmpdir(),'chat-expiry-'));
  let db, time=1700000000000, fail=true;
  const calls=[];
  const storage={remove:async(account,id)=>{
    calls.push([account,id]);
    if (fail) throw Error('temporary outage');
    return true;
  }};
  const start=()=>{
    db=openSessionSyncStore(join(dir,'sync.db'));
    return createSessionSyncService({db,now:()=>time,authorize:async()=>null,
      chat:{storage,friendAccess:async()=>false},studio:{storage,authorize:async()=>null}});
  };
  t.after(()=>{if(db?.open) db.close();rmSync(dir,{recursive:true,force:true});});
  let service=start();
  const chat=randomUUID(), studio=randomUUID(), newer=randomUUID();
  db.prepare('INSERT INTO maiim_chat_media VALUES(?,?,?,?,?,?,?)')
    .run('account_a','sender','op','digest',chat,time+week,'message');
  const put=db.prepare('INSERT INTO studio_files VALUES(?,?,?,?,?,?)');
  put.run(studio,'account_b','owner','{}',1,time+week);
  put.run(newer,'account_b','owner','{}',1,time+week+86400000);
  time+=week-1;
  await service.cleanupChatFiles();
  assert.equal(calls.length,0);
  time++;
  service.cleanup(); // Other maintenance may retire the routing rows first.
  await Promise.all([service.cleanupChatFiles(),service.cleanupChatFiles()]);
  assert.deepEqual(calls.sort(),[['account_a',chat],['account_b',studio]]);
  assert.equal(db.prepare('SELECT count(*) n FROM maiim_chat_media').get().n,0);
  assert.deepEqual(db.prepare('SELECT id FROM studio_files').all(),[{id:newer}]);
  db.close();
  service=start();
  fail=false;
  time+=3600000;
  calls.length=0;
  await service.cleanupChatFiles();
  await service.cleanupChatFiles();
  assert.deepEqual(calls.sort(),[['account_a',chat],['account_b',studio]]);
});

test('existing completed Session files expire after seven days, with signed URLs bounded and drive untouched',async t=>{
  const db=openStore(':memory:');
  t.after(()=>db.close());
  let time=1700000000000;
  const owner={user_id:'user-id',account_id:'account_a'};
  db.prepare('INSERT INTO users(id,account_id,im_user_id,created_at,updated_at) VALUES(?,?,?,?,?)')
    .run(owner.user_id,owner.account_id,'human',time,time);
  const id=randomUUID(), key='session-attachments/account_a/2026-12-29/'+id+'.jpg';
  const personal=key.replace('session-attachments/','cloud-drive/');
  const fields='id,owner_user_id,name,object_key,size_bytes,content_type,status,created_at,upload_expires_at,ready_at,upload_id';
  const args=[id,owner.user_id,'image.jpg',key,42,'image/jpeg','ready',time-1000,time+week,time,'upload-id'];
  db.prepare('INSERT INTO session_attachments('+fields+',room_key) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)').run(...args,'mac:owned');
  args[3]=personal;
  db.prepare('INSERT INTO cloud_drive_videos('+fields+') VALUES(?,?,?,?,?,?,?,?,?,?,?)').run(...args);
  const reads=[], deleted=[];
  let exists=true;
  const sign=async(_,path,deadline)=>{reads.push([path,deadline]);return 'https://oss.example/original';};
  const service=createCloudDriveService({db,mode:'session',now:()=>time,
    signRead:sign,signThumbnail:sign,listUploads:async()=>[],abortUpload:async()=>{},
    deleteObject:async(_,path)=>deleted.push(path),verifyObject:async()=>({exists})});
  const get=path=>service.handle('GET','/v1/session-attachments'+path,{},owner);
  const read=()=>get('/'+id+'/play-link');
  time+=week-2000;
  await service.sweep();
  assert.equal(deleted.length,0);
  assert.equal((await read()).body.read_expires_in,2);
  assert.deepEqual(reads,[[key,time+2000]]);
  time+=2000;
  assert.notEqual((await read()).statusCode,200);
  assert.equal((await get('')).body.videos.length,0);
  await service.sweep();
  assert.deepEqual(deleted,[key]);
  assert.equal(db.prepare('SELECT cleanup_pending FROM session_attachments').get().cleanup_pending,1);
  exists=false;
  time+=3600001;
  await service.sweep();
  assert.deepEqual(deleted,[key,key]);
  assert.equal(db.prepare('SELECT count(*) n FROM session_attachments').get().n,0);
  assert.equal(db.prepare('SELECT object_key FROM cloud_drive_videos').get().object_key,personal);
});

test('sent and abandoned uploads retire through the private signer even when all clients go quiet',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  let time=1800000000000;
  const calls=[];
  const storage=require('./storage-signer-client').studioStorageFromEnv({
    MAICHAT_CLOUD_DRIVE_ENABLED:'1',MAICHAT_CLOUD_DRIVE_INTERNAL_KEY:'test'.repeat(9)
  },async(url,options)=>{
    const action=new URL(url).pathname.split('/').at(-1);
    const body=JSON.parse(options.body);
    calls.push({action,...body});
    return {status:200,json:async()=>({verified:true,deleted:true,read_url:'https://oss.example/download'})};
  });
  const service=createSessionSyncService({db,now:()=>time,
    authorize:async({user})=>({accountId:user,imUserId:user,loginSessionId:user,slot:'mac'}),
    chat:{friendAccess:async()=>true,storage}});
  const call=(user,op,body)=>service.handle({method:'POST',path:'/v1/session-sync/im/'+op,headers:{user},body});
  const record={operation:'test',receiver:'bob',kind:'file',content:'see attached',
    attachment:{kind:'file',name:'sample.txt',size:4,sha256:'a'.repeat(64)}};
  const {file_id}=(await call('alice','upload',record)).body;
  const abandoned=(await call('alice','upload',{...record,operation:'abandoned'})).body.file_id;
  assert.ok(file_id && abandoned);
  assert.equal((await call('alice','send',{...record,file_id})).statusCode,200);
  time+=3600000;
  await service.cleanupChatFiles();
  const removals=()=>calls.filter(c=>c.action==='studio-delete').map(c=>c.object_key);
  assert.deepEqual(removals(),['studio-mail/alice/'+abandoned+'.bin']);
  time+=week-3600000-2000;
  assert.equal((await call('bob','download',{file_id})).statusCode,200);
  assert.equal(calls.at(-1).expires_at,time+2000);
  time+=2000;
  await service.cleanupChatFiles();
  assert.deepEqual(removals(),['studio-mail/alice/'+abandoned+'.bin','studio-mail/alice/'+file_id+'.bin']);
  assert.notEqual((await call('bob','download',{file_id})).statusCode,200);
});

test('maintenance recovers existing rows at startup without a login or message',async t=>{
  const http=require('node:http');
  const {once}=require('node:events');
  const dir=mkdtempSync(join(tmpdir(),'chat-expiry-'));
  const file=join(dir,'sync.db'), id=randomUUID();
  const db=openSessionSyncStore(file);
  createSessionSyncService({db,authorize:async()=>null,studio:{authorize:async()=>null}});
  db.prepare('INSERT INTO studio_files VALUES(?,?,?,?,?,?)').run(id,'alice','owner','{}',4,1);
  db.close();
  const calls=[];
  const media=http.createServer(async(req,res)=>{
    let raw='';
    for await (const chunk of req) raw+=chunk;
    calls.push([req.url,JSON.parse(raw)]);
    res.end(JSON.stringify({deleted:true}));
  });
  media.listen(0,'127.0.0.1');
  await once(media,'listening');
  const probe=http.createServer().listen(0,'127.0.0.1');
  await once(probe,'listening');
  const port=probe.address().port;
  await new Promise(resolve=>probe.close(resolve));
  const server=require('./session-sync-server').start({
    MAICHAT_STUDIO_ENABLED:'1',MAICHAT_CLOUD_DRIVE_ENABLED:'1',
    MAICHAT_SESSION_SYNC_DB_PATH:file,MAICHAT_SESSION_SYNC_PORT:String(port),
    MAICHAT_MEDIA_PORT:String(media.address().port),MAICHAT_CLOUD_DRIVE_INTERNAL_KEY:'x'.repeat(40)
  });
  t.after(async()=>{
    await new Promise(resolve=>server.close(resolve));
    await new Promise(resolve=>media.close(resolve));
    rmSync(dir,{recursive:true,force:true});
  });
  for (let i=0;i<100&&!calls.length;i++) await new Promise(r=>setTimeout(r,10));
  assert.deepEqual(calls,[['/cloud-drive/studio-delete',
    {account_id:'alice',object_key:'studio-mail/alice/'+id+'.bin'}]]);
});
