'use strict';

// Every room incarnation owns a bounded change index. Message bodies and
// prompt/approval state stay in the original projection, including legacy writes.
const WINDOW = 512;
const MAX_PAGE = 8;
const ok = body => ({statusCode:200,body});
const invalid = () => ({statusCode:400,body:{error:'Invalid room cursor'}});

function installRoomHistory(db) {
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_room_changes (
    account_id TEXT NOT NULL, owner_slot TEXT NOT NULL, session_id TEXT NOT NULL,
    epoch TEXT NOT NULL, seq INTEGER NOT NULL, message_id TEXT NOT NULL,
    PRIMARY KEY(account_id,owner_slot,session_id,epoch,seq)
  ) WITHOUT ROWID`);
}

function roomHistory(db,validId) {
  const scope = 'account_id=? AND owner_slot=? AND session_id=? AND epoch=?';
  const latest = db.prepare(`SELECT COALESCE(MAX(seq),0) n FROM maiim_room_changes WHERE ${scope}`);
  const append = db.prepare('INSERT INTO maiim_room_changes VALUES (?,?,?,?,?,?)');
  const prune = db.prepare(`DELETE FROM maiim_room_changes WHERE ${scope} AND seq<=?`);
  const changed = db.prepare(`SELECT message_id FROM maiim_room_changes WHERE ${scope} AND seq>? ORDER BY seq`);
  const room = db.prepare(`SELECT receipt_epoch,busy,turn_id,login_session_id FROM sync_sessions
    WHERE account_id=? AND slot=? AND session_id=?`);
  const state = db.prepare(`SELECT permissions,questions,question_messages FROM sync_room_state
    WHERE account_id=? AND owner_slot=? AND session_id=?`);
  const page = db.prepare(`SELECT payload FROM sync_room_messages WHERE account_id=? AND owner_slot=?
    AND session_id=? AND message_id<? ORDER BY message_id DESC LIMIT ?`);
  const item = db.prepare(`SELECT payload FROM sync_room_messages WHERE account_id=? AND owner_slot=?
    AND session_id=? AND message_id=?`);

  // Called inside the publish transaction. The empty ID represents a change
  // to room state. A missing row for a changed ID is a tombstone.
  function record(account,slot,session,epoch,ids,stateChanged) {
    if (!epoch || (!ids.length && !stateChanged)) return;
    const key = [account,slot,session,epoch];
    let seq = latest.get(...key).n;
    for (const id of ids) append.run(...key,++seq,id);
    if (stateChanged) append.run(...key,++seq,'');
    if (seq>WINDOW) prune.run(...key,seq-WINDOW);
    return String(seq);
  }

  const read = db.transaction((principal,body) => {
    const {owner_slot:slot,session_id:session,session_epoch:epoch,owner_login:login,
      before='',limit=MAX_PAGE,after}=body;
    if (!validId(slot) || !validId(session) || !validId(epoch) || !validId(login) ||
        !Number.isInteger(limit) || limit<1 || limit>MAX_PAGE ||
        (before!=='' && !validId(before)) || (after!==undefined && (before!=='' ||
        typeof after!=='string' || !/^(0|[1-9][0-9]{0,15})$/.test(after) ||
        !Number.isSafeInteger(Number(after))))) return invalid();
    const key = [principal.accountId,slot,session];
    const owner = room.get(...key);
    if (!owner || owner.login_session_id!==login || owner.receipt_epoch!==epoch)
      return {statusCode:409,body:{error:'Room replaced',errorCode:'SESSION_REPLACED'}};
    const seq = latest.get(...key,epoch).n;
    const revision = {session_epoch:epoch, change_seq:String(seq)};
    if (after===String(seq)) return ok({...revision,mode:'unchanged',after});
    const runtime = state.get(...key);
    const common = {...revision,ok:true,busy:!!owner.busy,turnId:owner.turn_id,
      permissions:JSON.parse(runtime?.permissions || '[]'),questions:JSON.parse(runtime?.questions || '[]'),
      questionMessages:JSON.parse(runtime?.question_messages || '[]')};
    if (after!==undefined && Number(after)<seq && seq-Number(after)<=WINDOW) {
      const rows = changed.all(...key,epoch,Number(after));
      const ids = new Set(rows.map(row=>row.message_id).filter(Boolean));
      // Never advance a cursor over a missing change or a truncated page.
      if (rows.length===seq-Number(after) && ids.size<=MAX_PAGE) {
        const messages = [], deleted = [];
        for (const id of ids) {
          const row = item.get(...key,id);
          if (row) messages.push(JSON.parse(row.payload));
          else deleted.push(id);
        }
        return ok({...common,mode:'delta',after,messages,deleted});
      }
    }
    const rows = page.all(...key,before || '\uffff',limit+1);
    const messages = rows.slice(0,limit).map(row=>JSON.parse(row.payload));
    return ok({...common,mode:after===undefined?'page':'reset',messages,
      next_before:rows.length>limit?messages.at(-1).id:''});
  });
  return {record,read};
}
module.exports = {installRoomHistory,roomHistory};
