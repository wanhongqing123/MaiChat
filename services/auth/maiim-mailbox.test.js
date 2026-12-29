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
  const publish=(text,extra)=>mail.publish(route,[row(text,{turnId:text,...extra})],[],{through:1},
    {id:text,turnId:text,sessionId:route[3],kind:'result',state:'completed'});
  return {reopen,read,id,viewer,publish,now,get mail(){return mail;},get db(){return db;},advance:ms=>{time+=ms;mail.cleanup();}};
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

test('alerts coalesce only in their own room, preserving the other room and a new epoch',async t=>{
  const f=fixture(t);
  f.db.prepare(`INSERT INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen)
    VALUES('account','ios_phone','phone','handset','device',?)`).run(f.now());
  const summaries=[];
  const push=sessionPush(f.db,{mode:'sandbox',send:async(_,s)=>{summaries.push(s);return 200;},close(){}},f.now);
  t.after(()=>push.close());
  push.bind(f.viewer,f.id,{enabled:true,mode:'sandbox',token:randomBytes(32).toString('hex')});
  for(const [id,epoch] of [['alpha','one'],['beta','one'],['alpha','two']]) {
    const route=['account','mac','owner',id,epoch];
    f.mail.follow(route,f.viewer.slot,f.id,{});
    f.mail.publish(route,['first','second'].map(key=>({id:key,turnId:'t',role:'assistant',
      parts:[{kind:'text',text:'private reply'}]})),[],{through:1},
      {kind:'result',id:'t',turnId:'t',sessionId:id,state:'completed'});
  }
  f.advance(4000);
  for(let tick=0;tick<4;tick++) await push.tick();
  assert.equal(summaries.length,3);
  assert.equal(new Set(summaries.map(s=>s.room)).size,3);
  for(const s of summaries) {
    assert.deepEqual(Object.keys(s),['room']);
    assert.match(s.room,/^[a-f0-9]{64}$/);
  }
});

for (const change of ['token','login','heartbeat']) {
  test('pending Session notification follows the current registration after '+change,async t=>{
    const f=fixture(t);
    f.db.prepare(`INSERT INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen)
      VALUES('account','ios_phone','phone','handset','device',?)`).run(f.now());
    const registration={enabled:true,mode:'sandbox',token:randomBytes(32).toString('hex')};
    let finish,posted=0;
    const push=sessionPush(f.db,{mode:'sandbox',close(){},send(token){
      ++posted;
      if (posted===1) return new Promise(resolve=>{finish=resolve;});
      assert.ok(token===registration.token);
      return 200;
    }},f.now);
    t.after(()=>push.close());
    push.bind(f.viewer,f.id,registration);
    f.read();
    f.publish('background');
    f.advance(3500);
    const first=push.tick();
    assert.equal(posted,1);
    if (change==='token') registration.token=randomBytes(32).toString('hex');
    if (change==='login') {
      f.viewer.loginSessionId='next';
      f.db.prepare("UPDATE sync_devices SET login_session_id='next' WHERE slot='ios_phone'").run();
    }
    push.bind(f.viewer,f.id,registration);
    // A late success or rejection belongs to the outgoing registration.
    finish(change==='token'?200:change==='login'?410:503);
    await first;
    await push.tick();
    if (change==='heartbeat') {
      assert.equal(posted,1);
      f.advance(60000);
      await push.tick();
    }
    assert.equal(posted,2);
    await push.tick();
    assert.equal(posted,2);
    assert.equal(f.read().messages.length,1);
  });
}


test('Creator alerts only for completed assistant turns and deduplicates a separate terminal event',async t=>{
  const f=fixture(t);
  f.db.prepare('INSERT INTO sync_devices(account_id,slot,login_session_id,device_id,name,last_seen) VALUES(?,?,?,?,?,?)')
    .run('account','ios_phone','phone','device','fixture',f.now());
  const sends=[];
  const push=sessionPush(f.db,{mode:'sandbox',close(){},async send(_,s){ sends.push(s);return 200; }},f.now);
  t.after(()=>push.close());
  push.bind(f.viewer,f.id,{enabled:true,mode:'sandbox',token:randomBytes(32).toString('hex')});
  f.read();
  const route=['account','mac','owner','room','epoch'];
  const publish=(turn,parts,state,extra={})=>{
    const row={id:'r'+turn,turnId:turn,role:'assistant',parts,...extra};
    const end=state && {kind:'result',id:turn,turnId:turn,sessionId:'room',state};
    return f.mail.publish(route,parts?[row]:[],[],{through:1},end).get(f.viewer.slot);
  };
  const text=[{kind:'text',text:'owned'}];
  publish('progress',text);
  publish('failed',text,'error');
  publish('cancel',text,'canceled');
  publish('tool',[{kind:'tool'}],'completed');
  publish('file',[{kind:'file'}],'completed');
  publish('partial',text,'completed',{active:true});
  publish('commentary',text,'completed',{phase:'commentary'});
  publish('human',text,'completed',{role:'user'});
  publish('missing',null,'completed');
  f.advance(4000); await push.tick();
  assert.equal(sends.length,0);
  publish('answer',text);
  assert.equal(publish('answer',null,'completed').finalReply,true);
  f.advance(4000); await push.tick();
  assert.equal(sends.length,1);
  assert.equal(publish('answer',text,'completed').finalReply,false);
  f.advance(4000); await push.tick();
  assert.equal(sends.length,1);
});

test('seven-day room history is independent of ACK, paginated, silent and generation scoped',t=>{
  const f=fixture(t), route=['account','mac','owner','room','epoch'];
  f.read();
  for(let i=0;i<24;i++) f.publish('text'+i,{id:'m'+i});
  f.publish('draft',{id:'draft',active:true});
  f.mail.publish(route,[],['m2']);
  for(let page=f.read();page.receipts.length;page=f.read({received:page.receipts,next:true})) {}
  f.reopen();
  const fresh='fresh-installation';
  const page=f.read({history:1},fresh);
  assert.equal(page.messages.length,20);
  assert.equal(page.more,true);
  const last=f.read({received:page.receipts,next:true,history:1,historyAfter:page.historyAfter},fresh);
  assert.equal(last.messages.length,3);
  assert.equal(last.more,false);
  assert.ok(!page.messages.concat(last.messages).some(row=>row.id==='m2'));
  assert.equal(f.db.prepare('SELECT count(*) FROM maiim_pending WHERE viewer=? AND alert<>0').pluck().get(fresh),0);
  assert.deepEqual(f.mail.follow([...route.slice(0,4),'new'],'tablet','other',{history:1}).messages,[]);
  f.advance(7*86400000);
  assert.deepEqual(f.read({history:1},'late').messages,[]);
});

test('retries cannot extend history, and explicit deletion revokes all copies',t=>{
  const f=fixture(t);
  f.publish('original');
  f.advance(6*86400000);
  f.publish('original');
  assert.equal(f.read({history:1},'early').messages.length,1);
  f.advance(86400000);
  assert.equal(f.read({history:1},'late').messages.length,0);
  f.publish('fresh',{id:'fresh'});
  f.mail.revoke(['account','mac','owner','room','epoch']);
  assert.equal(f.read({history:1},'after').messages.length,0);
});
