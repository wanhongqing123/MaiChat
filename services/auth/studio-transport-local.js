// Local integration only. All ports bind IPv4 loopback. The CONNECT test
// endpoint has exactly one hard-coded destination, this fixture's WSS server.
'use strict';
const fs=require('node:fs'),path=require('node:path'),os=require('node:os');
const {once}=require('node:events');
const {execFileSync}=require('node:child_process');
const {attachWebSocket}=require('./session-sync-server');

async function start(sync,{mode='quic',executable}={}) {
  if (!['quic','wss','tls'].includes(mode)) throw Error('Invalid test transport');
  const directory=fs.mkdtempSync(path.join(os.tmpdir(),'studio-local-'));
  const certificate=path.join(directory,'cert.pem'),key=path.join(directory,'key.pem');
  const events=[],sockets=new Set();
  const proxy=require('node:http').createServer((_,res)=>{res.writeHead(403);res.end();});
  let server,closing;
  const close=()=>closing??=(async()=>{
    for (const s of sockets) s.destroy();
    if (proxy.listening) proxy.close();
    if (server?.drainSessions) await server.drainSessions();
    if (server?.listening) await new Promise(resolve=>server.close(resolve));
    fs.rmSync(directory,{recursive:true,force:true});
  })();
  try {
    execFileSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-keyout',key,'-out',certificate,
      '-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost,IP:127.0.0.1'],{stdio:'ignore'});
    const caPem=fs.readFileSync(certificate,'utf8');
    server=require('node:https').createServer({key:fs.readFileSync(key),cert:caPem},(_,res)=>{res.writeHead(404);res.end();});
    server.listen(0,'127.0.0.1');
    await once(server,'listening');
    const port=server.address().port;
    const settings={observeStudio:(transport,op)=>events.push({transport,op})};
    if (mode==='quic') settings.quic={executable,port,certificate,key,
      localFixture:process.platform==='win32' || process.env.MAIIM_TEST_LOCAL_GATEWAY==='1'};
    if (mode==='tls') settings.tcp={port:0,certificate,key};
    attachWebSocket(server,sync,async()=>null,settings);
    // Match the prefix stripped by the production reverse proxy.
    server.prependListener('upgrade',req=>{
      if (req.url==='/api/v1/session-sync/ws') req.url='/v1/session-sync/ws';
    });
    await server.quicReady;
    const tcpPort=await server.tcpReady;
    const track=s=>{sockets.add(s);s.on('error',()=>s.destroy());s.once('close',()=>sockets.delete(s));};
    proxy.on('connection',track);
    proxy.on('connect',(req,socket,head)=>{
      if (req.url!=='localhost:'+port) return socket.destroy();
      const upstream=require('node:net').connect(port,'127.0.0.1',()=>{
        socket.write('HTTP/1.1 200 Connection Established\r\n\r\n');
        if (head.length) upstream.write(head);
        socket.pipe(upstream).pipe(socket);
      });
      track(upstream);
      upstream.once('close',()=>socket.destroy());
      socket.once('close',()=>upstream.destroy());
    });
    proxy.listen(0,'127.0.0.1');
    await once(proxy,'listening');
    return {url:'wss://localhost:'+port+'/api/v1/session-sync/ws',caPem,events,close,tcpPort,
      proxyUrl:'http://127.0.0.1:'+proxy.address().port};
  } catch (error) { await close();throw error; }
}
module.exports={start};
