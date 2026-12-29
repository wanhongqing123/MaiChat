// Shared durable delivery for Session replicas and Studio grants. One receipt
// identifies an immutable version. A scan position never confirms a delivery.
// Single-install projections can be removed at commit. Fan-out needs sparse
// per-login marks because another login may still need the same projection.
'use strict';
const {randomUUID}=require('node:crypto');

function installDelivery(db,{fanout=false}={}) {
  db.exec(`
    CREATE TABLE IF NOT EXISTS maiim_pending(
      account_id TEXT,
      viewer TEXT, room TEXT, message_id TEXT, receipt TEXT NOT NULL,
      payload TEXT, revision INTEGER NOT NULL, created INTEGER NOT NULL, expires INTEGER NOT NULL, alert INTEGER NOT NULL,
      PRIMARY KEY(account_id,viewer,room,message_id));
    CREATE INDEX IF NOT EXISTS maiim_pending_read ON maiim_pending(account_id,viewer,room,created);
    CREATE INDEX IF NOT EXISTS maiim_pending_ack ON maiim_pending(account_id,viewer,receipt);
    CREATE INDEX IF NOT EXISTS maiim_pending_expiry ON maiim_pending(expires);
  `);
  if (fanout) db.exec(`
    CREATE UNIQUE INDEX IF NOT EXISTS maiim_pending_version ON maiim_pending(receipt);
    CREATE INDEX IF NOT EXISTS maiim_pending_scan ON maiim_pending(account_id,viewer,created);
    CREATE TABLE IF NOT EXISTS maiim_copies(
      receipt TEXT NOT NULL REFERENCES maiim_pending(receipt) ON DELETE CASCADE,
      receiver TEXT NOT NULL, PRIMARY KEY(receipt,receiver));
    CREATE INDEX IF NOT EXISTS maiim_copy_receiver ON maiim_copies(receiver,receipt);
    CREATE TABLE IF NOT EXISTS maiim_delivery_marks(
      receipt TEXT NOT NULL REFERENCES maiim_pending(receipt) ON DELETE CASCADE,
      receiver TEXT NOT NULL, retry_at INTEGER, PRIMARY KEY(receipt,receiver));
  `);
}

function deliveryQueue(db,now,{fanout=false,includeOwnRecalls=false}={}) {
  const put=db.prepare('INSERT OR REPLACE INTO maiim_pending VALUES(?,?,?,?,?,?,?,?,?,?)');
  const expire=db.prepare('DELETE FROM maiim_pending WHERE expires<=?');
  // Projection recipients read the very same version as the target, but
  // cannot claim, confirm or defer it on behalf of the target installation.
  const copyScope='p.receipt IN (SELECT receipt FROM maiim_copies WHERE receiver=@receiver)';
  // A retraction is a replacement for an already stored row on all the
  // sender's devices. Never replay the original sent text as inbound work.
  const ordinary=includeOwnRecalls ? "(p.viewer=@viewer OR (p.viewer='sent' AND p.revision=-1))" : 'p.viewer=@viewer';
  const audience=fanout?`(${ordinary} OR ${copyScope})`:'p.viewer=@viewer';
  const scan=fanout?`(${ordinary} OR (@copies AND ${copyScope}))`:audience;
  const scope=`p.account_id=@account AND ${audience} AND p.receipt=@receipt AND p.expires>@now`;
  const settle=db.prepare(fanout ?
    `INSERT INTO maiim_delivery_marks(receipt,receiver,retry_at)
     SELECT p.receipt,@receiver,@retry FROM maiim_pending p WHERE ${scope}
     ON CONFLICT(receipt,receiver) DO UPDATE SET retry_at=excluded.retry_at
     WHERE maiim_delivery_marks.retry_at IS NOT NULL` :
    `DELETE FROM maiim_pending AS p WHERE ${scope} AND room=@room`);
  const query=db.prepare(`SELECT p.viewer,p.receipt,p.message_id,p.payload,p.revision
    FROM maiim_pending p WHERE p.account_id=@account AND ${scan} AND p.expires>@now
    ${fanout?`AND p.rowid>@after AND NOT EXISTS(SELECT 1 FROM maiim_delivery_marks m
      WHERE m.receipt=p.receipt AND m.receiver=@receiver AND (m.retry_at IS NULL OR m.retry_at>@now))`:
      'AND p.room=@room'}
    ORDER BY ${fanout?'p.rowid':'p.created,p.message_id'} LIMIT @limit`);
  const position=db.prepare(`SELECT p.rowid AS n FROM maiim_pending p WHERE ${scope}`);

  function publish({account,viewer,room,message,payload,revision=0,created=now(),expires,alert=0,receipt=randomUUID()}) {
    put.run(account,viewer,room,message,receipt,payload,revision,created,expires,alert);
    return receipt;
  }
  // The cursor is an opaque receipt scoped to this mailbox. An expired or
  // replaced cursor restarts the scan. Committed versions remain excluded.
  function page(address,{after='',limit,maxBytes=Infinity,copies=false}) {
    const args={...address,now:now(),limit:limit+1,copies:Number(copies)};
    args.after=after ? position.get({...args,receipt:after})?.n || 0 : 0;
    const rows=[];
    let bytes=0;
    for (const row of query.iterate(args)) {
      bytes+=Buffer.byteLength(row.payload||'')+256;
      if (rows.length===limit || (rows.length && bytes>maxBytes))
        return {rows,more:true,next:rows.at(-1).receipt};
      rows.push(row);
    }
    return {rows,more:false};
  }
  const confirm=db.transaction((address,ids,delay=0)=>{
    const at=now();
    if (delay && !fanout) throw Error('Temporary deferral requires a receiver');
    // A successful idempotent request may affect zero rows (already ACKed,
    // expired, or outside this receiver). Never expose row counts on the wire.
    let applied=0;
    for (const receipt of ids) applied+=settle.run({...address,receipt,now:at,retry:delay?at+delay:null}).changes;
    return applied;
  });
  return {publish,page,confirm,cleanup:()=>expire.run(now())};
}
// Display history only. Command deadlines and temporary media leases are independent.
const historyLifetime=7*86400000;
module.exports={installDelivery,deliveryQueue,historyLifetime};
