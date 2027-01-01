'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {mkdtempSync,rmSync}=require('node:fs');
const {join}=require('node:path');
const {tmpdir}=require('node:os');
const {openSessionSyncStore}=require('./session-sync-store');
const {createStudioMaiIM}=require('./studio-maiim');

function setup(t) {
  const tmp=mkdtempSync(join(tmpdir(),'studio-dir-'));
  let time=1800000000000,db,service,n=0;
  function restart() {
    db?.close();
    db=openSessionSyncStore(join(tmp,'db'));
    service=createStudioMaiIM({db,storage:{upload:()=>({upload_url:'local'}),verify:()=>true,read:()=>('local')},now:()=>time,json:(status,body)=>({status,body}),authorize:async a=>a});
  }
  restart();
  t.after(()=>{db.close();rmSync(tmp,{recursive:true,force:true});});
  const owner={account:'a',device:'owner',sender:'human',human:'human',receiver:'login:self',copies:[],devices:[],expires:time+864000000};
  const host=(grant='g1',device='desk',sender='machine')=>{
    const info={device_id:device,im_user_id:sender,platform:'mac',device_name:'Computer',transport:'maiim',grant_id:grant,expires:time+3600000};
    return {...owner,device,sender,grant_id:grant,receiver:'studio:'+grant,devices:[info],expires:info.expires};
  };
  const api=(actor,op,b={})=>service.handle(op,b,actor);
  const send=async (actor,kind,session,replyTo,text='sessions',agent)=>{
    const frame={ns:'maistudio.session',v:1,id:'event'+(++n),kind,text,agent,from:{device:actor.device,session},
      to:{device:'owner',session:'inbox'},...(replyTo?{replyTo}:{})};
    assert.equal((await api(actor,'send',{frame})).status,200);
  };
  const poll=async actor=>(await api(actor,'poll')).body.messages;
  const begin=async actor=>{
    await send(actor,'changed','catalog');
    const list=(await poll(actor)).filter(x=>x.frame.kind==='list').at(-1);
    assert.ok(list,'workstation login must request an independent snapshot');
    assert.equal(list.sender,'human');
    await api(actor,'ack',{ids:[list.id]});
    return list.frame.id;
  };
  const publish=async(actor,ids)=>{
    const request=await begin(actor);
    for (const id of ids) await send(actor,'session',id,request,'Title '+id);
    await send(actor,'end','catalog',request);
  };
  const directory=async(actor=owner)=>(await api(actor,'directory')).body.studios;
  const input=(session='one',id='task')=>({frame:{ns:'maistudio.session',v:1,kind:'input',id,
    text:'hello',from:{device:'owner',session:'inbox'},to:{device:'desk',session}},installation:'machine'});
  return {owner,host,send,api,restart,begin,publish,poll,directory,input,advance:ms=>{time+=ms;}};
}

test('Studio snapshots survive offline and restart and commit only on the matching end',async t=>{
  const f=setup(t),pc=f.host();
  await f.publish(pc,['one','two']);
  f.advance(3601000);
  f.restart();
  assert.deepEqual((await f.directory())[0].titles,{one:'Title one',two:'Title two'});
  assert.deepEqual(await f.directory({...f.owner,account:'other'}),[]);
  const fresh=f.host('g2');
  assert.equal((await f.api(fresh,'directory')).status,403);
  const req=await f.begin(fresh);
  await f.send(fresh,'session','one',req,'new');
  await f.send(fresh,'end','catalog','stale');
  assert.equal((await f.directory())[0].titles.two,'Title two');
  await f.send(fresh,'end','catalog',req);
  assert.deepEqual((await f.directory())[0].titles,{one:'new'});
  await f.publish(fresh,[]);
  assert.deepEqual((await f.directory())[0].titles,{});
});

test('explicit queued input waits for same account, installation and complete fresh room list',async t=>{
  const f=setup(t);
  await f.publish(f.host(),['one','two']);
  f.advance(3601000);
  const item=f.input();
  const enqueue=body=>f.api(f.owner,'enqueue',body);
  assert.equal((await enqueue({...item,installation:'other'})).status,409);
  assert.equal((await enqueue(f.input('other'))).status,409);
  const first=await enqueue(item);
  assert.equal(first.status,200);
  assert.deepEqual(await enqueue(item),first);
  assert.equal((await enqueue({...item,frame:{...item.frame,text:'edit'}})).status,409);
  assert.equal((await enqueue(f.input('two','gone'))).status,200);
  f.restart();
  const other=f.host('g2','other','another');
  await f.publish(other,['one']);
  assert.deepEqual(await f.poll(other),[]);
  const fresh=f.host('g3');
  assert.deepEqual(await f.poll(fresh),[]);
  const req=await f.begin(fresh);
  await f.send(fresh,'session','one',req,'renamed');
  assert.deepEqual(await f.poll(fresh),[]);
  await f.send(fresh,'end','catalog',req);
  const tasks=await f.poll(fresh);
  assert.deepEqual(tasks.map(x=>x.frame),[item.frame]);
  await f.api(fresh,'ack',{ids:[tasks[0].id]});
  await f.publish(fresh,['one','two']);
  assert.deepEqual(await f.poll(fresh),[]);
});

test('offline files are verified before queueing, expire with the object and follow the original installation',async t=>{
  const f=setup(t), item=f.input();
  await f.publish(f.host(),['one']);
  f.advance(3601000);
  const attachment={name:'clip.m4a',size:16,kind:'file'};
  const upload=await f.api(f.owner,'upload',{attachment});
  assert.equal(upload.status,200);
  const body={...item,attachment,file_id:upload.body.file_id};
  assert.equal((await f.api(f.owner,'enqueue',{...body,attachment:{...attachment,size:17}})).status,403);
  assert.equal((await f.api(f.owner,'enqueue',body)).status,200);
  const pc=f.host('g2');
  await f.publish(pc,['one']);
  const [input]=await f.poll(pc);
  assert.deepEqual(input.attachment,attachment);
  assert.equal((await f.api(pc,'download',{file_id:body.file_id})).status,200);
  f.advance(3601000);
  assert.equal((await f.poll(f.host('g3'))).length,0);
});

test('offline input expires, and a different IM identity cannot inherit a queue by reusing the device id',async t=>{
  const f=setup(t);
  await f.publish(f.host(),['one']);
  f.advance(3601000);
  assert.equal((await f.api(f.owner,'enqueue',f.input())).status,200);
  f.advance(86401000);
  const pc=f.host('g2');
  await f.publish(pc,['one']);
  assert.equal((await f.poll(pc)).length,0);
  assert.equal((await f.api(f.owner,'enqueue',f.input('one','second'))).status,200);
  const other=f.host('g3','desk','replacement');
  await f.publish(other,['one']);
  assert.deepEqual(await f.poll(other),[]);
});

test('agent icons follow the complete directory, never the title or an unrelated reply',async t=>{
  const f=setup(t),pc=f.host(),request=await f.begin(pc);
  await f.send(pc,'session','one',request,'same','codex');
  await f.send(pc,'session','two',request,'same','antigravity');
  await f.send(pc,'session','three',request,'same','unknown');
  await f.send(pc,'end','catalog','unrelated');
  assert.deepEqual(await f.directory(),[]);
  await f.send(pc,'end','catalog',request);
  f.restart();
  const [entry]=await f.directory();
  assert.deepEqual(entry.titles,{one:'same',two:'same',three:'same'});
  assert.deepEqual(entry.agents,{one:'codex',two:'antigravity'});
  await f.publish(pc,['one']);
  assert.equal((await f.directory())[0].agents,undefined);
});
