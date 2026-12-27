'use strict';
const {createHash,randomBytes}=require('node:crypto');

// Only loaded by the loopback UI fixture. A second test account is the sender.
// The two UI processes must acknowledge and read through their own sessions.
// This controller cannot set a read cursor or take arbitrary addresses or text.
module.exports=async function setup({auth,sync,owner,peer,password,macToken,image}) {
  async function request(service,path,body,token) {
    const res=await service.handle({method:'POST',path,body,ip:'127.0.0.1',
      headers:token?{authorization:'Bearer '+token}:{}});
    if (res.statusCode!==200 && res.statusCode!==201) throw Error(path+' '+res.statusCode);
    return res.body;
  }
  const login=await request(auth,'/v1/auth/password/login',{
    account_id:peer,password,age_confirmed_14_plus:true,device_slot:'windows'
  });
  const token=login.access_token;
  const invite=await request(auth,'/v1/friends/requests',{account:owner},token);
  await request(auth,'/v1/friends/requests/'+invite.request_id+'/accept',{},macToken);
  const post=(action,body={})=>request(sync,'/v1/session-sync/im/'+action,body,token);
  const ready=new Set(),delivered=new Set(),read=new Set();
  const online=new Set(),offline=new Set();
  const restored=new Set(),avatarSeen=new Set();
  const mediaReady=new Set(),mediaDelivered=new Set(),mediaVisible=new Set();
  let media,mediaRecall;
  let pair,recalled,disconnected,reconnected,firstAvatar,secondAvatar;
  // Both simulators cache these two synthetic swatches locally. Only the
  // sender's profile mutation and the receivers' ordinary watches select them.
  function avatar(index) {
    return post('set-avatar',{avatar_url:
      `https://ichat.life/maichat/avatars/${peer}/2026-12-28/505656aa-5c68-4c6c-9cf2-236cf3a0030${index}.png`});
  }
  async function seed() {
    await post('connect');
    const {group_id}=await post('create-group',{members:[owner],operation:'pair-group',name:'麦作双端验证'});
    const direct=await post('send',{receiver:owner,operation:'pair-one',kind:'text',content:'同账号单聊回环'});
    const group=await post('send',{group_id,operation:'pair-two',kind:'text',content:'同账号群聊回环'});
    return {group_id,ids:[direct.id,group.id]};
  }
  return async function step(action) {
    if (action==='iphone-ready'||action==='ipad-ready') ready.add(action);
    else if (action==='iphone-delivered'||action==='ipad-delivered') delivered.add(action);
    else if (action==='iphone-read'||action==='ipad-read') read.add(action);
    else if (action==='iphone-online'||action==='ipad-online') online.add(action);
    else if (action==='iphone-offline'||action==='ipad-offline') offline.add(action);
    else if (action==='iphone-restored'||action==='ipad-restored') restored.add(action);
    else if (action==='iphone-avatar'||action==='ipad-avatar') avatarSeen.add(action);
    else if (action==='iphone-media'||action==='ipad-media') mediaReady.add(action);
    else if (action==='iphone-picture'||action==='ipad-picture') mediaDelivered.add(action);
    else if (action==='iphone-visible'||action==='ipad-visible') mediaVisible.add(action);
    else if (action!=='status') throw Error('Unknown step');
    if (ready.size<2) return {started:false};
    pair??=seed();
    const {ids,group_id}=await pair;
    const {receipts}=await post('receipts',{ids});
    // Do not reorder an unread assertion and recall on a slower simulator.
    if (read.size===2 && receipts.every(item=>item.read_count===1)) {
      recalled??=Promise.all(ids.map(id=>post('recall',{id})));
      await recalled;
    }
    // Only the sender changes presence, after both independently refreshed
    // directories have observed the previous state.
    if (online.size===2) await (disconnected??=post('disconnect'));
    if (offline.size===2) await (reconnected??=post('connect'));
    if (restored.size===2 && reconnected) await (firstAvatar??=avatar(1));
    if (avatarSeen.size===2 && firstAvatar) await (secondAvatar??=avatar(2));
    let mediaRead=0;
    if (mediaReady.size===2 && secondAvatar) {
      media??=image.send(post,group_id);
      const {id}=await media;
      const status=await post('receipts',{ids:[id]});
      mediaRead=status.receipts[0].read_count;
      // Both clients must have rendered their own copy before it is recalled.
      if (mediaVisible.size===2 && mediaRead===1) await (mediaRecall??=post('recall',{id}));
    }
    return {started:true,group_id,delivered:delivered.size,
      pictures:mediaDelivered.size,mediaRead,
      direct:receipts[0].read_count,group:receipts[1].read_count};
  };
};

// One immutable, repository-owned PNG in place of external object storage.
// Group membership, the original file binding and read receipts are checked
// by the real account service. No user-provided path is accepted here.
module.exports.localImage=function localImage(port) {
  const bytes=require('node:fs').readFileSync(require('node:path').resolve(__dirname,
    '../../../MaiChat/ios/MaiChat/MaiChat/Assets.xcassets/MaiZuoIcon.appiconset/AppIcon.png'));
  const path='/__test/object/'+randomBytes(32).toString('base64url');
  const attachment={name:'sample.png',kind:'image',size:bytes.length,
    sha256:createHash('sha256').update(bytes).digest('hex')};
  let slot;
  const matches=(owner,file)=>slot && slot.owner===owner && slot.file===file;
  return {
    storage:{
      upload(owner,file,size) {
        if (slot || size!==bytes.length) throw Error('Unexpected upload');
        slot={owner,file};
        return {uploaded:true};
      },
      verify:(owner,file,size)=>matches(owner,file) && size===bytes.length,
      read(owner,file) {
        if (!matches(owner,file)) throw Error('Unknown image');
        return 'http://127.0.0.1:'+port+path;
      }
    },
    async send(post,group_id) {
      const request={group_id,operation:'pair-picture',kind:'image',content:'双端图片验证',
        caption_above:true,attachment};
      const {file_id}=await post('upload',request);
      return post('send',{...request,file_id});
    },
    serve(request,response) {
      if (!slot || request.method!=='GET' || request.url!==path) return false;
      response.writeHead(200,{'Content-Type':'application/octet-stream','Content-Length':bytes.length});
      response.end(bytes);
      return true;
    }
  };
};
