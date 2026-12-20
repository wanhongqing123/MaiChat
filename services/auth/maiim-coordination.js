'use strict';

// Private mutual-TLS link between the Session candidates and their single
// durable ledger. Never put a lease token in a URL, metric, error or log.
const fs=require('node:fs');
const https=require('node:https');
const {openSessionSyncStore}=require('./session-sync-store');
const {createLedger}=require('./maiim-ledger');

function credentials(env) {
  return {minVersion:'TLSv1.3',ca:fs.readFileSync(env.MAIIM_CLUSTER_CA),
    key:fs.readFileSync(env.MAIIM_CLUSTER_KEY),cert:fs.readFileSync(env.MAIIM_CLUSTER_CERT)};
}

function members(raw) {
  const config=JSON.parse(raw);
  const result=new Map();
  for (const [id,hash] of Object.entries(config)) {
    const fingerprint=typeof hash==='string'?hash.replaceAll(':','').toLowerCase():'';
    if (!/^[a-z0-9_-]{1,64}$/.test(id) || !/^[a-f0-9]{64}$/.test(fingerprint) ||
        result.has(fingerprint)) throw Error('Invalid IM member configuration');
    result.set(fingerprint,id);
  }
  if (result.size<2) throw Error('At least two IM nodes are required');
  return result;
}
const limit=16*1024*1024;
async function parse(input) {
  const chunks=[];
  let size=0;
  for await (const chunk of input) {
    size+=chunk.length;
    if (size>limit) throw Error('Oversized ledger frame');
    chunks.push(chunk);
  }
  return JSON.parse(Buffer.concat(chunks,size));
}
// Share the authenticated transport, not the ledger's authority. Each listener
// has its own closed operation list and derives caller identity from mTLS.
function createInternalServer({identity,allowed,operations,handle}) {
  const server=https.createServer({...identity,requestCert:true,rejectUnauthorized:true,
    handshakeTimeout:5000,requestTimeout:10000,headersTimeout:5000},async(req,res)=>{
    res.setHeader('Cache-Control','no-store');
    res.setHeader('Content-Type','application/json');
    const fail=code=>{res.writeHead(code);res.end('{}');};
    try {
      const peer=req.socket.getPeerCertificate().fingerprint256?.replaceAll(':','').toLowerCase();
      if (!req.socket.authorized || !allowed.has(peer)) return fail(403);
      const path=/^\/internal\/maiim\/([a-z]+)$/.exec(req.url);
      if (req.method!=='POST' || !path || !operations.includes(path[1])) return fail(404);
      const request=await parse(req);
      if (!request || Array.isArray(request) || typeof request!=='object') return fail(400);
      const reply=await handle(allowed.get(peer),path[1],request);
      res.end(JSON.stringify(reply));
    } catch {fail(503);}
  });
  server.keepAliveTimeout=30000;
  return server;
}
function createLedgerServer({db,identity,allowed,ttl}) {
  return createInternalServer({identity,allowed,handle:createLedger(db,{ttl}),
    operations:['claim','renew','ready','commit','page','status','release']});
}
function createClient({address,identity,timeout=2500,maxSockets=4}) {
  const origin=new URL(address);
  if (origin.protocol!=='https:' || origin.username || origin.password ||
      origin.pathname!=='/' || origin.search || origin.hash) throw Error('Invalid ledger origin');
  const agent=new https.Agent({...identity,rejectUnauthorized:true,keepAlive:true,maxSockets});
  function call(op,body={}) {
    return new Promise((resolve,reject)=>{
      const bytes=Buffer.from(JSON.stringify(body));
      if (bytes.length>limit) return reject(Error('Oversized commit'));
      const req=https.request(new URL('/internal/maiim/'+op,origin),{agent,method:'POST',
        signal:AbortSignal.timeout(timeout),
        headers:{'Content-Type':'application/json','Content-Length':bytes.length}},async res=>{
        try {
          if (res.statusCode!==200) {
            res.resume();
            throw Error('Rejected');
          }
          resolve(await parse(res));
        } catch {reject(Error('Ledger request failed'));}
      });
      req.on('error',()=>reject(Error('Ledger unavailable')));
      req.end(bytes);
    });
  }
  return {call,close:()=>agent.destroy()};
}
function startLedger(env) {
  const port=Number(env.MAIIM_LEDGER_PORT||9140);
  if (!env.MAIIM_LEDGER_DB || !Number.isInteger(port) || port<1 || port>65535)
    throw Error('Invalid ledger configuration');
  const identity=credentials(env),allowed=members(env.MAIIM_MEMBERS);
  const db=openSessionSyncStore(env.MAIIM_LEDGER_DB,{exclusive:true});
  const ledger=createLedgerServer({db,identity,allowed,ttl:Number(env.MAIIM_LEASE_MS||6000)});
  ledger.listen(port,env.MAIIM_LEDGER_HOST||'127.0.0.1');
  ledger.once('close',()=>db.close());
  return ledger;
}

if (require.main===module) startLedger(process.env);
module.exports={credentials,members,createInternalServer,createLedgerServer,createClient,startLedger};
