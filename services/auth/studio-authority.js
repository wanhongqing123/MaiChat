// Account-side Studio authorization. The private response carries routing
// metadata only. Never send login tokens or the message body between stores.
'use strict';
const {createHash,randomBytes}=require('node:crypto');
const hash=value=>createHash('sha256').update(value).digest('hex');

function createStudioAuthority({db,now,roster,mock}) {
  // Migrate existing logins as legacy. A native grant must never be
  // mistaken for a provisioned Tencent account when switching back.
  for (const [table,columns] of Object.entries({
    studio_requests:{keep_login:'INTEGER NOT NULL DEFAULT 0',maiim_version:'INTEGER NOT NULL DEFAULT 0',maiim_required:'INTEGER NOT NULL DEFAULT 0'},
    studio_devices:{renew_hash:'TEXT',issued_until:'INTEGER',revoked_at:'INTEGER',grant_id:'TEXT',transport:"TEXT NOT NULL DEFAULT 'tencent'",token_hash:'TEXT',provisioned:'INTEGER NOT NULL DEFAULT 1'}
  })) {
    const present=new Set(db.pragma('table_info('+table+')').map(row=>row.name));
    for (const [column,type] of Object.entries(columns))
      if (!present.has(column)) db.exec('ALTER TABLE '+table+' ADD COLUMN '+column+' '+type);
  }
  db.exec(`
    CREATE UNIQUE INDEX IF NOT EXISTS studio_renewal ON studio_devices(renew_hash);
    CREATE UNIQUE INDEX IF NOT EXISTS studio_grant ON studio_devices(token_hash);
    UPDATE studio_devices SET grant_id=lower(hex(randomblob(16))) WHERE grant_id IS NULL;`);
  // The previous issuer left the signed-in installation with a one-hour
  // lease but no separate expiry witness. Record that still-active deadline
  // unchanged. Never revive an expired login or mint a renewal credential.
  const at=now();
  db.prepare(`UPDATE studio_devices SET issued_until=expires WHERE issued_until IS NULL
    AND app='maistudio' AND transport='maiim' AND revoked_at IS NULL AND renew_hash IS NULL
    AND length(token_hash)=64 AND length(grant_id)=36 AND expires>? AND expires<=?
    AND owner IN (SELECT id FROM users WHERE disabled_at IS NULL)`).run(at,at+3600000);
  const grants=(devices,self)=>Object.fromEntries(devices.filter(d=>d.transport==='maiim' && d.device_id!==self)
    .map(d=>[d.device_id,d.grant_id]));
  const grant=db.prepare(`SELECT d.owner,d.device,d.im,d.expires,d.grant_id,u.account_id,u.im_user_id,u.nickname
    FROM studio_devices d JOIN users u ON d.owner=u.id WHERE token_hash=? AND d.transport='maiim'
    AND d.revoked_at IS NULL AND d.expires>? AND u.disabled_at IS NULL`);
  // Independent from live routing. No legacy row can prove natural expiry.
  // The expiry must still be the one recorded at the last legitimate issuance.
  const history=db.prepare(`SELECT device AS device_id,im AS im_user_id,grant_id,name AS device_name,platform,expires,renew_hash IS NOT NULL AS persistent
    FROM studio_devices WHERE owner=? AND app='maistudio' AND transport='maiim' AND revoked_at IS NULL
    AND token_hash IS NOT NULL AND issued_until=expires AND expires>0 AND grant_id IS NOT NULL`);
  function actor(session,token) {
    if (session && ['ios_phone','android_phone','tablet','mac','windows'].includes(session.device_slot))
      return {owner:session.user_id,account:session.account_id,device:'owner',sender:session.im_user_id,
        human:session.im_user_id,nickname:session.nickname,receiver:'login:'+hash(session.id),expires:session.refresh_expires_at};
    if (!/^mi1_[a-zA-Z0-9_-]{43}$/.test(token)) return;
    const d=grant.get(hash(token),now());
    if (d) return {owner:d.owner,account:d.account_id,device:d.device,sender:d.im,human:d.im_user_id,
      nickname:d.nickname,receiver:'studio:'+d.grant_id,grant_id:d.grant_id,expires:d.expires};
  }
  const owners=db.prepare(`SELECT id FROM sessions WHERE user_id=? AND revoked_at IS NULL
    AND refresh_expires_at>? AND device_slot IN ('ios_phone','android_phone','tablet','mac','windows')`);
  function authorize(session,token) {
    const who=actor(session,token);
    if (!who) return null;
    const devices=roster(who.owner).filter(d=>who.device==='owner'||d.transport==='maiim');
    const copies=who.device==='owner' ? owners.all(who.owner,now())
      .map(row=>'login:'+hash(row.id)).filter(id=>id!==who.receiver) : [];
    const {owner,...principal}=who;
    return {...principal,devices,copies,...(who.device==='owner'?{history_sources:history.all(who.owner)}:{}),...(mock?{mock:true}:{})};
  }
  function issue() {
    const token='mi1_'+randomBytes(32).toString('base64url');
    return {token,digest:hash(token)};
  }
  // This credential is accepted only here; it cannot read mail, act as
  // an account bearer or turn a QR verifier into a second claim.
  const renewable=db.prepare(`SELECT d.*,u.account_id,u.im_user_id,u.nickname FROM studio_devices d
    JOIN users u ON d.owner=u.id WHERE d.renew_hash=? AND d.transport='maiim' AND d.app='maistudio'
    AND d.revoked_at IS NULL AND d.token_hash IS NOT NULL AND d.expires=d.issued_until
    AND u.disabled_at IS NULL`);
  function renewal() {
    const token='msr1_'+randomBytes(32).toString('base64url');
    return {token,digest:hash(token)};
  }
  function resume(bearer) {
    if (typeof bearer!=='string' || !/^Bearer msr1_[A-Za-z0-9_-]{43}$/.test(bearer)) return;
    return renewable.get(hash(bearer.slice(7)));
  }
  return {authorize,issue,grants,renewal,resume};

}
module.exports={createStudioAuthority};
