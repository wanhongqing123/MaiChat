// Studio authorizes an installation's IM identity only. Never issue a MaiChat
// session here: issueSession replaces other logins in the same platform slot.
'use strict';
const { createHash, randomBytes, randomInt, randomUUID, timingSafeEqual } = require('node:crypto');
const { generatePngQrCode } = require('@juit/qrcode');
const { createUserSig } = require('./usersig');
const app = 'maistudio';
const lifetime = 3600;
const validID = id => typeof id === 'string' && /^[A-Za-z0-9_:@.-]{1,96}$/.test(id) &&
  !['.', '..', '__proto__', 'constructor', 'prototype', 'catalog', 'owner', 'inbox'].includes(id);
const validRequest = id => typeof id === 'string' && /^[a-f0-9-]{36}$/.test(id);
function createStudio({ db, now, sdkAppId, imSecret, ipHash, validBase64Url32, mobile, json,
  config: { provision, mock = false, pollAfterMs = 5000, rosterChanged } }) {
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
  const authority = require('./studio-authority').createStudioAuthority({db,now,roster:owner=>roster(owner),mock});
  const roster = owner => db.prepare(`SELECT device AS device_id, name AS device_name,
    platform, im AS im_user_id, expires, transport, grant_id FROM studio_devices
    WHERE owner=? AND app=? AND revoked_at IS NULL AND expires>? ORDER BY device`).all(owner, app, now());
  const pending = new Set();

  async function request(b, ip) {
    if ((b.keep_login!==undefined && typeof b.keep_login!=='boolean') ||
        (b.keep_login && b.maiim_version!==1) || (b.maiim_required!==undefined && typeof b.maiim_required!=='boolean') ||
        (b.maiim_required && b.maiim_version!==1)) return bad();
    if ((b.maiim_version !== undefined && b.maiim_version !== 1) || !validBase64Url32(b.code_challenge) || !['mac','windows','linux'].includes(b.platform) ||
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
      db.prepare(`INSERT INTO studio_requests(id,app,device,name,platform,challenge,code,state,ip_hash,created,expires,maiim_version,maiim_required,keep_login)
        VALUES(?,?,?,?,?,?,?,'pending',?,?,?,?,?,?)`).run(id,app,b.device_id,b.device_name.trim(),
        b.platform,b.code_challenge,code,hash,now(),now()+120000,b.maiim_version||0,Number(b.maiim_required===true),Number(b.keep_login===true));
      return json(200, { request_id: id, display_code: code, expires_in: 120,
        ...(b.maiim_version===1?{maiim_version:1}:{}),...(b.keep_login?{keep_login:true}:{}),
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
        platform: row.platform, ...(row.keep_login?{keep_login:true}:{}), ...(row.maiim_version===1?{maiim_version:1}:{}), display_code: row.code, status: row.state === 'prepared' ? 'approved' : lookup.get(id).state,
        expires_in: Math.ceil((row.expires-now())/1000) });
    }
    if (!row.scanner || row.code !== b.display_code) return forbidden();
    const status = path === 'approve' ? 'approved' : 'denied';
    if (row.state === 'prepared' && status === 'approved') return json(200, { status });
    if (row.state !== 'scanned' && row.state !== status) return json(409, { error: 'Already decided' });
    // An older approving phone must still be able to use the workstation.
    // Freeze the negotiated version on the first decision, not on a retry.
    if (row.state === 'scanned') db.prepare('UPDATE studio_requests SET state=?,maiim_version=? WHERE id=?')
      .run(status,row.maiim_version===1 && b.maiim_version===1 ? 1 : 0,id);
    return json(200, { status });
  }

  function approver(row) {
    return db.prepare(`SELECT u.* FROM sessions s JOIN users u ON u.id=s.user_id
      WHERE s.id=? AND s.revoked_at IS NULL AND s.refresh_expires_at>?
      AND s.device_slot IN ('ios_phone','android_phone','tablet') AND u.disabled_at IS NULL`)
      .get(row.scanner,now());
  }

  const waiting = () => json(202, { status: 'scanned' });
  const unavailable = () => json(503, { error: 'Studio IM unavailable' });
  const identity = db.prepare('SELECT im,provisioned FROM studio_devices WHERE owner=? AND app=? AND device=?');

  // Only legacy clients need a Tencent identity. A phone grant and the
  // owner's unexpired Studio directory authorize peers, never an IM friend
  // mutation. An imported but unissued identity remains invisible until claim.
  async function prepare(row, user) {
    pending.add(user.id);
    try {
      const previous = identity.get(user.id, app, row.device);
      const legacy = row.maiim_version !== 1;
      if (!previous || (legacy && !previous.provisioned)) {
        const candidate = previous?.im || 'ms_' + randomBytes(14).toString('hex');
        if (db.prepare('SELECT 1 FROM users WHERE im_user_id=?').get(candidate) ||
            (legacy && !await provision(candidate))) return unavailable();
        if (expired(lookup.get(row.id)) || !approver(row)) return gone();
        db.prepare(`INSERT INTO studio_devices(owner,app,device,name,platform,im,expires,provisioned)
          VALUES(?,?,?,?,?,?,0,?) ON CONFLICT(owner,app,device) DO UPDATE SET provisioned=MAX(provisioned,excluded.provisioned)`)
          .run(user.id, app, row.device, row.name, row.platform, candidate,Number(legacy));
      }
      if (expired(lookup.get(row.id)) || !approver(row)) return gone();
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
    // The desktop may have no legacy SDK. Never provision it on a downgrade.
    if (row.maiim_required && row.maiim_version!==1)
      return json(409,{error:'MaiIM is required',errorCode:'studio_maiim_required'});
    // Slow account imports must not consume the one-time claim behind the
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
      const native = current.maiim_version===1 ? authority.issue() : null;
      const refresh = native && current.keep_login ? authority.renewal() : null;
      const transport = native ? 'maiim' : 'tencent';
      // Grant identity is public routing metadata, distinct from the actual credential.
      const generation=randomUUID();
      const credentials = native ? {transport,token:native.token,nickname:user.nickname||'',
        delivery_version:2,grant_id:generation} :
        {sdkAppId,sig:mock?'mock-only':createUserSig(sdkAppId,self,imSecret,issued,lifetime),...(mock?{mock:true}:{})};
      db.prepare(`UPDATE studio_devices SET name=?,platform=?,expires=?,transport=?,token_hash=?,grant_id=?,renew_hash=?,issued_until=?,revoked_at=NULL
        WHERE owner=? AND app=? AND device=?`).run(row.name,row.platform,expires,transport,native?.digest||null,generation,refresh?.digest||null,native?expires:null,user.id,app,row.device);
      db.prepare("UPDATE studio_requests SET state='consumed' WHERE id=?").run(row.id);
      if (native) credentials.grants=authority.grants(roster(user.id),row.device);
      const peers = Object.fromEntries(roster(user.id).filter(d => d.device_id !== row.device && d.transport===transport)
        .map(d => [d.device_id, d.im_user_id]));
      return json(200, { app_id: app, device_id: row.device, owner_id: user.account_id,
        ...(refresh ? {keep_login:true,refresh_token:refresh.token}:{}),
        im: { ...credentials, self, human: user.im_user_id, peers, expires } });
    }).immediate();
  }

  // Renewal rotates only the short access token; recovering after a lost
  // response keeps the public grant, session address and existing ACK scope.
  const revoke=db.prepare(`UPDATE studio_devices SET revoked_at=?,expires=0,token_hash=NULL,renew_hash=NULL
    WHERE owner=? AND app=? AND device=? AND grant_id=? AND revoked_at IS NULL`);
  const manage=db.transaction((path,b,session,bearer)=>{
    if (b.app_id!==app || !validID(b.device_id) || !validID(b.owner_id) || !validID(b.grant_id)) return bad();
    const reject=()=>json(401,{error:'Studio login expired'});
    if (path==='revoke') {
      if (!session) return reject();
      if (!mobile.has(session.device_slot) || session.account_id!==b.owner_id) return forbidden();
      return revoke.run(now(),session.user_id,app,b.device_id,b.grant_id).changes
        ? json(200,{ok:true}) : json(409,{error:'Studio grant changed'});
    }
    const d=authority.resume(bearer);
    if (!d) return reject();
    if (d.account_id!==b.owner_id || d.device!==b.device_id || d.grant_id!==b.grant_id) return forbidden();
    if (path==='logout') {
      revoke.run(now(),d.owner,app,d.device,d.grant_id);
      return json(200,{ok:true});
    }
    const access=authority.issue(),expires=now()+lifetime*1000;
    db.prepare(`UPDATE studio_devices SET token_hash=?,expires=?,issued_until=?
      WHERE owner=? AND app=? AND device=? AND grant_id=?`).run(access.digest,expires,expires,d.owner,app,d.device,d.grant_id);
    const devices=roster(d.owner);
    const peers=Object.fromEntries(devices.filter(x=>x.device_id!==d.device && x.transport==='maiim')
      .map(x=>[x.device_id,x.im_user_id]));
    return json(200,{app_id:app,device_id:d.device,owner_id:d.account_id,keep_login:true,
      im:{transport:'maiim',token:access.token,expires,grant_id:d.grant_id,self:d.im,human:d.im_user_id,
        delivery_version:2,nickname:d.nickname||'',grants:authority.grants(devices,d.device),peers}});
  });

  // This management list includes disconnected installations. It must
  // never be merged into the active roster or used to route mail.
  const logins=db.prepare(`SELECT device AS device_id,name AS device_name,platform,grant_id,expires
    FROM studio_devices WHERE owner=? AND app=? AND transport='maiim' AND revoked_at IS NULL
    AND renew_hash IS NOT NULL ORDER BY device`);
  const handle=async (method,path,b,ip,session,bearer)=>{
    if (method==='GET' && path==='logins') {
      if (!session) return json(401,{error:'Authentication required'});
      if (!mobile.has(session.device_slot)) return forbidden();
      return json(200,{app_id:app,owner_id:session.account_id,logins:logins.all(session.user_id,app)});
    }
    if (method==='POST' && ['renew','logout','revoke'].includes(path)) {
      const response=manage.immediate(path,b,session,bearer);
      // Only emit an invalidation after the exact owner/grant transaction commits.
      if (response.statusCode===200) rosterChanged?.(b.owner_id);
      return response;
    }
    if ((method === 'GET' && (path.startsWith('request/') || path === 'devices')) ||
        (method === 'POST' && ['approve','deny'].includes(path))) {
      if (!session) return json(401, { error: 'Authentication required' });
      // A verified desktop can read its own roster. Only mobile sessions can
      // scan, bind a request or authorize a new installation.
      if (path === 'devices') {
        if (!mobile.has(session.device_slot) && !['mac', 'windows'].includes(session.device_slot))
          return forbidden();
        return json(200, { app_id: app, owner_id: session.account_id, human: session.im_user_id,
          devices: roster(session.user_id).filter(d=>d.transport==='tencent'), ...(mock ? { mock: true } : {}) });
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
    const response=await claim(row);
    if (response.statusCode===200) rosterChanged?.(response.body.owner_id);
    return response;
  };
  return {handle,authorize:authority.authorize};
}
module.exports = { createStudio };
