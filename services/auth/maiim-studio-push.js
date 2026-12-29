'use strict';

const logs=require('./maiim-diagnostics');
const {createHash}=require('node:crypto');
const hash=value=>createHash('sha256').update(value).digest('hex');

// Studio has one owner mailbox for all clients. Marking the shared row as
// notified would suppress a second phone. Track APNs separately from ACKs.
function studioPush(db,now,diagnostic) {
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_studio_push(
    account_id TEXT, viewer TEXT, receiver TEXT NOT NULL, since INTEGER NOT NULL,
    PRIMARY KEY(account_id,viewer),
    FOREIGN KEY(account_id,viewer) REFERENCES maiim_push(account_id,viewer) ON DELETE CASCADE);
    CREATE TABLE IF NOT EXISTS maiim_studio_notified(
    account_id TEXT, viewer TEXT, receipt TEXT REFERENCES maiim_pending(receipt) ON DELETE CASCADE,
    PRIMARY KEY(account_id,viewer,receipt),
    FOREIGN KEY(account_id,viewer) REFERENCES maiim_studio_push(account_id,viewer) ON DELETE CASCADE);
    CREATE INDEX IF NOT EXISTS maiim_studio_alerts ON maiim_pending(account_id,created)
      WHERE viewer='owner' AND alert=2;
    CREATE INDEX IF NOT EXISTS maiim_studio_notices ON maiim_pending(account_id,created)
      WHERE viewer='studio-notice' AND alert=2;`);
  const clear=db.prepare('DELETE FROM maiim_studio_push WHERE account_id=? AND viewer=?');
  const add=db.prepare(`INSERT INTO maiim_studio_push VALUES(?,?,?,?)
    ON CONFLICT(account_id,viewer) DO UPDATE SET receiver=excluded.receiver,since=excluded.since
    WHERE receiver<>excluded.receiver`);
  const eligible=db.prepare(`SELECT p.account_id,p.viewer,p.token,p.login,s.receiver,m.receipt,m.created,
      json_extract(m.payload,'$.frame.from.device') AS device,
      json_extract(m.payload,'$.frame.from.session') AS session,
      json_extract(m.payload,'$.source_grant') AS grant_id
    FROM maiim_studio_push s JOIN maiim_push p USING(account_id,viewer)
    JOIN sync_devices d ON d.account_id=p.account_id AND d.slot=p.slot AND d.login_session_id=p.login
    JOIN maiim_pending m ON m.account_id=s.account_id AND m.viewer IN ('owner','studio-notice') AND m.alert=2
      AND json_extract(m.payload,'$.frame.kind')='result'
    WHERE p.until_at>@at AND p.retry_at<=@at AND m.expires>@at AND m.created BETWEEN s.since AND @cutoff
      AND NOT EXISTS(SELECT 1 FROM maiim_delivery_marks WHERE receipt=m.receipt
        AND receiver=s.receiver AND retry_at IS NULL)
      AND NOT EXISTS(SELECT 1 FROM maiim_studio_notified WHERE account_id=p.account_id
        AND viewer=p.viewer AND receipt=m.receipt)
    ORDER BY m.created,m.rowid LIMIT 512`);
  const mark=db.prepare(`INSERT OR IGNORE INTO maiim_studio_notified
    SELECT ?,?,receipt FROM maiim_pending WHERE receipt=?`);
  // The scheduler owns provider calls and registration leases. This adapter
  // only translates workstation grants and per-login delivery marks.
  const current=db.prepare('SELECT receiver FROM maiim_studio_push WHERE account_id=? AND viewer=?');
  return {
    bind(principal,viewer,enabled) {
      if (!enabled) return clear.run(principal.accountId,viewer);
      add.run(principal.accountId,viewer,'login:'+hash(principal.loginSessionId),now());
    },
    candidates(at,cutoff) {
      return eligible.all({at,cutoff}).map(row=>({...row,studio:true,
        room:hash(['studio-v1',row.account_id,row.device,row.grant_id,row.session].join('\0'))}));
    },
    current(row) { return current.get(row.account_id,row.viewer)?.receiver===row.receiver; },
    sent(row) {
      for (const id of row.receipts) mark.run(row.account_id,row.viewer,id);
    },
    report(row,status,start) {
      for (let i=0;i<row.receipts.length;i+=32) logs.emit({op:'apns',
        reason:status===200?'provider_accepted':status===410?'registration_gone':'retry',
        status:Number.isInteger(status)?status:0,ms:Math.round(performance.now()-start),
        items:row.receipts.slice(i,i+32).map(logs.tag)},diagnostic);
    }
  };
}
module.exports={studioPush};
