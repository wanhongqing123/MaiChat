'use strict';

const fs = require('node:fs');
const path = require('node:path');
const Database = require('better-sqlite3');
const { installSessionReceipts } = require('./maiim-session');

function openSessionSyncStore(filename, {exclusive=false}={}) {
  if (filename !== ':memory:')
    fs.mkdirSync(path.dirname(filename), { recursive: true, mode: 0o700 });
  const db = new Database(filename, { timeout: 5000 });
  // A cluster ledger has one storage authority. Refuse live adoption of
  // another process's file; old standalone writers must be stopped first.
  if (exclusive) db.pragma('locking_mode = EXCLUSIVE');
  db.pragma('journal_mode = WAL');
  db.pragma('foreign_keys = ON');
  db.pragma('busy_timeout = 5000');
  db.exec(`
    CREATE TABLE IF NOT EXISTS sync_devices (
      account_id TEXT NOT NULL,
      slot TEXT NOT NULL,
      login_session_id TEXT NOT NULL,
      device_id TEXT NOT NULL,
      name TEXT NOT NULL,
      last_seen INTEGER NOT NULL,
      PRIMARY KEY(account_id, slot)
    );
    CREATE TABLE IF NOT EXISTS sync_sessions (
      account_id TEXT NOT NULL,
      slot TEXT NOT NULL,
      login_session_id TEXT NOT NULL,
      session_id TEXT NOT NULL,
      title TEXT NOT NULL,
      updated_at INTEGER NOT NULL,
      busy INTEGER NOT NULL DEFAULT 0,
      turn_id TEXT NOT NULL DEFAULT '',
      PRIMARY KEY(account_id, slot, session_id)
    );
    CREATE INDEX IF NOT EXISTS sync_sessions_account_updated
      ON sync_sessions(account_id, updated_at DESC);
    CREATE TABLE IF NOT EXISTS sync_envelopes (
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      account_id TEXT NOT NULL,
      to_slot TEXT NOT NULL,
      to_login_session_id TEXT NOT NULL,
      from_slot TEXT NOT NULL,
      from_login_session_id TEXT NOT NULL,
      client_message_id TEXT NOT NULL,
      session_id TEXT NOT NULL,
      kind TEXT NOT NULL,
      payload TEXT NOT NULL,
      created_at INTEGER NOT NULL,
      expires_at INTEGER NOT NULL,
      delivered_at INTEGER,
      publication INTEGER NOT NULL DEFAULT 0,
      acked_at INTEGER,
      UNIQUE(account_id, from_slot, from_login_session_id, client_message_id)
    );
    CREATE INDEX IF NOT EXISTS sync_envelopes_pending
      ON sync_envelopes(account_id, to_slot, to_login_session_id, acked_at, id);
    CREATE TABLE IF NOT EXISTS sync_message_receipts (
      account_id TEXT NOT NULL,
      from_slot TEXT NOT NULL,
      from_login_session_id TEXT NOT NULL,
      client_message_id TEXT NOT NULL,
      to_slot TEXT NOT NULL,
      to_login_session_id TEXT NOT NULL,
      session_id TEXT NOT NULL,
      kind TEXT NOT NULL,
      payload_hash TEXT NOT NULL,
      envelope_id INTEGER NOT NULL,
      created_at INTEGER NOT NULL,
      PRIMARY KEY(account_id, from_slot, from_login_session_id, client_message_id)
    );
    CREATE INDEX IF NOT EXISTS sync_message_receipts_age
      ON sync_message_receipts(created_at);
    CREATE TABLE IF NOT EXISTS sync_room_messages (
      account_id TEXT NOT NULL,
      owner_slot TEXT NOT NULL,
      session_id TEXT NOT NULL,
      message_id TEXT NOT NULL,
      payload TEXT NOT NULL,
      payload_hash TEXT NOT NULL,
      updated_at INTEGER NOT NULL,
      PRIMARY KEY(account_id, owner_slot, session_id, message_id)
    );
    CREATE INDEX IF NOT EXISTS sync_room_messages_page
      ON sync_room_messages(account_id, owner_slot, session_id, message_id DESC);
    -- Authorization metadata only. No message or tool bodies.
    CREATE TABLE IF NOT EXISTS maiim_image_grants (
      account_id TEXT NOT NULL, owner_slot TEXT NOT NULL, session_id TEXT NOT NULL,
      message_id TEXT NOT NULL, payload TEXT NOT NULL,
      PRIMARY KEY(account_id,owner_slot,session_id,message_id)
    );
    CREATE TABLE IF NOT EXISTS sync_room_state (
      account_id TEXT NOT NULL,
      owner_slot TEXT NOT NULL,
      session_id TEXT NOT NULL,
      permissions TEXT NOT NULL,
      questions TEXT NOT NULL,
      question_messages TEXT NOT NULL DEFAULT '[]',
      updated_at INTEGER NOT NULL,
      PRIMARY KEY(account_id, owner_slot, session_id)
    );
  `);
  const envelopeColumns = new Set(db.pragma('table_info(sync_envelopes)').map(row => row.name));
  if (!envelopeColumns.has('delivered_at'))
    db.exec('ALTER TABLE sync_envelopes ADD COLUMN delivered_at INTEGER');
  // Only the server's publish transaction marks background fragments.
  // Existing envelopes keep their previous FIFO treatment until drained.
  if (!envelopeColumns.has('publication'))
    db.exec('ALTER TABLE sync_envelopes ADD COLUMN publication INTEGER NOT NULL DEFAULT 0');
  db.exec(`CREATE INDEX IF NOT EXISTS sync_envelopes_delivery
    ON sync_envelopes(account_id, to_slot, to_login_session_id, publication, id)
    WHERE acked_at IS NULL;
    -- Both sides of cleanup's OR need an index. Otherwise a poll or send
    -- scans the payload pages of every other account before it can proceed.
    CREATE INDEX IF NOT EXISTS sync_envelopes_expiry ON sync_envelopes(expires_at);
    CREATE INDEX IF NOT EXISTS sync_envelopes_acked ON sync_envelopes(acked_at)
      WHERE acked_at IS NOT NULL;`);
  const sessionColumns = new Set(db.pragma('table_info(sync_sessions)').map(row => row.name));
  if (!sessionColumns.has('busy'))
    db.exec('ALTER TABLE sync_sessions ADD COLUMN busy INTEGER NOT NULL DEFAULT 0');
  // Runtime turn binding is control-plane metadata, not a persisted model request.
  if (!sessionColumns.has('turn_id'))
    db.exec("ALTER TABLE sync_sessions ADD COLUMN turn_id TEXT NOT NULL DEFAULT ''");
  // Child question projections are bounded room state; root history rows/cursors remain separate.
  const roomStateColumns = new Set(db.pragma('table_info(sync_room_state)').map(row => row.name));
  if (!roomStateColumns.has('question_messages'))
    db.exec("ALTER TABLE sync_room_state ADD COLUMN question_messages TEXT NOT NULL DEFAULT '[]'");
  require('./maiim-mailbox').installMailbox(db);
  installSessionReceipts(db);
  require('./maiim-history').installRoomHistory(db);
  resetSessionConnections(db);
  return db;
}

function resetSessionConnections(db) {
  // 进程重启后，旧心跳不能证明设备仍连着新进程；等待它重新上报。
  db.prepare('UPDATE sync_devices SET last_seen=0').run();
  // 未确认的事件可在新连接上立即重发；命令仍保持首次投递语义。
  db.prepare(`UPDATE sync_envelopes SET delivered_at=NULL
    WHERE kind IN ('event','session.receipt','session.result') AND acked_at IS NULL`).run();
}

module.exports = { openSessionSyncStore, resetSessionConnections };
