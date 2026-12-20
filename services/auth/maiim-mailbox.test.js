'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {randomBytes}=require('node:crypto');
const {join}=require('node:path');
const {tmpdir}=require('node:os');
const {mkdtempSync,rmSync}=require('node:fs');
const {openSessionSyncStore}=require('./session-sync-store');
const {createMailbox}=require('./maiim-mailbox');
const {sessionPush,appleProvider}=require('./maiim-push');

function fixture(t) {
  const path=mkdtempSync(join(tmpdir(),'maiim-durable-'));
  let db,mail,time=1800000000000;
  const now=()=>time;
  const reopen=()=>{
    db?.close();
    db=openSessionSyncStore(join(path,'store'));
    mail=createMailbox(db,now);
  };
  reopen();
  t.after(()=>{db.close();rmSync(path,{recursive:true,force:true});});
  const route=['account','mac','owner','room','epoch'];
  const viewer={accountId:'account',slot:'ios_phone',loginSessionId:'phone'};
  const id=mail.viewer(viewer,{device_id:'handset'});
  const read=(body={},target=id)=>mail.follow(route,viewer.slot,target,body);
  const row=(text,extra={})=>({id:'reply',role:'assistant',parts:[{kind:'text',text}],...extra});
  const publish=(text,extra)=>mail.publish(route,[row(text,extra)],[],{through:1});
  return {reopen,read,id,viewer,publish,now,get db(){return db;},advance:ms=>{time+=ms;mail.cleanup();}};
}

test('subscribed devices alone recover committed rows across relay restart; stale ACKs cannot remove edits',t=>{
  const f=fixture(t);
  f.publish('before first open');
  assert.equal(f.read().messages.length,0);
  f.publish('unfinished',{active:true});
  assert.equal(f.read().messages.length,0);
  f.publish('complete');
  const first=f.read();
  assert.equal(first.messages.length,1);
  f.publish('corrected');
  f.read({received:first.receipts});
  f.reopen();
  const latest=f.read();
  assert.equal(latest.messages[0].parts[0].text,'corrected');
  f.read({received:latest.receipts},'another-installation');
  assert.equal(f.read().messages.length,1);
  f.read({received:latest.receipts});
  assert.equal(f.read().messages.length,0);
  f.publish('expires');
  assert.equal(f.read().messages.length,1);
  f.advance(7*86400000);
  assert.equal(f.read().messages.length,0);
  assert.equal(f.db.prepare('SELECT count(*) FROM sync_room_messages').pluck().get(),0);
});

test('notification delay allows local ACK, push never acknowledges mail, disabled devices remain silent',async t=>{
  const f=fixture(t);
  assert.equal(appleProvider({}),null);
  assert.throws(()=>appleProvider({MAIIM_APNS_ENV:'production'}));
  f.db.prepare(`INSERT INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen)
    VALUES('account','ios_phone','phone','handset','device',?)`).run(f.now());
  let posted=0;
  const push=sessionPush(f.db,{mode:'sandbox',send:async()=>{++posted;return 200;},close(){}},f.now);
  const registration={enabled:true,mode:'sandbox',token:randomBytes(32).toString('hex')};
  push.bind(f.viewer,f.id,registration);
  f.read();
  f.publish('foreground');
  await push.tick();
  f.read({received:f.read().receipts});
  f.advance(3500);
  await push.tick();
  assert.equal(posted,0);
  f.publish('background');
  f.advance(3500);
  await push.tick();
  await push.tick();
  assert.equal(posted,1);
  assert.equal(f.read().messages.length,1);
  push.bind(f.viewer,f.id,{enabled:false});
  f.publish('muted');
  f.advance(3500);
  await push.tick();
  assert.equal(posted,1);
  push.close();
});
