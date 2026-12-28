// Child for the split-process integration test. Synthetic login and all
// credentials stay in memory. It never opens the message database.
'use strict';
if (!process.send) throw Error('Requires an isolated test parent');
const {randomBytes}=require('node:crypto');
const {openStore}=require('../store');
const {createAuthService}=require('../service');
const {createServer,studioRosterNotifier}=require('../server');
const key=()=>randomBytes(32).toString('hex');
const db=openStore(':memory:');
let code,notify;
const auth=createAuthService({db,secret:key(),imSecret:key(),sdkAppId:1,
  sms:{send:async(_,value)=>{code=value;}},studio:{provision:async()=>true,rosterChanged:account=>notify?.(account)}});
const server=createServer(auth);
server.listen(0,'127.0.0.1',async()=>{
  if (process.argv[2]==='relay') {
    const password=key();
    for (const name of ['test_alice','test_bob']) {
      const result=await auth.createTestAccount(name,password);
      if (result.statusCode!==201) throw Error('Cannot initialize isolated test accounts');
    }
    const login=async (id,slot)=>{
      const result=await auth.handle({method:'POST',ip:'127.0.0.1',headers:{},path:'/v1/auth/password/login',
        body:{account_id:id,password,device_slot:slot,age_confirmed_14_plus:true}});
      if (result.statusCode!==200) throw Error('Test login failed');
      return result.body.access_token;
    };
    process.send({port:server.address().port,a:await login('test_alice','ios_phone'),
      b:await login('test_bob','mac'),host:await login('test_bob','windows')});
    return;
  }
  const login=(method,body)=>auth.handle({method:'POST',ip:'127.0.0.1',headers:{},
    path:'/v1/auth/sms/'+method,body:{phone:'13900000001',age_confirmed_14_plus:true,...body}});
  const challenge=await login('challenge');
  const user=await login('verify',{code,challenge_id:challenge.body.challenge_id,device_slot:'ios_phone'});
  code=undefined;
  process.send({port:server.address().port,token:user.body.access_token});
});
process.on('message',request=>{
  if (Number.isInteger(request?.syncPort)) {
    notify=studioRosterNotifier({MAICHAT_SESSION_SYNC_PORT:request.syncPort});
    process.send({ready:true});
    return;
  }
  const tables=db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND (name LIKE 'maiim_%' OR name IN ('studio_files','studio_mail','studio_ack'))").all();
  process.send(tables);
});
process.on('disconnect',()=>server.close(()=>db.close()));
