'use strict';

const assert = require('node:assert/strict');
const test = require('node:test');
const { mkdtempSync, rmSync } = require('node:fs');
const { join } = require('node:path');
const { tmpdir } = require('node:os');
const { openSessionSyncStore } = require('./session-sync-store');
const { createSessionSyncService } = require('./session-sync-service');

const target = { to_slot: 'windows', to_login_session_id: 'desktop', session_id: 'room' };
const command = { ...target, request_id:'intent1', text:'A short message' };
const result = { ok: true, user_message_id: 'msg_1', turnId: 'turn_1' };
const receipt = { from_slot: 'ios_phone', from_login_session_id: 'phone', session_id: 'room',
  request_id: 'intent1', result };
const room = { id: 'room', title: 'Old session', updated_at: 1 };

async function fixture(t, persistent = false) {
  const dir = mkdtempSync(join(tmpdir(), 'maiim-'));
  const file = persistent ? join(dir, 'db') : ':memory:';
  let now = 1800000000000, db, service;
  const principals = {
    phone: ['alice', 'ios_phone'], desktop: ['alice', 'windows'], mac: ['alice', 'mac'],
    other: ['bob', 'ios_phone'], replacement: ['alice', 'windows'], newPhone: ['alice', 'ios_phone']
  };
  const principal = key => ({ accountId: principals[key][0], slot: principals[key][1], loginSessionId: key });
  function restart() {
    if (db) db.close();
    db = openSessionSyncStore(file);
    service = createSessionSyncService({db, now: () => now, authorize: async h => principal(h.key)});
  }
  restart();
  t.after(() => { db.close(); rmSync(dir, {recursive: true, force: true}); });
  const call = (key, op, body = {}) => service.handle({headers: {key}, body,
    method: ['sessions','poll'].includes(op) ? 'GET' : 'POST', path: '/v1/session-sync/' + op});
  const presence = (key, sessions = [], enabled = true) => call(key, 'presence', {
    device_id: 'device-' + key, name: key, sessions, ...(enabled ? {maiim_version: 1} : {})});
  await presence('phone');
  const ready = await presence('desktop', [room]);
  assert.equal(ready.body.maiim_version, 1);
  const epoch = async () => (await call('phone', 'sessions')).body.sessions.find(s => s.id === 'room')?.session_epoch;
  const session_epoch = await epoch();
  assert.ok(session_epoch);
  return {call, presence, epoch, restart, observe: key => service.observe(principal(key)), advance: ms => { now += ms; },
    legacyHistory: async () => (await service.handle({method:'GET',headers:{key:'phone'},
      path:'/v1/session-sync/history?owner_slot=windows&session_id=room&limit=8'})).body,
    disconnect: key => service.markDisconnected(principal(key)),
    submit: (extra = {}) => call('phone', 'session.submit', {...command, session_epoch, ...extra}),
    complete: (extra = {}, key = 'desktop') => call(key, 'session.commit', {...receipt, session_epoch, input_id:1, ...extra}),
    query: (key = 'phone', ids = ['intent1']) => call(key, 'session.query',
      {...target, session_epoch, request_ids: ids}),
    session_epoch, get db() {return db;} };
}

test('accept, owner commit and receipt lookup survive a dropped connection and restart', async t => {
  const f = await fixture(t, true);
  const sent = await f.submit();
  assert.equal(sent.statusCode, 200);
  assert.equal(sent.body.state, 'accepted');
  const [item] = (await f.call('desktop','poll')).body.messages;
  assert.equal(item.session_epoch, f.session_epoch);
  assert.equal(item.to_login_session_id, target.to_login_session_id);
  assert.equal(item.kind,'session.input');
  assert.deepEqual(item.payload, {request_id:command.request_id,text:command.text});
  await f.call('desktop','ack',{ids:[item.id]});
  assert.equal(f.db.prepare('SELECT acked_at FROM sync_envelopes WHERE id=?').pluck().get(item.id),null);
  f.disconnect('phone');
  assert.equal((await f.complete()).body.state, 'received');
  assert.equal((await f.complete()).body.duplicate, true);
  assert.equal((await f.complete({result: {ok:false}})).statusCode, 409);
  f.restart();
  await f.presence('desktop', [room]); await f.presence('phone');
  assert.equal(await f.epoch(), f.session_epoch);
  const rows = (await f.query('phone', ['intent1', 'lost'])).body.receipts;
  assert.deepEqual(rows[0].result, result);
  assert.equal(rows[0].state, 'received');
  assert.equal(rows[1].state, 'unknown');
  const retry = await f.submit();
  assert.equal(retry.body.duplicate, true);
  assert.equal(retry.body.id, sent.body.id);
  assert.deepEqual(retry.body.result, result);
  assert.deepEqual((await f.call('desktop','poll')).body.messages, []);
  assert.equal(f.db.prepare("SELECT COUNT(*) FROM sync_envelopes WHERE kind='session.input'").pluck().get(),1);
});

test('full publication mailbox leaves a reserved route for the original owner result', async t => {
  const f = await fixture(t);
  for (let n=0; n<1000; n++) {
    const write = await f.call('desktop','publish',{session_id:'room', messages:[
      {id:'one', role:'assistant', parts:[{id:'part',kind:'text',text:'progress '+n}]}]});
    assert.equal(write.statusCode,200);
  }
  assert.equal(f.db.prepare('SELECT COUNT(*) FROM sync_envelopes WHERE publication=1').pluck().get(), 1000);
  const input = (await f.submit()).body;
  assert.equal(input.state,'accepted');
  await f.call('desktop','poll');
  assert.equal((await f.complete({input_id:input.id})).statusCode,200);
  const batch = (await f.call('phone','poll')).body.messages;
  assert.equal(batch.length,8);
  assert.equal(batch[0].kind,'session.receipt');
  assert.deepEqual(batch[0].payload, {request_id:'intent1',session_epoch:f.session_epoch,state:'received',result});
  await f.call('phone','ack',{ids:[batch[0].id]});
  assert.deepEqual((await f.query()).body.receipts[0].result,result);
});

test('a receipt is bound to its exact sender, owner, content, room incarnation and request', async t => {
  const f = await fixture(t);
  await f.presence('other'); await f.presence('mac');
  await f.submit();
  assert.equal((await f.submit({text:'changed'})).statusCode,409);
  assert.notEqual((await f.complete()).statusCode,200);
  await f.call('desktop','poll');
  assert.notEqual((await f.complete({},'mac')).statusCode,200);
  assert.notEqual((await f.complete({input_id:99})).statusCode,200);
  assert.notEqual((await f.complete({request_id:'fake'})).statusCode,200);
  assert.notEqual((await f.complete({result:{ok:true}})).statusCode,200);
  assert.equal((await f.query()).body.receipts[0].state,'accepted');
  assert.equal((await f.complete({result:{ok:false}})).body.state,'rejected');
  assert.equal((await f.query('mac')).body.receipts[0].state,'unknown');
  assert.notEqual((await f.query('other')).statusCode,200);
  await f.call('desktop','room-delete',{session_id:'room'});
  await f.presence('desktop',[room]);
  assert.notEqual(await f.epoch(), f.session_epoch);
  assert.notEqual((await f.query()).statusCode,200);
  assert.notEqual((await f.submit()).statusCode,200);
  assert.equal((await f.call('phone','poll')).body.messages.length,0);
});

test('changing the login or installation revokes both directions including unacked notices', async t => {
  const f = await fixture(t);
  await f.submit();
  await f.call('desktop','poll');
  await f.complete();
  await f.presence('newPhone');
  assert.equal((await f.query()).statusCode,409);
  assert.equal((await f.query('newPhone')).body.receipts[0].state,'unknown');
  assert.deepEqual((await f.call('newPhone','poll')).body.messages,[]);
  assert.equal((await f.complete()).statusCode,409);
  await f.presence('replacement',[room]);
  assert.notEqual(await f.epoch(),f.session_epoch);
  assert.equal((await f.query('newPhone')).statusCode,409);
  const first = await f.epoch();
  await f.call('replacement','presence',{device_id:'changed',name:'new',maiim_version:1,sessions:[room]});
  assert.notEqual(await f.epoch(),first);
});

test('expired input stays unknown, cannot be re-executed, and ages out of the ledger', async t => {
  const f = await fixture(t);
  await f.submit();
  await f.call('desktop','poll');
  f.advance(600001);
  await f.presence('desktop',[room]);
  assert.equal((await f.complete()).statusCode,409);
  assert.equal((await f.query()).body.receipts[0].state,'unknown');
  assert.equal((await f.submit()).body.duplicate,true);
  assert.deepEqual((await f.call('desktop','poll')).body.messages,[]);
  f.advance(30*86400000);
  await f.presence('phone');
  assert.equal(f.db.prepare('SELECT COUNT(*) FROM maiim_session_receipts').pluck().get(),0);
});

test('only native opted-in rooms accept bounded text and scoped batch queries', async t => {
  const f = await fixture(t);
  for (const extra of [{action:'stop'}, {attachments:[]}, {text:' '}, {text:'a'.repeat(16385)}])
    assert.equal((await f.submit(extra)).statusCode,400);
  assert.equal((await f.query('phone',[])).statusCode,400);
  assert.equal((await f.query('phone',Array(33).fill('a'))).statusCode,400);
  assert.equal(f.db.prepare('SELECT COUNT(*) FROM sync_envelopes').pluck().get(),0);
  await f.presence('desktop',[room],false);
  assert.equal(await f.epoch(),undefined);
  assert.equal((await f.submit()).statusCode,409);
  await f.presence('desktop',[{...room,id:'hcx_connector'}]);
  assert.equal((await f.call('phone','sessions')).body.sessions[0].session_epoch,undefined);
});

test('admission and completion roll back on write failure, retry emits one receipt', async t => {
  const f = await fixture(t);
  f.db.exec("CREATE TRIGGER fail_reserve BEFORE INSERT ON maiim_session_receipts BEGIN SELECT RAISE(ABORT,'reserve'); END");
  await assert.rejects(f.submit(),/reserve/);
  assert.equal(f.db.prepare('SELECT COUNT(*) FROM sync_envelopes').pluck().get(),0);
  f.db.exec('DROP TRIGGER fail_reserve');
  await f.submit();
  await f.call('desktop','poll');
  f.db.exec("CREATE TRIGGER fail_record BEFORE UPDATE ON maiim_session_receipts BEGIN SELECT RAISE(ABORT,'record'); END");
  await assert.rejects(f.complete(),/record/);
  assert.equal((await f.query()).body.receipts[0].state,'accepted');
  assert.deepEqual((await f.call('phone','poll')).body.messages,[]);
  f.db.exec('DROP TRIGGER fail_record');
  assert.equal((await f.complete()).body.state,'received');
  assert.equal((await f.call('phone','poll')).body.messages.length,1);
});

test('identical text with distinct IDs is independent and only ACK frees a reserved slot', async t => {
  const f = await fixture(t);
  for (let i=0; i<128; ++i)
    assert.equal((await f.submit({request_id:'r'+i})).body.state,'accepted');
  assert.equal((await f.submit()).statusCode,429);
  const batch = (await f.call('desktop','poll')).body.messages;
  assert.deepEqual(batch.map(e=>e.payload.request_id), Array.from({length:8},(_,i)=>'r'+i));
  assert.equal((await f.complete({request_id:'r0'})).body.state,'received');
  assert.equal((await f.submit()).statusCode,429);
  const [notice] = (await f.call('phone','poll')).body.messages;
  await f.call('phone','ack',{ids:[notice.id]});
  assert.equal((await f.submit()).body.state,'accepted');
});

test('a phone owner can reconnect to commit, but cannot carry an old input into a new login', async t => {
  const f = await fixture(t);
  const mobile = {...room, id:'phone_room'};
  await f.presence('phone',[mobile]);
  const catalog = (await f.call('desktop','sessions')).body.sessions;
  const owner = catalog.find(s=>s.id === mobile.id);
  const route = {to_slot:owner.device_slot, to_login_session_id:owner.login_session_id,
    session_id:owner.id, session_epoch:owner.session_epoch};
  const submit = request_id => f.call('desktop','session.submit',{...route,request_id,text:'phone input'});
  const commit = (item, key) => f.call(key,'session.commit',{
    input_id:item.id, session_id:item.session_id, session_epoch:item.session_epoch,
    request_id:item.payload.request_id, from_slot:item.from_slot,
    from_login_session_id:item.from_login_session_id, result
  });
  await submit('first');
  const [input] = (await f.call('phone','poll')).body.messages;
  assert.equal(input.to_login_session_id,owner.login_session_id);
  f.disconnect('phone');
  await f.presence('phone',[mobile]);
  assert.deepEqual((await f.call('phone','poll')).body.messages,[]);
  assert.equal((await commit(input,'phone')).body.state,'received');
  assert.equal((await commit(input,'phone')).body.duplicate,true);
  const notices = (await f.call('desktop','poll')).body.messages;
  assert.equal(notices.length,1);
  assert.equal(notices[0].payload.result.user_message_id,result.user_message_id);

  await submit('second');
  const [queued] = (await f.call('phone','poll')).body.messages;
  await f.presence('newPhone',[mobile]);
  for (const login of ['phone','newPhone']) assert.equal((await commit(queued,login)).statusCode,409);
  assert.equal((await submit('second')).statusCode,409);
  assert.deepEqual((await f.call('newPhone','poll')).body.messages,[]);
});

test('ordered attachment references and quotes bind to the same persistent input', async t => {
  const f = await fixture(t);
  const attachments = [1,2].map(n => ({attachment_id:'01234567-1234-1234-1234-12345678900'+n}));
  const input = {text:'',attachments,quoteMessageId:'msg_0'};
  assert.notEqual((await f.submit(input)).statusCode,200);
  await f.call('desktop','presence',{device_id:'device-desktop',name:'desktop',sessions:[room],
    maiim_version:1,maiim_parts:1});
  const [owner] = (await f.call('phone','sessions')).body.sessions;
  assert.equal(owner.maiim_parts,1);
  const submit = extra => f.submit({...input,session_epoch:owner.session_epoch,...extra});
  for (const invalid of [[{attachment_id:'/tmp/img'}],[{...attachments[0],path:'file'}],
      Array(11).fill(attachments[0]),[],[null]])
    assert.equal((await submit({attachments:invalid})).statusCode,400);
  assert.equal((await submit()).body.state,'accepted');
  assert.equal((await submit({attachments:[...attachments].reverse()})).statusCode,409);
  assert.equal((await submit({quoteMessageId:'msg_1'})).statusCode,409);
  f.advance(610000);
  const [envelope] = (await f.call('desktop','poll')).body.messages;
  assert.deepEqual(envelope.payload,{...input,request_id:'intent1'});
  assert.equal((await f.complete({session_epoch:owner.session_epoch})).body.state,'received');
  assert.equal((await submit()).body.duplicate,true);
  assert.deepEqual((await f.call('desktop','poll')).body.messages,[]);
});

test('incremental reads cover edits, deletions, lost pushes, mixed observers and expired snapshots', async t => {
  const f = await fixture(t,true);
  await f.presence('mac');
  const route = {owner_slot:'windows',owner_login:'desktop',session_id:'room',session_epoch:f.session_epoch};
  const read = (body={}) => f.call('phone','room.sync',{...route,...body});
  const publish = (messages,extra={})=>f.call('desktop','publish',{session_id:'room',messages,...extra});
  const message = (n,text='origin') => ({id:'msg_'+String(n).padStart(3,'0'),role:'assistant',
    parts:[{id:'body',kind:'text',text}]});
  const unsubscribe = f.observe('phone');
  const rows = Array.from({length:12},(_,n)=>message(n));
  assert.equal((await publish(rows)).body.published,12);
  const original = (await read()).body;
  assert.equal(original.messages.length,8);
  assert.equal(original.next_before,'msg_004');
  const older = (await read({before:original.next_before})).body;
  assert.equal(older.messages.length,4);
  assert.equal(older.next_before,'');
  assert.equal((await publish(rows)).body.published,0);
  const after = original.change_seq;
  assert.equal((await read({after})).body.mode,'unchanged');
  await publish([message(1,'edit'),message(9,'new')],{busy:true,turnId:'turn'});
  await publish([message(1,'final')],{session_epoch:f.session_epoch,removed_ids:['msg_009']});
  const delta = (await read({after})).body;
  assert.equal(delta.mode,'delta');
  assert.deepEqual(delta.messages,[message(1,'final')]);
  assert.deepEqual(delta.deleted,['msg_009']);
  assert.equal(delta.busy,true);
  assert.equal((await read({session_epoch:'stale'})).statusCode,409);
  assert.equal((await read({owner_login:'other'})).statusCode,409);
  assert.equal((await read({after:'-2'})).statusCode,400);
  assert.deepEqual((await f.call('phone','poll')).body.messages,[]);
  assert.ok((await f.call('mac','poll')).body.messages.length);
  // The old projection is never used as a second log. The recent window
  // and explicit reset can be rebuilt from one authoritative snapshot.
  for (let n=0;n<520;++n) await publish([message(1,'update'+n)]);
  assert.equal((await read({after})).body.mode,'reset');
  assert.equal(f.db.prepare('SELECT COUNT(*) FROM maiim_room_changes').pluck().get(),512);
  unsubscribe();
  f.restart();
  await f.presence('phone');
  await f.presence('desktop',[room]);
  assert.equal((await read({after})).body.mode,'reset');
  await f.call('desktop','room-delete',{session_id:'room'});
  assert.equal((await read()).statusCode,409);
  assert.equal(f.db.prepare('SELECT COUNT(*) FROM maiim_room_changes').pluck().get(),0);
});

test('shadow projection matches legacy pages after mixed writes and a missed wake', async t => {
  const f=await fixture(t);
  const target={owner_slot:'windows',owner_login:'desktop',session_id:'room',session_epoch:f.session_epoch};
  const read=async extra=>(await f.call('phone','room.sync',{...target,...extra})).body;
  let latest=await read({}), expected=new Map();
  const unsubscribe=f.observe('phone');
  for (let n=0;n<100;++n) {
    const message={id:'m'+String((n*11)%30).padStart(3,'0'),role:'assistant',
      parts:[{id:'p',kind:'text',text:String(n)}]};
    const write=await f.call('desktop','publish',{session_id:'room',messages:[message],
      busy:n%4!==0,turnId:n%4===0?'':'turn'});
    assert.equal(write.statusCode,200);
    expected.set(message.id,message);
    if (n%4!==3) continue;
    const delta=await read({after:latest.change_seq});
    assert.equal(delta.mode,'delta');
    assert.equal(delta.after,latest.change_seq);
    const merged=new Map(latest.messages.map(m=>[m.id,m]));
    for (const row of delta.messages) merged.set(row.id,row);
    const sorted=rows=>[...rows.values()].sort((a,b)=>b.id.localeCompare(a.id)).slice(0,8);
    latest={...delta,messages:sorted(merged)};
    const current=await read({});
    assert.deepEqual(latest.messages,sorted(expected));
    assert.deepEqual(latest.messages,current.messages);
    assert.equal(latest.busy,current.busy);
    assert.equal(latest.change_seq,current.change_seq);
    const legacy=await f.legacyHistory();
    assert.deepEqual(latest.messages,legacy.messages);
    assert.equal(latest.turnId,legacy.turnId);
  }
  unsubscribe();
});
