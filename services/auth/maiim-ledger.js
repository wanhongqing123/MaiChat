'use strict';

// The independent ledger is the commit point for a group of IM workers.
// A worker holds only a memory replica. Never acknowledge a local change or
// expose a mailbox delivery before the ledger has fenced and committed it.
const {createHash,randomUUID}=require('node:crypto');
const {resetSessionConnections}=require('./session-sync-store');

// Replicate final-reply reservations with mail so takeover cannot re-alert a completed turn.
const TABLES=['sync_devices','sync_sessions','sync_envelopes','sync_message_receipts',
  'sync_room_messages','sync_room_state','maiim_image_grants','maiim_session_receipts','maiim_room_changes',
  'maiim_followers','maiim_pending','maiim_push','maiim_final'];
const PAGE=128;
const invalid=()=>{throw Error('Invalid ledger request');};
const quote=name=>'"'+name.replaceAll('"','""')+'"';
function schema(db) {
  const names=db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'").all();
  if (names.length!==TABLES.length || names.some(({name})=>!TABLES.includes(name))) throw Error('Unrecognized Session schema');
  const mapping=TABLES.map(table=>{
    const columns=db.pragma('table_info('+table+')');
    const fields=columns.map(row=>row.name).sort();
    const key=columns.filter(row=>row.pk).sort((a,b)=>a.pk-b.pk).map(row=>row.name);
    if (!key.length) throw Error('Ledger requires primary keys');
    return {table,fields,key};
  });
  const signature=createHash('sha256').update(JSON.stringify(mapping)).digest('hex');
  return {signature,mapping};
}
const bindings=fields=>fields.map(()=>'?').join(',');
const tuple=fields=>'('+fields.map(quote).join(',')+')';

// Only fixed tables and known column positions cross this boundary. No SQL
// from the network is prepared. Explicit IDs preserve the envelope references.
function tables(db,mapping) {
  return mapping.map(({table,fields,key})=>{
    const remove=db.prepare('DELETE FROM '+table+' WHERE '+tuple(key)+'=('+bindings(key)+')');
    const save=db.prepare('INSERT OR REPLACE INTO '+table+tuple(fields)+' VALUES('+bindings(fields)+')');
    const select='SELECT '+fields.map(quote).join(',')+' FROM '+table;
    const order=' ORDER BY '+key.map(quote).join(',')+' LIMIT '+PAGE;
    const first=db.prepare(select+order).raw();
    const after=db.prepare(select+' WHERE '+tuple(key)+'>('+bindings(key)+')'+order).raw();
    return {
      page(cursor) {
        const rows=[];
        let total=0;
        // A single completed tool result may be hundreds of KiB. Bound
        // hydration by bytes as well as rows, without splitting one row.
        for (const row of cursor ? after.iterate(...cursor) : first.iterate()) {
          rows.push(row);
          total+=Buffer.byteLength(JSON.stringify(row));
          if (total>=1024*1024) break;
        }
        const more=rows.length===PAGE || total>=1024*1024;
        const next=more ? key.map(k=>rows.at(-1)[fields.indexOf(k)]) : null;
        return {rows,next};
      },
      apply(values,deleting=false) {
        if (!Array.isArray(values) || values.length!==(deleting?key:fields).length ||
            values.some(v=>v!==null && typeof v!=='string' && !Number.isSafeInteger(v))) invalid();
        (deleting?remove:save).run(...values);
      }
    };
  });
}

// AFTER triggers share the application's transaction and savepoints. A
// rolled-back operation cannot leave a phantom delivery in the write set.
function capture(db,mapping) {
  // Preserve SQLite TEXT even when a previous expression (e.g. json_object
  // scrubbing a prompt) attached a JSON subtype to that value.
  db.function('maiim_row',{varargs:true},(...values)=>JSON.stringify(values));
  db.exec('CREATE TEMP TABLE maiim_changes(n INTEGER PRIMARY KEY,t INTEGER,removed INTEGER,body TEXT)');
  for (const [index,{table,fields,key}] of mapping.entries()) {
    for (const action of ['INSERT','UPDATE','DELETE']) {
      const deleting=action==='DELETE';
      const values=(deleting?key:fields).map(k=>(deleting?'OLD.':'NEW.')+quote(k));
      db.exec(`CREATE TEMP TRIGGER ledger_${index}_${action} AFTER ${action} ON main.${table}
        BEGIN INSERT INTO maiim_changes(t,removed,body)
          VALUES(${index},${Number(deleting)},maiim_row(${values.join(',')})); END`);
    }
  }
  const drain=db.prepare('SELECT t,removed,body FROM maiim_changes ORDER BY n').raw();
  const clear=db.prepare('DELETE FROM maiim_changes');
  return ()=>{
    const changes=drain.all().map(([t,d,body])=>[t,d,JSON.parse(body)]);
    clear.run();
    return changes;
  };
}

function createLedger(db,{ttl=6000,now=()=>performance.now()}={}) {
  if (!Number.isInteger(ttl) || ttl<100 || ttl>60000) invalid();
  const {signature,mapping}=schema(db);
  const store=tables(db,mapping);
  db.pragma('synchronous = FULL');
  const high=db.prepare("SELECT seq FROM sqlite_sequence WHERE name='sync_envelopes'").pluck();
  let lease;
  const current=()=>lease && now()<lease.expires;
  const answer=()=>({primary:current() && lease.ready?lease.node:null,
    epoch:current()?lease.epoch:null,ttl});
  const reset=db.transaction(()=>resetSessionConnections(db));
  const apply=db.transaction(changes=>{
    for (const item of changes) {
      if (!Array.isArray(item) || item.length!==3) invalid();
      const [id,deleted,values]=item;
      if (!Number.isInteger(id) || !store[id] || (deleted!==0 && deleted!==1)) invalid();
      store[id].apply(values,deleted===1);
    }
  });
  return (node,op,body={})=>{
    if (!/^[a-z0-9_-]{1,64}$/.test(node)) invalid();
    if (op==='status') return answer();
    if (op==='claim') {
      if (body.signature!==signature) throw Error('Schema mismatch');
      if (current()) return answer();
      reset();
      // A fresh random fencing token also invalidates all workers after an
      // authority restart. No deadline supplied by a candidate is trusted.
      lease={node,epoch:randomUUID(),token:randomUUID(),expires:now()+ttl,seq:0,ready:false};
      return {...answer(),token:lease.token,high:high.get()||0};
    }
    if (!current() || lease.node!==node || body.token!==lease.token) return {fenced:true};
    if (op==='page' && !lease.ready) {
      if (!Number.isInteger(body.table) || !store[body.table]) invalid();
      return store[body.table].page(body.cursor);
    }
    if (op==='renew' || op==='ready') {
      if (op==='ready') lease.ready=true;
      lease.expires=now()+ttl;
      return answer();
    }
    if (op==='release') {lease=null;return {released:true};}
    if (op!=='commit' || !lease.ready || body.seq!==lease.seq+1 || !Array.isArray(body.changes))
      return {fenced:true};
    apply(body.changes);
    lease.seq=body.seq;
    return {seq:lease.seq,epoch:lease.epoch};
  };
}

async function restore(db,call,claim) {
  const {mapping}=schema(db);
  const store=tables(db,mapping);
  for (let table=0;table<store.length;table++) {
    let cursor=null;
    do {
      const result=await call('page',{table,cursor});
      if (!Array.isArray(result.rows) || result.rows.length>PAGE) invalid();
      db.transaction(()=>{for (const row of result.rows) store[table].apply(row);})();
      cursor=result.next;
    } while (cursor);
  }
  // Deleted envelopes must not cause a new worker to reuse their IDs.
  if (claim.high) {
    db.prepare("DELETE FROM sqlite_sequence WHERE name='sync_envelopes'").run();
    db.prepare("INSERT INTO sqlite_sequence(name,seq) VALUES('sync_envelopes',?)").run(claim.high);
  }
  return capture(db,mapping);
}

module.exports={createLedger,restore,schema};
