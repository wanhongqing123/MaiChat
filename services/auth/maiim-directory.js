'use strict';

// A control-plane index, not a Session writer. Only public catalog columns
// and connection generations belong here. No operations, tokens or history.
const {randomUUID}=require('node:crypto');
const {createInternalServer,credentials,members}=require('./maiim-coordination');
const {DEVICE_SLOTS,ONLINE_TIMEOUT_MS}=require('./session-sync-service');

const identifier=value=>typeof value==='string' && /^[A-Za-z0-9_-]{1,128}$/.test(value);
const select=(row,keys)=>Object.fromEntries(keys.filter(key=>Object.hasOwn(row,key)).map(key=>[key,row[key]]));
const deviceKeys=['device_slot','device_name','device_id','login_session_id','invoke_epoch'];
const sessionKeys=['id','title','updated_at','busy','turnId','session_epoch','invoke_epoch',
  'maiim_controls','maiim_parts','attention','change_seq'];

const proofKeys=['id','session_epoch','invoke_epoch','maiim_controls'];
function createDirectory(now=Date.now,filename=':memory:',permitted,authority) {
  // One authority, one file. Reopening does not reset deadlines. Exclude
  // grants issued in the future and databases from other services.
  const Database=require('better-sqlite3');
  const pinned=authority!==undefined;
  if (pinned && (!authority || !filename || filename===':memory:')) throw Error('Expected durable directory');
  const db=new Database(filename,{timeout:500,fileMustExist:pinned});
  try {
    db.pragma('locking_mode = EXCLUSIVE');
    const tables=db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'").all();
    if (tables.some(row=>!['maiim_routes','maiim_directory_identity'].includes(row.name))) throw Error('Dedicated directory database required');
    // Reject the wrong store before migration, expiry or removing old members.
    if (pinned && (!tables.some(row=>row.name==='maiim_directory_identity') ||
        db.prepare('SELECT id FROM maiim_directory_identity WHERE singleton=1').pluck().get()!==authority))
      throw Error('Unexpected directory store');
    db.pragma('journal_mode = WAL');
    db.pragma('synchronous = FULL');
    db.exec(`CREATE TABLE IF NOT EXISTS maiim_routes(account_id TEXT,slot TEXT,node TEXT,generation TEXT,
      device TEXT,sessions TEXT,deadline INTEGER,offline INTEGER,PRIMARY KEY(account_id,slot));
      CREATE INDEX IF NOT EXISTS maiim_route_deadline ON maiim_routes(deadline);
      CREATE TABLE IF NOT EXISTS maiim_directory_identity (singleton INTEGER PRIMARY KEY CHECK(singleton=1),
        id TEXT NOT NULL)`);
    db.prepare('INSERT OR IGNORE INTO maiim_directory_identity VALUES(1,?)').run(randomUUID());
    if (permitted) {
      const remove=db.prepare('DELETE FROM maiim_routes WHERE node=?');
      for (const {node} of db.prepare('SELECT DISTINCT node FROM maiim_routes').all())
        if (!permitted.has(node)) remove.run(node);
    }
  } catch (error) {db.close();throw error;}
  const expire=db.prepare('DELETE FROM maiim_routes WHERE deadline<=? OR deadline>?');
  const cleanup=()=>{const time=now();expire.run(time,time+ONLINE_TIMEOUT_MS);};
  cleanup();
  const list=db.prepare(`SELECT node,generation,device,CASE WHEN ? OR slot=? THEN sessions END AS sessions
    FROM maiim_routes WHERE account_id=? AND deadline>? AND deadline<=? AND (offline=0 OR ?) ORDER BY slot`);
  const get=db.prepare(`SELECT node,generation,device,offline FROM maiim_routes
    WHERE account_id=? AND slot=? AND deadline>? AND deadline<=?`);
  const save=db.prepare('INSERT OR REPLACE INTO maiim_routes VALUES(?,?,?,?,?,?,?,0)');
  const renew=db.prepare('UPDATE maiim_routes SET deadline=? WHERE account_id=? AND slot=?');
  const leave=db.prepare('UPDATE maiim_routes SET offline=1 WHERE account_id=? AND slot=?');
  function handle(node,op,{account,slot,previous,device,sessions}) {
    if (!identifier(account)) throw Error('Invalid account');
    const time=now(),deadline=time+ONLINE_TIMEOUT_MS;
    if (op==='view' || op==='catalog' || op==='prior') {
      const rows=list.all(Number(op==='catalog'),op==='prior'?slot??null:null,account,time,deadline,Number(op==='prior'));
      return {routes:rows.map(row=>{
        const route={node:row.node,generation:row.generation,device:JSON.parse(row.device)};
        if (row.sessions) {
          const rooms=JSON.parse(row.sessions);
          route.sessions=op==='prior'?rooms.map(room=>select(room,proofKeys)):rooms;
        }
        return route;
      })};
    }
    if (!DEVICE_SLOTS.has(slot)) throw Error('Invalid device slot');
    const current=get.get(account,slot,time,deadline);
    // Late renewals and closes from an old socket cannot evict a replacement.
    if ((current?.generation??null)!==previous || (op!=='bind' && (current?.node!==node || current.offline)))
      return {stale:true};
    if (op==='leave') {
      leave.run(account,slot);
      return {ok:true};
    }
    if (op==='renew') {
      renew.run(deadline,account,slot);
      return {generation:previous};
    }
    if (!['bind','update'].includes(op) || device?.device_slot!==slot || !identifier(device.device_id) ||
        !identifier(device.login_session_id) || !Array.isArray(sessions) || sessions.length>4096 ||
        sessions.some(row=>!identifier(row?.id))) throw Error('Invalid device catalog');
    if (op==='update') {
      const stored=JSON.parse(current.device);
      if (device.login_session_id!==stored.login_session_id || device.device_id!==stored.device_id) return {stale:true};
    }
    const generation=op==='bind'?randomUUID():previous;
    save.run(account,slot,node,generation,JSON.stringify(select(device,deviceKeys)),
      JSON.stringify(sessions.map(row=>select(row,sessionKeys))),deadline);
    return {generation};
  }
  const id=db.prepare('SELECT id FROM maiim_directory_identity WHERE singleton=1').pluck().get();
  return {id,handle,cleanup,close:()=>db.close()};
}

function createDirectoryServer({identity,allowed,filename,authority}) {
  const directory=createDirectory(Date.now,filename,new Set(allowed.values()),authority);
  const server=createInternalServer({identity,allowed,handle(node,op,body) {
    if ((authority || body.authority!==undefined) && body.authority!==directory.id)
      throw Error('Wrong directory');
    const result=directory.handle(node,op,body);
    return body.authority?{...result,authority:directory.id}:result;
  },
    operations:['view','catalog','prior','bind','renew','update','leave']});
  const cleanup=setInterval(directory.cleanup,ONLINE_TIMEOUT_MS);
  cleanup.unref();
  server.once('close',()=>{clearInterval(cleanup);directory.close();});
  return server;
}
function startDirectory(env) {
  const port=Number(env.MAIIM_DIRECTORY_PORT);
  if (env.MAIIM_PEER_PREVIEW!=='1' || !Number.isInteger(port) || port<1 || port>65535)
    throw Error('Invalid preview directory configuration');
  const server=createDirectoryServer({identity:credentials(env),allowed:members(env.MAIIM_MEMBERS),
    filename:env.MAIIM_DIRECTORY_DB,authority:env.MAIIM_DIRECTORY_ID});
  server.listen(port,env.MAIIM_DIRECTORY_HOST||'127.0.0.1');
  return server;
}
module.exports={createDirectory,createDirectoryServer,startDirectory};
