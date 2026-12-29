'use strict';

// The queue owns delivery. APNs only signals that a previously followed
// Session has mail. Only a directory lookup key leaves the service, never
// the prompt, reply, account, device name, session title or raw session ID.
const {createPrivateKey,sign}=require('node:crypto');
const {readFileSync}=require('node:fs');
const http2=require('node:http2');

function appleProvider(env,connect=http2.connect,now=Date.now) {
  const {MAIIM_APNS_TEAM:team,MAIIM_APNS_KEY_ID:kid,MAIIM_APNS_ENV:mode,
    MAIIM_APNS_KEY_FILE:file}=env;
  if (!file && !team && !kid && !mode) return null;
  if (![kid,team].every(v=>typeof v==='string' && /^[A-Z0-9]{10}$/.test(v)) ||
      !['sandbox','production'].includes(mode) || !file) throw Error('Incomplete Session APNs configuration');
  const key=createPrivateKey(readFileSync(file));
  if (key.asymmetricKeyType!=='ec' || key.asymmetricKeyDetails.namedCurve!=='prime256v1')
    throw Error('Invalid Session APNs key');
  const host=mode==='sandbox'?'https://api.sandbox.push.apple.com':'https://api.push.apple.com';
  const encode=value=>Buffer.from(JSON.stringify(value)).toString('base64url');
  let connection,auth,renew=0;
  const close=()=>{connection?.destroy();connection=undefined;};
  function send(token,summary={}) {
    if (!summary.chat && !/^[a-f0-9]{64}$/.test(summary.room || ''))
      throw Error('Missing Session notification route');
    const time=now();
    if (!auth || time>=renew) {
      const data=encode({alg:'ES256',kid})+'.'+encode({iss:team,iat:Math.floor(time/1000)});
      auth=data+'.'+sign('sha256',Buffer.from(data),{key,dsaEncoding:'ieee-p1363'}).toString('base64url');
      renew=time+45*60*1000;
    }
    if (!connection || connection.closed || connection.destroyed) {
      connection=connect(host);
      connection.on('error',()=>{}); // Never log request headers or the device URL.
      const current=connection;
      current.setTimeout(60000,()=>current.close());
    }
    return new Promise(resolve=>{
      let status=0;
      const stream=connection.request({':method':'POST',':path':'/3/device/'+token,
        authorization:'bearer '+auth,'apns-topic':'com.kongshang.maichat','apns-push-type':'alert',
        'apns-expiration':'0','apns-collapse-id':summary.chat?'maiim-chat-summary':summary.room});
      stream.setTimeout(8000,()=>stream.destroy());
      stream.on('response',headers=>{status=headers[':status'];});
      stream.on('error',()=>resolve(0));
      stream.on('close',()=>resolve(status));
      stream.resume();
      stream.end(JSON.stringify(summary.chat ? {
        aps:{alert:{title:'麦作',body:'你有新消息'},sound:'default',badge:summary.badge},maiim_chat:true
      } : summary.studio ? {
        aps:{alert:{title:'MaiStudio',body:'工作站会话有新回复'},sound:'default'},
        maiim_studio:true,maiim_room:summary.room
      } : {aps:{alert:{title:'创作中心',body:'远端会话有新回复'},sound:'default'},
        maiim_session:true,maiim_room:summary.room}));
    });
  }
  return {send,close,mode};
}

// This adapter runs alongside the standalone writer only. An exclusive
// writer must own these changes when using a replicated delivery store.
function sessionPush(db,provider,now=Date.now,options=null,studioEnabled=false) {
  if (!provider) return null;
  const studio=studioEnabled ? require('./maiim-studio-push').studioPush(db,now) : null;
  const chat=options && require('./maiim-chat-push').chatPush(db,now,options);
  const bind=db.transaction((principal,viewer,registration)=>{
    const {accountId,slot,loginSessionId}=principal;
    if (!['ios_phone','tablet'].includes(slot) || !registration) return;
    if (registration.enabled===false) {
      db.prepare('DELETE FROM maiim_push WHERE account_id=? AND viewer=?').run(accountId,viewer);
      return;
    }
    const {token,mode}=registration;
    if (registration.enabled!==true || mode!==provider.mode || typeof token!=='string' ||
        !/^(?:[0-9a-f]{2}){16,128}$/.test(token)) return;
    // APNs can reuse this installation after an account switch. Never
    // route a previous account's notifications to the newly bound token.
    db.prepare('DELETE FROM maiim_push WHERE token=? AND (account_id<>? OR viewer<>?)').run(token,accountId,viewer);
    db.prepare(`INSERT INTO maiim_push(account_id,viewer,slot,login,token,until_at,retry_at)
      VALUES(?,?,?,?,?,?,0) ON CONFLICT(account_id,viewer) DO UPDATE SET
      retry_at=CASE WHEN login=excluded.login AND token=excluded.token THEN retry_at ELSE 0 END,
      login=excluded.login,token=excluded.token,until_at=excluded.until_at`)
      .run(accountId,viewer,slot,loginSessionId,token,now()+7*86400000);
    studio?.bind(principal,viewer,registration.studio===true);
    chat?.bind(principal,viewer,registration.chat===true);
  });
  // One room per installation per tick keeps the existing per-device
  // retry budget. A successful push only consumes that room's alerts.
  const next=db.prepare(`SELECT * FROM (
    SELECT p.account_id,p.viewer,p.login,p.token,m.room,MIN(m.created) AS created,MAX(m.created) AS through,
      ROW_NUMBER() OVER (PARTITION BY p.account_id,p.viewer ORDER BY MIN(m.created),m.room) AS position
    FROM maiim_push p JOIN sync_devices d ON d.account_id=p.account_id AND d.slot=p.slot AND d.login_session_id=p.login
    JOIN maiim_pending m ON m.account_id=p.account_id AND m.viewer=p.viewer
    WHERE p.until_at>? AND p.retry_at<=? AND m.expires>? AND m.alert=4 AND m.created<=?
    GROUP BY p.account_id,p.viewer,m.room) WHERE position=1 ORDER BY created LIMIT 16`);
  // Presence may replace an installation while APNs is replying. Only the
  // registration that started this attempt can consume or cancel its alert.
  const claim=db.prepare(`UPDATE maiim_push SET retry_at=?
    WHERE account_id=? AND viewer=? AND login=? AND token=? AND retry_at<=?`);
  const release=db.prepare(`UPDATE maiim_push SET retry_at=0
    WHERE account_id=? AND viewer=? AND login=? AND token=? AND retry_at=?`);
  const remove=db.prepare(`DELETE FROM maiim_push
    WHERE account_id=? AND viewer=? AND login=? AND token=? AND retry_at=?`);
  const sent=db.prepare('UPDATE maiim_pending SET alert=0 WHERE account_id=? AND viewer=? AND room=? AND created<=?');
  const finish=db.transaction((entry,args,deadline,status)=>{
    if (entry.studio && !studio.current(entry)) return;
    if (status===410) remove.run(...args,deadline);
    if (status!==200 || !release.run(...args,deadline).changes) return;
    if (entry.studio) studio.sent(entry);
    else sent.run(entry.account_id,entry.viewer,entry.room,entry.through);
  });
  let running=false,closed=false;
  async function tick() {
    if (closed || running) return;
    running=true;
    try {
      const at=now();
      db.prepare('DELETE FROM maiim_push WHERE until_at<=?').run(at);
      // One lease and one room per device across all Agent sources. Give
      // foreground ACKs the same grace period and prefer the oldest final.
      const cutoff=at-3000, batches=new Map();
      const rows=next.all(at,at,at,cutoff).concat(studio?.candidates(at,cutoff)??[]);
      for (const row of rows.sort((a,b)=>a.created-b.created)) {
        const batch=batches.get(row.token);
        if (!batch && batches.size<16)
          batches.set(row.token,{...row,receipts:row.studio?[row.receipt]:[]});
        else if (batch?.studio && row.studio && batch.room===row.room)
          batch.receipts.push(row.receipt);
      }
      await Promise.all([...batches.values()].map(async entry=>{
        const args=[entry.account_id,entry.viewer,entry.login,entry.token];
        const deadline=at+60000;
        if (!claim.run(deadline,...args,at).changes) return;
        const start=performance.now();
        let status;
        try { status=await provider.send(entry.token,{room:entry.room,...(entry.studio?{studio:true}:{})}); }
        catch { return; }
        finally { if (entry.studio) studio.report(entry,status,start); }
        if (!closed && db.open) finish(entry,args,deadline,status);
      }));
      if (!closed && db.open && chat) await chat.tick(provider,()=>closed);
    } finally { running=false; }
  }
  return {bind,tick,close(){closed=true;provider.close();}};
}
module.exports={appleProvider,sessionPush};
