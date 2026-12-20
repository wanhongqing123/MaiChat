'use strict';

const assert = require('node:assert/strict');
const { mkdtempSync, rmSync } = require('node:fs');
const { tmpdir } = require('node:os');
const { join } = require('node:path');
const test = require('node:test');
const Database = require('better-sqlite3');
const { openSessionSyncStore } = require('./session-sync-store');
const { main } = require('./purge-session-sync-account');

test('account deletion purges persisted Session room messages and state', () => {
  const directory = mkdtempSync(join(tmpdir(), 'maichat-room-purge-'));
  const authPath = join(directory, 'auth.db');
  const syncPath = join(directory, 'sync.db');
  const requestId = 'aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa';
  const env = { MAICHAT_AUTH_DB_PATH: authPath,
    MAICHAT_SESSION_SYNC_DB_PATH: syncPath };
  const auth = new Database(authPath);
  const sync = openSessionSyncStore(syncPath);
  try {
    auth.exec(`CREATE TABLE account_deletion_requests (
      id TEXT PRIMARY KEY, account_id TEXT, status TEXT)`);
    auth.prepare(`INSERT INTO account_deletion_requests(id,account_id,status)
      VALUES(?,?,'pending')`).run(requestId, 'alice');
    sync.prepare(`INSERT INTO sync_room_messages(account_id,owner_slot,session_id,
      message_id,payload,payload_hash,updated_at) VALUES(?,?,?,?,?,?,?)`)
      .run('alice', 'mac', 'ses_1', 'msg_1', '{}', 'hash', 1);
    sync.prepare(`INSERT INTO sync_room_state(account_id,owner_slot,session_id,
      permissions,questions,updated_at) VALUES(?,?,?,?,?,?)`)
      .run('alice', 'mac', 'ses_1', '[]', '[]', 1);
    sync.exec(`INSERT INTO maiim_session_receipts
      (account_id,sender_slot,sender_login,sender_device,request_id,owner_slot,owner_login,
       session_id,epoch,envelope_id,content_hash,state,created_at,reserve_until)
      VALUES ('alice','mac','a','dev','r','windows','b','room','epoch',1,'hash','accepted',1,2)`);
    require('./maiim-handoff').createHandoff(sync);
    sync.exec(`INSERT INTO maiim_peer_checkout(account_id,sender,login,request,owner,owner_login,
      installation,origin,grant,wire_id,expires) VALUES('alice','mac','a','r','windows','b','dev','node','epoch',1,2)`);
    main([requestId], env);
    assert.equal(sync.prepare('SELECT COUNT(*) FROM maiim_session_receipts').pluck().get(),1);
    assert.equal(sync.prepare(`SELECT COUNT(*) AS count FROM sync_room_messages`).get().count, 1);
    main(['--execute', requestId], env);
    assert.equal(sync.prepare('SELECT COUNT(*) FROM maiim_peer_checkout').pluck().get(),0);
    assert.equal(sync.prepare('SELECT COUNT(*) FROM maiim_session_receipts').pluck().get(),0);
    assert.equal(sync.prepare(`SELECT COUNT(*) AS count FROM sync_room_messages`).get().count, 0);
    assert.equal(sync.prepare(`SELECT COUNT(*) AS count FROM sync_room_state`).get().count, 0);
    const routes=join(directory,'routes.db');
    const {createDirectory}=require('./maiim-directory');
    const registry=createDirectory(Date.now,routes);
    for (const account of ['alice','bob']) registry.handle('node','bind',{account,slot:'mac',previous:null,
      device:{device_slot:'mac',device_id:'device',login_session_id:'example'},sessions:[]});
    registry.close();
    main(['--execute',requestId],{...env,MAICHAT_SESSION_SYNC_DB_PATH:routes});
    const restored=createDirectory(Date.now,routes);
    try {
      assert.equal(restored.handle('node','view',{account:'alice'}).routes.length,0);
      assert.equal(restored.handle('node','view',{account:'bob'}).routes.length,1);
    } finally {restored.close();}
  } finally {
    sync.close();
    auth.close();
    rmSync(directory, { recursive: true, force: true });
  }
});
