'use strict';

// Only loaded by the loopback UI fixture. A second test account is the sender.
// The two UI processes must acknowledge and read through their own sessions.
// This controller cannot set a read cursor or take arbitrary addresses or text.
module.exports=async function setup({auth,sync,owner,peer,password,macToken}) {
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
  let pair,recalled,disconnected,reconnected;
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
    return {started:true,group_id,delivered:delivered.size,
      direct:receipts[0].read_count,group:receipts[1].read_count};
  };
};
