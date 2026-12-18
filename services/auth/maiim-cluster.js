'use strict';

// All public IPs stay usable. A local nginx connection (HTTP/WSS) or a
// native QUIC/TLS session is pinned to exactly one elected worker. Term
// changes tear down old streams; bytes are never replayed into a new term.
const net=require('node:net');
const {X509Certificate}=require('node:crypto');
const tls=require('node:tls');
const {once}=require('node:events');
const {WebSocket}=require('ws');
const {createServer,createAccountAuthorizer,createFriendAccess}=require('./session-sync-server');
const {listenTls,listenQuic}=require('./maiim-quic');
const {createClient,credentials,members}=require('./maiim-coordination');
const {createCandidate}=require('./maiim-candidate');

function routes(raw,allowed) {
  const result=new Map();
  const nodes=JSON.parse(raw);
  for (const [fingerprint,id] of allowed) {
    const url=new URL(nodes[id]);
    if (url.protocol!=='https:' || url.pathname!=='/' || url.search || url.hash || url.username || url.password)
      throw Error('Invalid worker address');
    result.set(id,{url,fingerprint});
  }
  return result;
}

function tlsOptions(peer,identity) {
  return {...identity,rejectUnauthorized:true,checkServerIdentity:(name,cert)=>{
    const error=tls.checkServerIdentity(name,cert);
    if (error) return error;
    if (cert.fingerprint256.replaceAll(':','').toLowerCase()!==peer.fingerprint)
      return Error('Unexpected Session worker');
  }};
}

function frontDoor({identity,workers,verify}) {
  const streams=new Set();
  let destination;
  function route(id,epoch) {
    const peer=workers.get(id);
    if (destination?.peer===peer && destination?.epoch===epoch) return;
    destination=peer?{peer,epoch}:null;
    for (const close of [...streams]) close();
  }

  // TLS protects the private hop as well as the public transport. The only
  // addresses dialled are pinned in the operator's local worker directory.
  const http=net.createServer({pauseOnConnect:true},incoming=>{
    if (!destination) return incoming.end('HTTP/1.1 503 Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n');
    const {peer}=destination;
    const {hostname,port}=peer.url;
    const socket=tls.connect({...tlsOptions(peer,identity),host:hostname,port:Number(port||443),
      servername:net.isIP(hostname)?undefined:hostname});
    const close=()=>{streams.delete(close);incoming.destroy();socket.destroy();};
    streams.add(close);
    socket.setTimeout(4500,close);
    socket.once('secureConnect',()=>{
      socket.setTimeout(0);
      incoming.pipe(socket).pipe(incoming);
    });
    for (const side of [socket,incoming]) {side.on('error',close);side.on('close',close);}
  });
  http.maxConnections=1024;

  async function authorize(headers,client) {
    const selected=destination;
    if (!selected) return null;
    const principal=await verify(headers);
    if (!principal?.accountId || !principal.slot || !principal.loginSessionId ||
        selected!==destination || client.destroyed) return null;
    const {peer}=selected;
    const url=new URL('/v1/session-sync/ws',peer.url);
    url.protocol='wss:';
    const socket=new WebSocket(url,{...tlsOptions(peer,identity),agent:false,headers,
      handshakeTimeout:4500,perMessageDeflate:false,maxPayload:1024*1024});
    const close=()=>socket.terminate();
    streams.add(close);
    client.once('close',close);
    socket.once('close',()=>streams.delete(close));
    socket.on('error',close);
    await once(socket,'open');
    // There is no upstream traffic before the client registers presence.
    return {...principal,worker:socket};
  }

  function connect(client,_,{worker}) {
    const close=()=>{client.terminate();worker.terminate();};
    if (worker.readyState!==WebSocket.OPEN) return close();
    const forward=(from,to)=>from.on('message',(payload,binary)=>{
      if (to.readyState!==WebSocket.OPEN || to.bufferedAmount>1024*1024) return close();
      to.send(binary?payload:payload.toString('utf8'));
    });
    forward(client,worker);
    forward(worker,client);
    let alive=true;
    const timer=setInterval(()=>{
      if (!alive) return close();
      alive=false;
      client.ping();
    },25000);
    client.on('pong',()=>{alive=true;});
    for (const side of [client,worker]) side.once('close',()=>{clearInterval(timer);close();});
  }
  return {http,route,authorize,connect};
}

async function startClusterNode({id,call,identity,allowed,workers,authorize,friendAccess,
                                 privateHost,privatePort,httpPort,tcp,quic,pollMs,onError}) {
  const self=workers.get(id);
  const ownPin=new X509Certificate(identity.cert).fingerprint256.replaceAll(':','').toLowerCase();
  if (!self || self.fingerprint!==ownPin) throw Error('Unregistered Session candidate');
  const front=frontDoor({identity,workers,verify:authorize});
  const ingress=[];
  const connections=new Set();
  let active;
  // Only a node in the same authenticated group can connect to a writer.
  // The public Bearer is then checked by the ordinary account authorizer.
  const internal=tls.createServer({...identity,requestCert:true,rejectUnauthorized:true,
    handshakeTimeout:4000},socket=>{
    const hash=socket.getPeerCertificate().fingerprint256?.replaceAll(':','').toLowerCase();
    if (!socket.authorized || !allowed.has(hash) || !active?.valid()) return socket.destroy();
    connections.add(socket);
    socket.once('close',()=>connections.delete(socket));
    active.server.emit('connection',socket);
  });
  internal.maxConnections=4096;
  const node=createCandidate({
    id,call,authorize,friendAccess,pollMs,onError,route:front.route,
    activate:async(service,valid)=>{
      const server=createServer(service,async headers=>valid()?authorize(headers):null);
      active={server,valid};
      const close=()=>{
        active=undefined;
        for (const socket of connections) socket.destroy();
        void server.drainSessions();
      };
      return {close,healthy:()=>internal.listening && front.http.listening};
    }
  });
  const close=async()=>{
    await node.stop();
    front.route(null);
    for (const entry of ingress) entry.close();
    internal.close();
    front.http.close();
  };
  try {
    internal.listen(privatePort,privateHost);
    await once(internal,'listening');
    front.http.listen(httpPort,'127.0.0.1');
    await once(front.http,'listening');
    if (tcp) ingress.push(listenTls(tcp,front.authorize,front.connect));
    if (quic) ingress.push(listenQuic(quic,front.authorize,front.connect));
    await Promise.all(ingress.map(entry=>entry.listening));
    await node.start();
    return {active:node.active,close,port:front.http.address().port};
  } catch (error) { await close(); throw error; }
}

async function start(env) {
  const identity=credentials(env);
  const allowed=members(env.MAIIM_MEMBERS);
  const workers=routes(env.MAIIM_WORKERS,allowed);
  const id=env.MAIIM_NODE_ID;
  const privatePort=Number(env.MAIIM_WORKER_PORT||9141);
  const httpPort=Number(env.MAICHAT_SESSION_SYNC_PORT||9102);
  const auth=new URL(env.MAIIM_AUTH_ORIGIN||'http://127.0.0.1:9100');
  if ((auth.protocol!=='https:' && !(auth.protocol==='http:' && auth.hostname==='127.0.0.1')) ||
      auth.username || auth.password || auth.search || auth.hash) throw Error('Invalid account origin');
  const origin=auth.href.replace(/\/$/,'');
  const ledger=createClient({address:env.MAIIM_LEDGER_URL,identity});
  const node=await startClusterNode({identity,allowed,workers,id,privatePort,httpPort,
    privateHost:env.MAIIM_WORKER_HOST||'127.0.0.1',call:ledger.call,
    authorize:createAccountAuthorizer(origin),friendAccess:createFriendAccess(origin),
    tcp:env.MAIIM_TCP_PORT?{host:env.MAIIM_TCP_HOST,port:Number(env.MAIIM_TCP_PORT),
      certificate:env.MAIIM_TCP_CERT||env.MAIIM_QUIC_CERT,key:env.MAIIM_TCP_KEY||env.MAIIM_QUIC_KEY}:undefined,
    quic:env.MAIIM_QUIC_PORT?{host:env.MAIIM_QUIC_HOST,port:Number(env.MAIIM_QUIC_PORT),
      executable:env.MAIIM_QUIC_EXECUTABLE,certificate:env.MAIIM_QUIC_CERT,key:env.MAIIM_QUIC_KEY}:undefined,
    onError:stage=>console.error('Session node waiting for '+stage)
  });
  process.once('SIGTERM',async()=>{await node.close();ledger.close();});
  return node;
}
module.exports={startClusterNode,start,routes};
