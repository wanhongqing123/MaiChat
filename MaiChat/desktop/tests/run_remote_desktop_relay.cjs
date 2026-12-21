#!/usr/bin/env node
// Use a real MaiIM service with in-memory identities and a local TLS endpoint.
// Only the native TURN transports leave the Mac. Never put SDP or passwords on disk.
'use strict';
const {execFileSync, spawn} = require('node:child_process');
const {randomBytes} = require('node:crypto');
const {once} = require('node:events');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const https = require('node:https');
const {attachWebSocket} = require('../../../services/auth/session-sync-server');
const {openSessionSyncStore} = require('../../../services/auth/session-sync-store');
const {createSessionSyncService} = require('../../../services/auth/session-sync-service');

async function run() {
  const mode = process.argv[3] || '--static';
  if (!process.argv[2] || !['--static', '--moving', '--no-relay'].includes(mode))
    throw Error('Expected remote_desktop_relay_smoke [--static|--moving|--no-relay]');
  const noRelay = mode === '--no-relay';
  // A loopback discard socket makes the no-relay case reproducible without a
  // credential, Internet access, or changes to any machine's firewall.
  const discard = noRelay && require('node:dgram').createSocket('udp4');
  if (discard) {
    discard.bind(0, '127.0.0.1');
    await once(discard, 'listening');
    discard.unref();
  }
  const servers = noRelay ? [{urls:['turn:127.0.0.1:' + discard.address().port + '?transport=udp'],
    username:'fixture', credential:'fixture'}] : JSON.parse(fs.readFileSync(0, 'utf8'));
  if (!Array.isArray(servers) || !servers.length) throw Error('Expected ice_servers array on stdin');
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'mai-remote-'));
  const db = openSessionSyncStore(':memory:');
  let server;
  try {
    const certificate = path.join(temp, 'test.pem');
    const key = execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes',
      '-days', '1', '-subj', '/CN=localhost', '-addext', 'subjectAltName=IP:127.0.0.1',
      '-keyout', '-', '-out', certificate], {stdio:['ignore', 'pipe', 'ignore']});
    const ca = fs.readFileSync(certificate, 'utf8');
    const mac = randomBytes(32).toString('base64url');
    const phone = randomBytes(32).toString('base64url');
    const identity = {accountId:'owned', imUserId:'owned_account'};
    const principals = new Map([
      [mac, {...identity, slot:'mac', loginSessionId:'desktop-login'}],
      [phone, {...identity, slot:'ios_phone', loginSessionId:'phone-login'}]
    ]);
    const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null;
    server = https.createServer({cert:ca, key});
    attachWebSocket(server, createSessionSyncService({db, authorize}), authorize);
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    const url = 'wss://127.0.0.1:' + server.address().port + '/v1/session-sync/ws';
    const child = spawn(path.resolve(process.argv[2]), [], {cwd:temp, timeout:60000,
      env:{...process.env, HOME:temp, CFFIXED_USER_HOME:temp, TMPDIR:temp+'/'},
      stdio:['pipe','inherit','inherit']});
    child.stdin.end(JSON.stringify({mac, phone, ca, url, servers, noRelay, moving:mode === '--moving'}));
    const [code] = await once(child, 'exit');
    process.exitCode = code ?? 1;
  } finally {
    if (server?.listening) {
      await server.drainSessions();
      await new Promise(resolve => server.close(resolve));
    }
    if (discard) discard.close();
    db.close();
    fs.rmSync(temp, {recursive:true, force:true});
  }
}
run().catch(() => { console.error('Remote desktop test setup failed'); process.exitCode = 1; });
