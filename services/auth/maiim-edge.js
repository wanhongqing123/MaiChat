'use strict';

// Optional ingress B. The primary owns authentication, connection fencing,
// storage and receipts. An interrupted stream is never replayed here.
const http = require('node:http');
const fs = require('node:fs');
const { WebSocket, WebSocketServer } = require('ws');
const PATH = '/v1/session-sync/ws';

function createEdge({primary,ca,cert,key,listenerTLS,loopbackTest=false}) {
  const url = new URL(primary);
  const local = loopbackTest && url.protocol==='ws:' && url.hostname==='127.0.0.1';
  if ((!local && (url.protocol!=='wss:' || !ca || !cert || !key)) ||
      url.pathname!==PATH || url.username || url.password || url.search || url.hash)
    throw new Error('A fixed authenticated primary Session endpoint is required');
  const status = (req,res)=>{
    // This reports process liveness only. B never advertises durable writes.
    res.writeHead(req.url==='/health' ? 200 : 404);
    res.end();
  };
  const server = listenerTLS ? require('node:https').createServer(listenerTLS,status) : http.createServer(status);
  const gateway = new WebSocketServer({noServer:true,perMessageDeflate:false,maxPayload:96*1024});
  const upstreams = new Set();
  function bridge(from,to) {
    from.on('message',(data,binary)=>{
      if (to.readyState!==WebSocket.OPEN || to.bufferedAmount+data.length>2*1024*1024) {
        from.terminate();
        return;
      }
      to.send(data,{binary},error=>{ if (error) from.terminate(); });
    });
    from.once('close',()=>to.terminate());
    from.on('error',()=>from.terminate());
  }
  server.on('upgrade',(request,socket,head)=>{
    const token = request.headers.authorization;
    if (request.url!==PATH || !/^Bearer [A-Za-z0-9_-]{1,256}$/.test(token || '') ||
        request.headers['sec-websocket-version']!=='13' ||
        !/^[+/0-9A-Za-z]{22}==$/.test(request.headers['sec-websocket-key'] || '')) {
      socket.end('HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n');
      return;
    }
    // Establish the verified upstream before completing the client handshake.
    // Only the bearer is forwarded. Never trust a client-supplied route.
    const upstream = new WebSocket(url,{ca,cert,key,headers:{authorization:token},
      handshakeTimeout:5000,followRedirects:false,rejectUnauthorized:true,
      perMessageDeflate:false,maxPayload:1024*1024});
    upstreams.add(upstream);
    const fail = () => socket.destroy();
    upstream.once('error',fail);
    upstream.once('close',()=>upstreams.delete(upstream));
    socket.once('error',()=>upstream.terminate());
    socket.once('close',()=>upstream.terminate());
    upstream.once('open',()=>{
      if (socket.destroyed) return upstream.terminate();
      gateway.handleUpgrade(request,socket,head,client=>{
        upstream.off('error',fail);
        bridge(client,upstream);
        bridge(upstream,client);
      });
    });
  });
  // Also tear down outstanding handshakes during an operator drain.
  server.drain = () => {
    for (const connection of upstreams) connection.terminate();
    for (const client of gateway.clients) client.terminate();
  };
  return server;
}

if (require.main===module) {
  const env=process.env;
  const port=Number(env.MAIIM_EDGE_PORT || 9103);
  if (!Number.isInteger(port) || port<1 || port>65535) throw new Error('Invalid edge port');
  const edge=createEdge({primary:env.MAIIM_PRIMARY_WSS,ca:fs.readFileSync(env.MAIIM_PRIMARY_CA),
    cert:fs.readFileSync(env.MAIIM_EDGE_CERT),key:fs.readFileSync(env.MAIIM_EDGE_KEY)});
  edge.listen(port,'127.0.0.1');
  process.once('SIGTERM',()=>{edge.drain();edge.close();});
}
module.exports={createEdge};
