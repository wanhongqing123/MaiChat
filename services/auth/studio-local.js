// Isolated loopback fixture. Never read deployment settings or forward to Tencent.
'use strict';
const { randomBytes, createHash, randomUUID } = require('node:crypto');
const { openStore } = require('./store');
const { createServer } = require('./session-sync-server');
const { createAuthService } = require('./service');
const { openSessionSyncStore } = require('./session-sync-store');
const { createSessionSyncService } = require('./session-sync-service');

function localStudio({pairedWorkstation}={}) {
  const db = openStore(':memory:');
  const key = () => randomBytes(32).toString('hex');
  let code;
  // Loopback-only object store. Signed capabilities never carry a login token.
  const uploads=new Map(),objects=new Map(),reads=new Map();
  const link=token=>'http://127.0.0.1:'+server.address().port+'/__test/object/'+token;
  const storage={
    upload(_,id,size){
      const token=randomBytes(32).toString("base64url");
      uploads.set(token,{id,size,expires:Date.now()+300000});
      return {upload_url:link(token),upload_headers:{'Content-Type':'application/octet-stream',
        'x-oss-forbid-overwrite':'true','Content-Length':String(size)}};
    },
    verify:(_,id,size)=>objects.get(id)?.length===size,
    read(_,id){
      const token=randomBytes(32).toString("base64url");reads.set(token,{id,expires:Date.now()+60000});return link(token);
    }
  };
  const service = createAuthService({ db, secret: key(), imSecret: key(), sdkAppId: 1,
    sms: { async send(_, value) { code = value; } },
    studio: { mock: true, provision: async () => true,
      rosterChanged:account=>sync.studioStream.rosterChanged(require('./studio-stream').binding(account)) } });
  // Colocate only the test listeners. They still use independent stores and
  // the same message handler and authority boundary as the two processes.
  const messages=openSessionSyncStore(':memory:');
  const sync=createSessionSyncService({db:messages,authorize:async()=>null,
    studio:{authorize:service.authorizeStudio,storage}});
  let phone;
  async function login() {
    const post = (path, body) => service.handle({ method: 'POST', ip: '127.0.0.1',
      path: '/v1/auth/sms/' + path, headers: {}, body: { phone: '13900000001',
        age_confirmed_14_plus: true, ...body } });
    const challenge = await post('challenge', {});
    const result = await post('verify', { challenge_id: challenge.body.challenge_id,
      code, device_slot: 'ios_phone' });
    code = undefined;
    if (result.statusCode !== 200) throw new Error('Local phone unavailable');
    return { statusCode: 200, body: { access_token: result.body.access_token,
      user: result.body.user, mock: true } };
  }
  // A second real login in this isolated in-memory fixture lets the UI
  // distinguish its own optimistic row from a sibling owner's projection.
  let sibling;
  async function loginSibling() {
    const owner=await (phone ??= login());
    const call=(method,action,body,asOwner=false)=>service.handle({method,body,
      ip:'127.0.0.1',path:'/v1/auth/desktop/'+action,
      headers:asOwner?{authorization:'Bearer '+owner.body.access_token}:{}});
    const proof=randomBytes(32);
    const device_id=randomUUID();
    const request=await call('POST','request',{device_id,platform:'mac',device_name:'Fixture Mac',
      code_challenge:createHash('sha256').update(proof).digest('base64url')});
    const {request_id,display_code}=request.body;
    await call('GET','request/'+request_id,null,true);
    await call('POST','approve',{request_id,display_code},true);
    const claim=await call('POST','claim',{device_id,request_id,verifier:proof.toString('base64url')});
    if (!claim.body.access_token) throw Error('Local sibling unavailable');
    return {statusCode:200,body:{access_token:claim.body.access_token,mock:true}};
  }
  const api = createServer({ handle(req) {
    if (req.headers.origin || !/^(127\.0\.0\.1|localhost):\d+$/.test(req.headers.host || ''))
      return { statusCode: 403, body: {} };
    // Only the paired desktop QA host can provide a scanned invitation and
    // signal that both sessions exist. Never proxy approvals or message I/O.
    if (pairedWorkstation && req.path==='/__test/paired-studio' && req.method==='GET') {
      const pair=pairedWorkstation();
      if (!pair) return {statusCode:404,body:{}};
      const {request,device,marker,ready}=pair;
      return {statusCode:200,body:{request,device,marker,ready:ready===true},
        headers:{'Cache-Control':'no-store'}};
    }
    if (['/__test/phone', '/v1/test/studio-phone'].includes(req.path) && req.method === 'POST') return phone ??= login();
    if (req.path==='/__test/sibling' && req.method==='POST') return sibling ??= loginSibling();
    if (!req.path.startsWith('/v1/auth/studio/')) return { statusCode: 404, body: {} };
    if (req.path.startsWith('/v1/auth/studio/maiim/')) return sync.handle(req);
    return service.handle({ ...req, ip: '127.0.0.1' });
  } });
  const server=require('node:http').createServer(async(req,res)=>{
    if (!req.url.startsWith('/__test/object/')) return api.emit('request',req,res);
    const reject=()=>{res.writeHead(403);res.end();};
    if (req.headers.origin || req.headers.authorization || req.headers.host!=='127.0.0.1:'+server.address().port) return reject();
    const token=req.url.slice('/__test/object/'.length);
    const slot=(req.method==='GET'?reads:uploads).get(token);
    if (!slot || slot.expires<=Date.now()) return reject();
    if (req.method==='GET') {
      const data=objects.get(slot.id);
      if (!data) return reject();
      res.writeHead(200,{'Content-Length':data.length,'Content-Type':'application/octet-stream'});
      return res.end(data);
    }
    if (req.method!=='PUT'||Number(req.headers['content-length'])!==slot.size ||
        req.headers['x-oss-forbid-overwrite']!=='true'||objects.has(slot.id)) return reject();
    uploads.delete(token);
    const chunks=[];
    try { for await(const chunk of req) chunks.push(chunk); } catch { return reject(); }
    const data=Buffer.concat(chunks);
    if(data.length!==slot.size) return reject();
    objects.set(slot.id,data);
    res.writeHead(200);res.end();
  });
  server.on('close', () => { messages.close(); db.close(); });
  // Opt in only from a local fixture. No alternate production listeners.
  server.startStudioTransport=options=>require('./studio-transport-local').start(sync,options);
  return server;
}
if (require.main === module) {
  const port = Number(process.argv[2] || 19111);
  localStudio().listen(port, '127.0.0.1', () => console.log('Studio mock listening on 127.0.0.1:' + port));
}
module.exports = { localStudio };
