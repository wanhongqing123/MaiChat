// Operator-only removal of account-scoped Session sync rows.
'use strict';

const Database = require('better-sqlite3');

const TABLES = ['sync_envelopes', 'sync_message_receipts',
  'sync_sessions', 'sync_devices', 'sync_room_messages', 'sync_room_state'];

function main(args = process.argv.slice(2), env = process.env) {
  const execute = args[0] === '--execute';
  const requestId = execute ? args[1] : args[0];
  if (args.length !== (execute ? 2 : 1) ||
      !/^[0-9a-f-]{36}$/.test(requestId || '') ||
      !env.MAICHAT_AUTH_DB_PATH || !env.MAICHAT_SESSION_SYNC_DB_PATH)
    throw new Error('Use [--execute] <deletion-request-id> with both database paths');
  const auth = new Database(env.MAICHAT_AUTH_DB_PATH,
    { readonly: true, fileMustExist: true });
  let request;
  try {
    request = auth.prepare(`SELECT account_id FROM account_deletion_requests
      WHERE id=? AND status='pending'`).get(requestId);
  } finally { auth.close(); }
  if (!request?.account_id) throw new Error('Pending deletion request not found');
  const sync = new Database(env.MAICHAT_SESSION_SYNC_DB_PATH,
    { timeout: 5000, fileMustExist: true });
  try {
    sync.pragma('foreign_keys = ON');
    // The purge utility must also work before the additive MaiIM migration.
    const exists = sync.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?");
    // A preview directory is an independent store. Operational cleanup runs
    // against each stopped peer and its directory, never a live shared file.
    const tables = exists.get('maiim_routes') && !exists.get('sync_devices') ? ['maiim_routes'] :
      [...TABLES, ...['maiim_session_receipts','maiim_room_changes','maiim_image_grants','maiim_peer_checkout']
        .filter(name=>exists.get(name))];
    // Additive queue tables may not exist on a pre-upgrade database.
    for (const table of ['studio_public','studio_waiting','studio_directory','studio_catalog_build','maiim_followers','maiim_final','maiim_pending','maiim_push','maiim_chat_blocks','maiim_chat_clears','maiim_chat_profiles','maiim_chat_settings'])
      if (exists.get(table)) tables.push(table);
    const counts = Object.fromEntries(tables.map(table => [table,
      sync.prepare(`SELECT COUNT(*) AS count FROM ${table} WHERE account_id=?`)
        .get(request.account_id).count]));
    if (exists.get('studio_files'))
      counts.studio_files=sync.prepare('SELECT COUNT(*) n FROM studio_files WHERE owner=?').get(request.account_id).n;
    // Relay grants involve both account IDs. Include the relationship's
    // queued but not yet taken host inputs in the same operator transaction.
    const relay=exists.get('maiim_relay_requests') && exists.get('maiim_relay_grants');
    const affected='owner=@id OR peer_account=@id';
    const params={id:request.account_id};
    if (relay) for (const table of ['maiim_relay_grants','maiim_relay_requests'])
      counts[table]=sync.prepare(`SELECT COUNT(*) n FROM ${table} WHERE ${affected}`).get(params).n;
    if (execute) sync.transaction(() => {
      if (relay) {
        const operations=`SELECT input FROM maiim_relay_requests WHERE ${affected}`;
        const shares=`SELECT share FROM maiim_relay_grants WHERE ${affected}`;
        sync.prepare(`DELETE FROM sync_envelopes WHERE delivered_at IS NULL AND id IN (${operations})`).run(params);
        sync.prepare(`DELETE FROM maiim_pending WHERE (viewer='relay-control' AND room IN (${shares}))
          OR viewer IN (SELECT 'relay:'||share FROM maiim_relay_grants WHERE ${affected})`).run(params);
        sync.prepare(`DELETE FROM maiim_relay_requests WHERE ${affected}`).run(params);
        sync.prepare(`DELETE FROM maiim_relay_grants WHERE ${affected}`).run(params);
      }
      if (exists.get('studio_files')) sync.prepare('DELETE FROM studio_files WHERE owner=?').run(request.account_id);
      for (const table of tables)
        sync.prepare(`DELETE FROM ${table} WHERE account_id=?`).run(request.account_id);
    })();
    process.stdout.write(`${JSON.stringify({ request_id: requestId,
      account_id: request.account_id, execute, counts })}\n`);
  } finally { sync.close(); }
}

if (require.main === module) {
  try { main(); }
  catch (error) {
    process.stderr.write(`${error.message}\n`);
    process.exitCode = 1;
  }
}

module.exports = { main };
