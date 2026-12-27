'use strict';

// Only an explicit chat registration shares this installation's APNs token.
// A Session-only build, another login or an account outside the trial gets
// no ordinary-chat notifications. The queue stays the source of truth.
function chatPush(db,now,options) {
  db.exec(`CREATE TABLE IF NOT EXISTS maiim_chat_push(
    account_id TEXT,viewer TEXT,im TEXT NOT NULL,PRIMARY KEY(account_id,viewer),
    FOREIGN KEY(account_id,viewer) REFERENCES maiim_push(account_id,viewer) ON DELETE CASCADE);
    CREATE TABLE IF NOT EXISTS maiim_chat_alerts(
    account_id TEXT,viewer TEXT,receipt TEXT REFERENCES maiim_pending(receipt) ON DELETE CASCADE ON UPDATE CASCADE,
    PRIMARY KEY(account_id,viewer,receipt),
    FOREIGN KEY(account_id,viewer) REFERENCES maiim_chat_push(account_id,viewer) ON DELETE CASCADE)`);
  const clear=db.prepare('DELETE FROM maiim_chat_push WHERE account_id=? AND viewer=?');
  const allow=id=>!options.trialAccounts || options.trialAccounts.has(id);
  const register=db.prepare('INSERT OR IGNORE INTO maiim_chat_push VALUES(?,?,?)');
  const installs=db.prepare(`SELECT p.*,c.im FROM maiim_push p
    JOIN sync_devices d ON d.account_id=p.account_id AND d.slot=p.slot AND d.login_session_id=p.login
    JOIN maiim_chat_push c ON c.account_id=p.account_id AND c.viewer=p.viewer
    WHERE p.until_at>? AND p.retry_at<=?`);
  const messages=db.prepare(`SELECT m.receipt,m.room,m.created,s.muted,
    EXISTS(SELECT 1 FROM maiim_chat_alerts a WHERE a.account_id=@id AND a.viewer=@viewer AND a.receipt=m.receipt) AS notified,
    EXISTS(SELECT 1 FROM maiim_delivery_marks d WHERE d.receipt=m.receipt AND d.receiver=@login AND d.retry_at IS NULL) AS acked
    FROM maiim_pending m LEFT JOIN maiim_chat_settings s ON s.owner=@im AND s.room=m.room
    WHERE m.account_id=@mailbox AND m.viewer='ordinary' AND m.expires>@now AND m.revision>=0
    AND NOT EXISTS(SELECT 1 FROM maiim_chat_reads WHERE reader=m.account_id AND message=m.message_id)
    AND NOT EXISTS(SELECT 1 FROM maiim_chat_blocks WHERE owner=@im AND 'direct:'||peer=m.room)`);
  const joined=db.prepare('SELECT 1 FROM maiim_group_members WHERE group_id=? AND member=?');
  const current=db.prepare(`SELECT 1 FROM maiim_push p JOIN maiim_chat_push c USING(account_id,viewer)
    WHERE p.account_id=? AND p.viewer=? AND p.login=? AND p.token=? AND c.im=?`);
  const mark=db.prepare(`INSERT OR IGNORE INTO maiim_chat_alerts SELECT ?,?,receipt FROM maiim_pending WHERE receipt=?`);
  const retry=db.prepare('UPDATE maiim_push SET retry_at=? WHERE account_id=? AND viewer=? AND token=?');
  const finish=db.transaction((p,rows,status)=>{
    const args=[p.account_id,p.viewer,p.token];
    if (!current.get(p.account_id,p.viewer,p.login,p.token,p.im)) return;
    if (status===410) db.prepare('DELETE FROM maiim_push WHERE account_id=? AND viewer=? AND token=?').run(...args);
    if (status!==200) return;
    for (const row of rows) mark.run(p.account_id,p.viewer,row.receipt);
    retry.run(0,...args);
  });
  return {
    bind(p,viewer,enabled) {
      if (enabled && p.imUserId && allow(p.accountId)) register.run(p.accountId,viewer,p.imUserId);
      else clear.run(p.accountId,viewer);
    },
    async tick(provider,closed) {
      const at=now();
      const pending=[];
      for (const p of installs.all(at,at)) {
        if (!allow(p.account_id)) continue;
        const visible=messages.all({id:p.account_id,viewer:p.viewer,login:'chat-login:'+p.login,
          im:p.im,mailbox:'chat:'+p.im,now:at}).filter(m=>{
          if (!m.room.startsWith('group:')) return true;
          const group=m.room.slice(6);
          return group.startsWith('mig_') ? !!joined.get(group,p.im) : options.groupMembers?.(group)?.includes(p.im);
        });
        const rows=visible.filter(m=>!m.notified && !m.acked && !m.muted && m.created<=at-3000);
        if (!rows.length) continue;
        retry.run(at+60000,p.account_id,p.viewer,p.token);
        pending.push((async()=>{
          try {
            const status=await provider.send(p.token,{chat:true,badge:visible.length});
            if (!closed() && db.open) finish(p,rows,status);
          } catch { /* Retry later without logging the device token. */ }
        })());
        if (pending.length===16) break;
      }
      await Promise.all(pending);
    }
  };
}
module.exports={chatPush};
