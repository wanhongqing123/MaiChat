// Offline cutover only. Read the stopped account store and import idempotency
// evidence into the message store. No old command is made executable. Keep
// the source untouched so an operator can audit before enabling the writer.
'use strict';
const {createHash}=require('node:crypto');

function importReceipts(source,target,now=Date.now()) {
  if (source===target) throw Error('Separate account and message databases required');
  const has=name=>source.prepare("SELECT 1 FROM sqlite_master WHERE name=? AND type='table'").get(name);
  const existing=target.prepare('SELECT receipt FROM maiim_pending WHERE account_id=? AND room=? AND message_id=?');
  const insert=target.prepare(`INSERT INTO maiim_pending
    (account_id,viewer,room,message_id,receipt,payload,revision,created,expires,alert)
    VALUES(?,?,?,?,?,?,0,?,?,0)`);
  const mark=target.prepare('INSERT OR IGNORE INTO maiim_delivery_marks VALUES(?,?,NULL)');
  const fingerprint=value=>createHash('sha256').update(value).digest('hex');
  return target.transaction(()=>{
    let imported=0;
    for (const legacy of [true,false]) {
      if (!has(legacy?'studio_mail':'maiim_pending')) continue;
      const records=source.prepare(legacy ?
        `SELECT u.account_id,m.id,m.source,m.message,m.sender,m.payload,m.expires
         FROM studio_mail m JOIN users u ON u.id=m.owner WHERE m.expires>?` :
        `SELECT u.account_id,m.receipt id,m.room source,m.message_id message,m.payload,m.expires
         FROM maiim_pending m JOIN users u ON u.id=m.account_id WHERE m.expires>?`);
      const receipts=source.prepare(legacy?'SELECT receiver FROM studio_ack WHERE id=?':
        'SELECT receiver FROM maiim_delivery_marks WHERE receipt=? AND retry_at IS NULL');
      for (const row of records.iterate(now)) {
        if (!row.account_id) throw Error('Missing account mapping');
        const room='studio:'+row.source;
        const prior=existing.get(row.account_id,room,row.message);
        if (prior && prior.receipt!==row.id) throw Error('Conflicting receipt during cutover');
        if (prior) continue;
        const data=JSON.parse(row.payload);
        if (legacy) data.sender=row.sender;
        insert.run(row.account_id,'retired:'+row.id,room,row.message,row.id,JSON.stringify(data),now,row.expires);
        for (const {receiver} of receipts.iterate(row.id)) {
          if (receiver.startsWith('login:')) mark.run(row.id,'login:'+fingerprint(receiver.slice(6)));
        }
        imported++;
      }
    }
    return imported;
  }).immediate();
}
module.exports={importReceipts};
