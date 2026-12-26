// Studio authorizes an installation's IM identity only. Never issue a MaiChat
// session here: issueSession replaces other logins in the same platform slot.
'use strict';
const { createHash, randomBytes, randomInt, randomUUID, timingSafeEqual } = require('node:crypto');
const { generatePngQrCode } = require('@juit/qrcode');
const { createUserSig } = require('./usersig');
const { TencentFriendLimitError } = require('./tim-friend-sync');
const app = 'maistudio';
const lifetime = 3600;
const validID = id => typeof id === 'string' && /^[A-Za-z0-9_:@.-]{1,96}$/.test(id) &&
  !['.', '..', '__proto__', 'constructor', 'prototype', 'catalog', 'owner', 'inbox'].includes(id);
const validRequest = id => typeof id === 'string' && /^[a-f0-9-]{36}$/.test(id);
function createStudio({ db, now, sdkAppId, imSecret, ipHash, validBase64Url32, mobile, json,
  config: { provision, friend, mock = false, pollAfterMs = 5000 } }) {
  db.exec(`
    CREATE TABLE IF NOT EXISTS studio_requests (
      id TEXT PRIMARY KEY, app TEXT NOT NULL, device TEXT NOT NULL, name TEXT NOT NULL,
      platform TEXT NOT NULL, challenge TEXT NOT NULL, code TEXT NOT NULL,
      state TEXT NOT NULL, scanner TEXT REFERENCES sessions(id) ON DELETE CASCADE,
      ip_hash TEXT NOT NULL, created INTEGER NOT NULL, expires INTEGER NOT NULL);
    CREATE INDEX IF NOT EXISTS studio_ip_time ON studio_requests(ip_hash,created);
    CREATE TABLE IF NOT EXISTS studio_devices (
      owner TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE, app TEXT NOT NULL,
      device TEXT NOT NULL, name TEXT NOT NULL, platform TEXT NOT NULL,
      im TEXT NOT NULL UNIQUE, expires INTEGER NOT NULL, PRIMARY KEY(owner,app,device));`);
  const lookup = db.prepare('SELECT * FROM studio_requests WHERE id=?');
  const expired = row => !row || row.expires <= now() || ['consumed','canceled'].includes(row.state);
  const gone = () => json(410, { status: 'expired' });
  const bad = () => json(400, { error: 'Invalid Studio request' });
  const forbidden = () => json(403, { error: 'Studio authorization required' });
  const roster = owner => db.prepare(`SELECT device AS device_id, name AS device_name,
    platform, im AS im_user_id, expires FROM studio_devices
    WHERE owner=? AND app=? AND expires>? ORDER BY device`).all(owner, app, now());
  const pending = new Set();

  async function request(b, ip) {
    if (!validBase64Url32(b.code_challenge) || !['mac','windows','linux'].includes(b.platform) ||
        typeof b.device_name !== 'string' || !b.device_name.trim() ||
        Buffer.byteLength(b.device_name) > 128 || /[\p{Cc}\p{Cf}\u2028\u2029]/u.test(b.device_name)) return bad();
    const hash = ipHash(ip);
    const limited = () => db.prepare('SELECT COUNT(*) AS n FROM studio_requests WHERE ip_hash=? AND created>?')
      .get(hash, now() - 600000).n >= 10;
    if (limited()) return json(429, { error: 'Please wait before retrying' });
    const id = randomUUID();
    const png = Buffer.from(await generatePngQrCode('maichat://auth/studio?request_id=' + id,
      { scale: 5, margin: 4 }));
    const code = String(randomInt(1000000)).padStart(6, '0');
    return db.transaction(() => {
      db.prepare('DELETE FROM studio_requests WHERE expires<?').run(now() - 86400000);
      if (limited()) return json(429, { error: 'Please wait before retrying' });
      db.prepare(`INSERT INTO studio_requests(id,app,device,name,platform,challenge,code,state,ip_hash,created,expires)
        VALUES(?,?,?,?,?,?,?,'pending',?,?,?)`).run(id,app,b.device_id,b.device_name.trim(),
        b.platform,b.code_challenge,code,hash,now(),now()+120000);
      return json(200, { request_id: id, display_code: code, expires_in: 120,
        qr_png_base64: png.toString('base64') });
    }).immediate();
  }

  function phone(path, b, session) {
    if (!mobile.has(session.device_slot)) return forbidden();
    const scan = path.startsWith('request/');
    const id = scan ? path.slice(8) : b.request_id;
    if (!validRequest(id)) return bad();
    const row = lookup.get(id);
    if (expired(row)) return gone();
    if (row.scanner && row.scanner !== session.id) return forbidden();
    if (scan) {
      db.prepare(`UPDATE studio_requests SET scanner=?,state='scanned' WHERE id=? AND state='pending'`)
        .run(session.id,id);
      return json(200, { app_id: app, device_id: row.device, device_name: row.name,
        platform: row.platform, display_code: row.code, status: ['prepared','friend_limit'].includes(row.state) ? 'approved' : lookup.get(id).state,
        expires_in: Math.ceil((row.expires-now())/1000) });
    }
    if (!row.scanner || row.code !== b.display_code) return forbidden();
    const status = path === 'approve' ? 'approved' : 'denied';
    if (['prepared','friend_limit'].includes(row.state) && status === 'approved') return json(200, { status });
    if (row.state !== 'scanned' && row.state !== status) return json(409, { error: 'Already decided' });
    db.prepare('UPDATE studio_requests SET state=? WHERE id=?').run(status,id);
    return json(200, { status });
  }

  function approver(row) {
    return db.prepare(`SELECT u.* FROM sessions s JOIN users u ON u.id=s.user_id
      WHERE s.id=? AND s.revoked_at IS NULL AND s.refresh_expires_at>?
      AND s.device_slot IN ('ios_phone','android_phone','tablet') AND u.disabled_at IS NULL`)
      .get(row.scanner,now());
  }

  const waiting = () => json(202, { status: 'scanned' });
  const friendLimit = () => json(409, { error: 'Studio IM friend limit reached', errorCode: 'studio_im_friend_limit' });
  const unavailable = () => json(503, { error: 'Studio IM unavailable' });
  const identity = db.prepare('SELECT im FROM studio_devices WHERE owner=? AND app=? AND device=?');

  // Import only newly minted identifiers. A successfully imported account may
  // be reused after a transient friend-sync failure but is invisible until issued.
  async function prepare(row, user) {
    pending.add(user.id);
    try {
      let self = identity.get(user.id, app, row.device)?.im;
      if (!self) {
        const candidate = 'ms_' + randomBytes(14).toString('hex');
        if (db.prepare('SELECT 1 FROM users WHERE im_user_id=?').get(candidate) ||
            !await provision(candidate)) return unavailable();
        if (expired(lookup.get(row.id)) || !approver(row)) return gone();
        db.prepare(`INSERT INTO studio_devices(owner,app,device,name,platform,im,expires)
          VALUES(?,?,?,?,?,?,0) ON CONFLICT(owner,app,device) DO NOTHING`)
          .run(user.id, app, row.device, row.name, row.platform, candidate);
        self = identity.get(user.id, app, row.device).im;
      }
      const others = roster(user.id).filter(d => d.device_id !== row.device);
      for (const to of [user.im_user_id, ...others.map(d => d.im_user_id)]) {
        if (expired(lookup.get(row.id)) || !approver(row)) return gone();
        try {
          await friend({ action: 'add', from: self, to });
        } catch (error) {
          // A capacity conflict needs user action. Keep the device unissued
          // and leave all transport, import and malformed responses as 503.
          if (error instanceof TencentFriendLimitError) {
            // The poll may have returned 202 already. Bind the final result to
            // this QR only, without reviving a canceled or expired request.
            if (!approver(row) || !db.prepare(`UPDATE studio_requests SET state='friend_limit'
                WHERE id=? AND state='approved' AND expires>?`).run(row.id, now()).changes) return gone();
            return friendLimit();
          }
          throw error;
        }
      }
      if (!db.prepare(`UPDATE studio_requests SET state='prepared'
          WHERE id=? AND state='approved' AND expires>?`).run(row.id, now()).changes) return gone();
      return null;
    } catch {
      return unavailable();
    } finally { pending.delete(user.id); }
  }

  async function claim(row) {
    if (row.state === 'denied') return json(202, { status: 'denied' });
    if (row.state === 'pending' || row.state === 'scanned') return json(202, { status: row.state });
    const user = approver(row);
    if (!user) return forbidden();
    if (row.state === 'friend_limit') return friendLimit();
    // Slow Tencent calls must not consume the one-time claim behind the
    // client's 10 s HTTP timeout. Only a live poll signs and returns a grant.
    if (row.state === 'approved') {
      if (pending.has(user.id)) return waiting();
      let timeout;
      try {
        const response = await Promise.race([prepare(row, user), new Promise(resolve => {
          timeout = setTimeout(() => resolve(waiting()), pollAfterMs);
        })]);
        if (response) return response;
      } finally { clearTimeout(timeout); }
    }
    return db.transaction(() => {
      const current = lookup.get(row.id);
      if (expired(current) || current.state !== 'prepared') return gone();
      if (approver(current)?.id !== user.id) return forbidden();
      const self = identity.get(user.id, app, row.device)?.im;
      if (!self) return unavailable();
      const issued = Math.floor(now() / 1000);
      const expires = (issued + lifetime) * 1000;
      const sig = mock ? 'mock-only' : createUserSig(sdkAppId, self, imSecret, issued, lifetime);
      db.prepare(`UPDATE studio_devices SET name=?,platform=?,expires=?
        WHERE owner=? AND app=? AND device=?`).run(row.name, row.platform, expires, user.id, app, row.device);
      db.prepare("UPDATE studio_requests SET state='consumed' WHERE id=?").run(row.id);
      const peers = Object.fromEntries(roster(user.id).filter(d => d.device_id !== row.device)
        .map(d => [d.device_id, d.im_user_id]));
      return json(200, { app_id: app, device_id: row.device, owner_id: user.account_id,
        im: { sdkAppId, self, human: user.im_user_id, peers, sig, expires, ...(mock ? { mock: true } : {}) } });
    }).immediate();
  }

  return async (method, path, b, ip, session) => {
    if ((method === 'GET' && (path.startsWith('request/') || path === 'devices')) ||
        (method === 'POST' && ['approve','deny'].includes(path))) {
      if (!session) return json(401, { error: 'Authentication required' });
      // A verified desktop can read its own roster. Only mobile sessions can
      // scan, bind a request or authorize a new installation.
      if (path === 'devices') {
        if (!mobile.has(session.device_slot) && !['mac', 'windows'].includes(session.device_slot))
          return forbidden();
        return json(200, { app_id: app, owner_id: session.account_id, human: session.im_user_id,
          devices: roster(session.user_id), ...(mock ? { mock: true } : {}) });
      }
      return db.transaction(() => phone(path,b,session)).immediate();
    }
    if (method !== 'POST' || !['request','claim','cancel'].includes(path))
      return json(404, { error: 'Not found' });
    if (b.app_id !== app || !validID(b.device_id)) return bad();
    if (path === 'request') return request(b,ip);
    if (!validRequest(b.request_id) || !validBase64Url32(b.verifier)) return bad();
    const row = lookup.get(b.request_id);
    if (expired(row)) return gone();
    if (row.device !== b.device_id || row.app !== b.app_id ||
        !timingSafeEqual(Buffer.from(row.challenge,'base64url'),
          createHash('sha256').update(Buffer.from(b.verifier,'base64url')).digest())) return forbidden();
    if (path === 'cancel') {
      if (!db.prepare(`UPDATE studio_requests SET state='canceled'
          WHERE id=? AND state NOT IN ('consumed','canceled')`).run(row.id).changes) return gone();
      return json(200, { status: 'canceled' });
    }
    return claim(row);
  };
}
module.exports = { createStudio };
