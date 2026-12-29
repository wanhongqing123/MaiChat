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
  const eligible=db.prepare(`SELECT p.account_id,p.viewer,p.token,p.login,s.receiver,m.receipt,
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
  const match=` WHERE account_id=? AND viewer=? AND token=? AND login=? AND retry_at=?
    AND EXISTS(SELECT 1 FROM maiim_studio_push s WHERE s.account_id=maiim_push.account_id
      AND s.viewer=maiim_push.viewer AND s.receiver=?)`;
  const claim=db.prepare('UPDATE maiim_push SET retry_at=? WHERE account_id=? AND viewer=? AND token=? AND login=? AND retry_at<=?');
  const release=db.prepare('UPDATE maiim_push SET retry_at=0'+match);
  const remove=db.prepare('DELETE FROM maiim_push'+match);
  const finish=db.transaction((row,receipts,args,status)=>{
    if (status===410) remove.run(...args);
    if (status===200 && release.run(...args).changes)
      for (const id of receipts) mark.run(row.account_id,row.viewer,id);
  });
  return {
    bind(principal,viewer,enabled) {
      if (!enabled) return clear.run(principal.accountId,viewer);
      add.run(principal.accountId,viewer,'login:'+hash(principal.loginSessionId),now());
    },
    async tick(provider,closed) {
      const at=now(), deadline=at+60000;
      const batches=new Map();
      for (const row of eligible.all({at,cutoff:at-3000})) {
        // The same opaque key is computed from the authenticated iOS directory.
        // Only that key and a fixed alert leave this process.
        const room=hash(['studio-v1',row.account_id,row.device,row.grant_id,row.session].join('\0'));
        const previous=batches.get(row.token);
        if (previous) {
          if (previous.room===room) previous.receipts.push(row.receipt);
        } else if (batches.size<16) batches.set(row.token,{row,room,receipts:[row.receipt]});
      }
      await Promise.all([...batches.values()].map(async ({row,room,receipts})=>{
        const args=[row.account_id,row.viewer,row.token,row.login];
        if (!claim.run(deadline,...args,at).changes) return;
        // Provider acceptance is independent of inbox ACK and user interaction.
        const start=performance.now();
        let status;
        try { status=await provider.send(row.token,{studio:true,room}); }
        catch { return; }
        finally {
          for (let i=0;i<receipts.length;i+=32) logs.emit({op:'apns',
            reason:status===200?'provider_accepted':status===410?'registration_gone':'retry',
            status:Number.isInteger(status)?status:0,ms:Math.round(performance.now()-start),
            items:receipts.slice(i,i+32).map(logs.tag)},diagnostic);
        }
        if (!closed() && db.open) finish(row,receipts,[...args,deadline,row.receiver],status);
      }));
    }
  };
}
module.exports={studioPush};
