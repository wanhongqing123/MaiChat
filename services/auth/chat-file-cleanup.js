'use strict';

// Chat and workstation originals share studio-mail/<account>/<uuid>.bin.
// Retire the object identity in the SAME transaction as routing metadata,
// including request-driven sweeps. No message content or signed URL is kept.
function chatFileCleanup(db,now,storage) {
  db.exec(`CREATE TABLE IF NOT EXISTS chat_object_cleanup(
      owner TEXT NOT NULL, file TEXT NOT NULL, retry_at INTEGER NOT NULL DEFAULT 0,
      PRIMARY KEY(owner,file));
    CREATE INDEX IF NOT EXISTS chat_object_due ON chat_object_cleanup(retry_at);`);
  const expire=[];
  for (const [table,id] of [['studio_files','id'],['maiim_chat_media','file']]) {
    if (!db.prepare("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?").get(table)) continue;
    db.exec(`CREATE TRIGGER IF NOT EXISTS retire_${table} AFTER DELETE ON ${table}
      BEGIN
        INSERT OR IGNORE INTO chat_object_cleanup(owner,file) VALUES(OLD.owner,OLD.${id});
      END;`);
    expire.push(db.prepare(`DELETE FROM ${table} WHERE expires<=?`));
  }
  const due=db.prepare('SELECT owner,file FROM chat_object_cleanup WHERE retry_at<=? ORDER BY retry_at LIMIT 64');
  const retry=db.prepare('UPDATE chat_object_cleanup SET retry_at=? WHERE owner=? AND file=?');
  const done=db.prepare('DELETE FROM chat_object_cleanup WHERE owner=? AND file=?');
  const claim=db.transaction(at=>{
    // Also collect abandoned uploads and quiet accounts with no incoming requests.
    for (const statement of expire) statement.run(at);
    if (!storage?.remove) return [];
    const rows=due.all(at);
    for (const row of rows) retry.run(at+5*60000,row.owner,row.file);
    return rows;
  });
  let running;
  async function sweep() {
    const rows=claim.immediate(now());
    let pending=0;
    // Limit concurrent signer calls and let newer objects progress during failures.
    for (let i=0;i<rows.length;i+=4) {
      await Promise.all(rows.slice(i,i+4).map(async ({owner,file})=>{
        try {
          if (await storage.remove(owner,file) === true) {
            done.run(owner,file);
            return;
          }
        } catch { /* The durable lease expires on error or process restart. */ }
        ++pending;
      }));
    }
    return pending;
  }
  return () => running ??= sweep().finally(()=>{running=undefined;});
}
module.exports={chatFileCleanup};
