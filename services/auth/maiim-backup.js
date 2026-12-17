'use strict';

// Offline operator command. Both backup and restore write a new path only.
// Promotion of a restored writer requires the previous writer to be fenced.
const Database = require('better-sqlite3');
const fs = require('node:fs');
async function snapshot(source,destination) {
  const input = new Database(source,{readonly:true,fileMustExist:true});
  let created = false;
  try {
    if (!input.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name='maiim_session_receipts'").get())
      throw new Error('Expected a MaiIM Session database');
    fs.closeSync(fs.openSync(destination,'wx',0o600));
    created = true;
    await input.backup(destination);
    const copy = new Database(destination,{readonly:true,fileMustExist:true});
    try {
      if (copy.pragma('integrity_check',{simple:true})!=='ok' || copy.pragma('foreign_key_check').length)
        throw new Error('Session database verification failed');
    } finally { copy.close(); }
  } catch (error) {
    if (created) fs.unlinkSync(destination);
    throw error;
  } finally { input.close(); }
}
if (require.main===module) {
  const [, ,source,destination] = process.argv;
  snapshot(source,destination).then(()=>console.log('Verified Session snapshot'),()=>{
    console.error('Session snapshot failed. Check source, destination and disk space.');
    process.exitCode=1;
  });
}
module.exports={snapshot};
