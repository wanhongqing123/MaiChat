'use strict';

// The UDP listener terminates QUIC only. A private Unix socket per peer
// preserves backpressure and keeps auth, subscriptions and receipts in Node.
const net = require('node:net');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {spawn} = require('node:child_process');
const {EventEmitter} = require('node:events');
const AUTH=1, WELCOME=2, TEXT=3, BINARY=4, PING=5, PONG=6;

class SessionStream extends EventEmitter {
  constructor(stream,authorize,connect) {
    super();
    this.stream=stream;
    this.readyState=0;
    this.input=Buffer.alloc(0);
    this.authenticating=false;
    stream.setTimeout(7000,()=>this.terminate());
    stream.on('close',()=>{
      this.readyState=3;
      this.emit('close');
    });
    stream.on('error',()=>this.terminate());
    stream.on('data',chunk=>{
      this.input=Buffer.concat([this.input,chunk]);
      while (this.input.length>=5) {
        const kind=this.input[0], length=this.input.readUInt32BE(1);
        if (length>96*1024) return this.terminate();
        if (this.input.length<length+5) return;
        const bytes=this.input.subarray(5,5+length);
        this.input=this.input.subarray(5+length);
        if (this.readyState===0) {
          if (this.authenticating || kind!==AUTH || bytes.length>8192 ||
              !/^[\x21-\x7e]+$/.test(bytes.toString('latin1'))) return this.terminate();
          this.authenticating=true;
          const headers={authorization:'Bearer '+bytes.toString('ascii')};
          // The cluster bridge also watches the stream during upstream
          // authentication, so an abandoned handshake cannot leak a route.
          Promise.resolve().then(()=>authorize(headers,stream)).then(principal=>{
            if (stream.destroyed || !principal?.accountId || !principal.slot || !principal.loginSessionId)
              return this.terminate();
            stream.setTimeout(0);
            this.readyState=1;
            this.write(WELCOME);
            connect(this,{headers},principal);
          }).catch(()=>this.terminate());
        } else if (this.readyState!==1) return;
        else if (kind===PING && !length) this.write(PONG);
        else if (kind===PONG && !length) this.emit('pong');
        else if (kind===TEXT || kind===BINARY) this.emit('message',bytes,kind===BINARY);
        else return this.terminate();
      }
    });
  }
  get bufferedAmount() { return this.stream.writableLength; }
  write(kind,data=Buffer.alloc(0)) {
    if (this.readyState!==1) return;
    if (data.length>1024*1024 || this.bufferedAmount>1024*1024) return this.terminate();
    const head=Buffer.alloc(5);
    head[0]=kind;
    head.writeUInt32BE(data.length,1);
    this.stream.write(Buffer.concat([head,data]));
  }
  send(data) { this.write(Buffer.isBuffer(data)?BINARY:TEXT,Buffer.from(data)); }
  ping() { this.write(PING); }
  close() { this.terminate(); }
  terminate() {
    if (this.readyState>=2) return;
    this.readyState=2;
    this.stream.destroy();
  }
}

function listenQuic(options,authorize,connect) {
  const {executable,certificate,key,port,host='127.0.0.1'}=options;
  if (!path.isAbsolute(executable || '') || !certificate || !key ||
      !Number.isInteger(port) || port<1 || port>65535 || !net.isIPv4(host))
    throw new Error('Invalid MaiIM QUIC configuration');
  const directory=fs.mkdtempSync(path.join(os.tmpdir(),'maiim-'));
  // Only synthetic Studio tests opt into the loopback-only WinSock bridge.
  // Production retains its private Unix domain socket.
  const fixture=options.localFixture===true;
  if (fixture && host!=='127.0.0.1') throw Error('Local gateway must use loopback');
  const address=fixture ? {host:'127.0.0.1',port:0} : path.join(directory,'ingress');
  const streams=new Set();
  const local=net.createServer(stream=>{
    streams.add(stream);
    stream.once('close',()=>streams.delete(stream));
    new SessionStream(stream,authorize,connect);
  });
  let child,closed=false,ready=false;
  const close=()=>{
    if (closed) return;
    closed=true;
    for (const stream of streams) stream.destroy();
    child?.stdin.destroy();
    child?.kill();
    local.close(()=>fs.rmSync(directory,{recursive:true,force:true}));
  };
  const listening=new Promise((resolve,reject)=>{
    const failed=()=>{
      if (closed) return;
      close();
      if (ready) console.error('MaiIM QUIC listener stopped. WSS remains available.');
      else reject(new Error('MaiIM QUIC listener unavailable'));
    };
    local.once('error',failed);
    local.listen(address,()=>{
      if (closed) return;
      child=spawn(executable,[host,String(port),certificate,key,fixture?String(local.address().port):address],{
        stdio:['pipe','pipe','inherit'],env:process.platform==='win32'?{SystemRoot:process.env.SystemRoot}:{}
      });
      child.once('error',failed);
      child.once('exit',failed);
      child.stdin.on('error',failed);
      child.stdout.setEncoding('ascii');
      let line='';
      child.stdout.on('data',text=>{
        line+=text;
        if (!ready && line.includes('\n')) {
          if (line.trim()!=='READY') return failed();
          ready=true;
          resolve();
        }
      });
    });
  });
  return {close,listening};
}

// Direct TLS uses the same login and record parser as QUIC. No HTTP
// upgrade, public plaintext socket, or proxy-provided identity is involved.
function listenTls({port,host='127.0.0.1',certificate,key},authorize,connect) {
  if (!Number.isInteger(port) || port<0 || port>65535 || !net.isIP(host))
    throw new Error('Invalid MaiIM TCP configuration');
  const streams=new Set();
  const server=require('node:tls').createServer({
    cert:fs.readFileSync(certificate),key:fs.readFileSync(key),minVersion:'TLSv1.3',
    handshakeTimeout:5000,ALPNProtocols:['maiim/1']
  },stream=>{
    if (stream.alpnProtocol!=='maiim/1') return stream.destroy();
    stream.setNoDelay(true);
    streams.add(stream);
    stream.once('close',()=>streams.delete(stream));
    new SessionStream(stream,authorize,connect);
  });
  server.maxConnections=512;
  const listening=new Promise((resolve,reject)=>{
    server.on('error',reject);
    server.listen(port,host,()=>resolve(server.address().port));
  });
  return {listening,close(){
    for (const stream of streams) stream.destroy();
    server.close();
  }};
}

module.exports={listenQuic,listenTls};
