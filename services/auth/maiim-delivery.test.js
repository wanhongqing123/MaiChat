// Exercise the durable store independent of either network protocol. Reopen
// the real file between page scan and retry to avoid in-memory-only coverage.
'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {mkdtempSync,rmSync}=require('node:fs');
const {tmpdir}=require('node:os');
const {join}=require('node:path');
const {openStore}=require('./store');
const {installDelivery,deliveryQueue}=require('./maiim-delivery');
const {createStudioMaiIM}=require('./studio-maiim');

function fixture(t) {
  const root=mkdtempSync(join(tmpdir(),'maiim-inbox-'));
  let db;
  const open=()=>{
    db?.close();
    db=openStore(join(root,'local.sqlite'));
    db.exec("INSERT OR IGNORE INTO users(id,im_user_id,created_at,updated_at) VALUES('owner','human',1,1)");
    return db;
  };
  t.after(()=>{db?.close();rmSync(root,{recursive:true,force:true});});
  return open;
}

test('delivery scan survives cold restart, sparse confirmations and a newer revision',t=>{
  const open=fixture(t);
  let now=1000;
  const start=()=>{
    const db=open();
    installDelivery(db,{fanout:true});
    return deliveryQueue(db,()=>now,{fanout:true});
  };
  let queue=start();
  const scope={account:'owner',viewer:'target',receiver:'login:a'};
  const put=(id,revision)=>queue.publish({...scope,room:'r',message:String(id),payload:'{}',revision,expires:20000});
  const ids=Array.from({length:33},(_,n)=>put(n+1,1));
  const page=queue.page(scope,{limit:32});
  assert.equal(page.next,ids[31]);
  assert.equal(queue.page(scope,{after:page.next,limit:32}).rows[0].receipt,ids[32]);
  queue.confirm(scope,[ids[0]],3000);
  queue.confirm(scope,ids.slice(1));
  queue.confirm(scope,[ids[2]],1000); // Delayed failure may not undo a commit.
  queue=start();
  assert.deepEqual(queue.page(scope,{limit:32}).rows,[]);
  now+=3001;
  assert.deepEqual(queue.page(scope,{limit:32}).rows.map(m=>m.receipt),[ids[0]]);
  const newest=put(1,2);
  queue.confirm(scope,[ids[0]]);
  assert.deepEqual(queue.page(scope,{limit:32}).rows.map(m=>m.receipt),[newest]);
  queue.confirm(scope,[newest]);
  assert.equal(queue.page(scope,{limit:32}).rows.length,0);
  assert.equal(queue.page({...scope,receiver:'login:b'},{limit:32}).rows.length,32);
  now=20001;
  queue.cleanup();
  assert.equal(queue.page({...scope,receiver:'login:b'},{limit:32}).rows.length,0);
});

test('legacy receipt survives cutover, unversioned commands are never replayed',t=>{
  const open=fixture(t);
  const db=open();
  db.exec(`CREATE TABLE studio_requests(id TEXT PRIMARY KEY);
    CREATE TABLE studio_devices(owner TEXT,device TEXT,im TEXT,app TEXT,expires INTEGER);
    CREATE TABLE studio_mail(seq INTEGER PRIMARY KEY,id TEXT,owner TEXT,source TEXT,dest TEXT,
      sender TEXT,message TEXT,payload TEXT,expires INTEGER);
    CREATE TABLE studio_ack(id TEXT,receiver TEXT);
    INSERT INTO studio_ack VALUES('delivered','login:first');`);
  const frame={ns:'maistudio.session',v:1,kind:'input',id:'op1',text:'test',
    from:{device:'owner',session:'inbox'},to:{device:'pc',session:'work'}};
  db.prepare("INSERT INTO studio_mail VALUES(1,'delivered','owner','owner','pc','human','op1',?,5000)")
    .run(JSON.stringify({frame}));
  db.prepare("UPDATE users SET account_id='mapped' WHERE id='owner'").run();
  const {importReceipts}=require('./migrate-studio-receipts');
  const next=require('./session-sync-store').openSessionSyncStore(':memory:');
  t.after(()=>next.close());
  const phone={account:'mapped',device:'owner',sender:'human',receiver:'login:first',expires:5000};
  const relay=createStudioMaiIM({db:next,now:()=>1000,json:(status,body)=>({status,body}),authorize:async()=>phone});
  assert.equal(importReceipts(db,next,1000),1);
  assert.equal(importReceipts(db,next,1000),0);
  assert.equal(db.prepare('SELECT count(*) n FROM studio_mail').get().n,1);
  assert.equal(next.prepare('SELECT count(*) n FROM maiim_pending').get().n,1);
  assert.equal(next.prepare('SELECT count(*) n FROM maiim_delivery_marks').get().n,1);
  assert.equal(next.prepare('SELECT viewer FROM maiim_pending').get().viewer,'retired:delivered');
  return relay.handle('send',{frame},phone).then(result=>{
    assert.equal(result.body.id,'delivered');
    assert.equal(next.prepare('SELECT count(*) n FROM maiim_pending').get().n,1);
  });
});
