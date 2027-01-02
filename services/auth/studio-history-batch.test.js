'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const {openSessionSyncStore}=require('./session-sync-store');
const {createStudioMaiIM}=require('./studio-maiim');
const {createServer}=require('./session-sync-server');

// Synthetic owner only. Use the real HTTP envelope, grant checks, SQLite
// history, compression and contiguous cursor, without sending thousands of tasks.
test('cold HTTP history fits a week of summaries and resumes at both batch limits',async t=>{
  const db=openSessionSyncStore(':memory:');
  t.after(()=>db.close());
  const now=Date.now(), source={device_id:'mac',im_user_id:'host',device_name:'Mac',platform:'mac',
    grant_id:'grant',persistent:1,expires:now+600000};
  const who={account:'test',human:'owner',device:'owner',devices:[source],history_sources:[source],
    expires:now+600000};
  const service=createStudioMaiIM({db,now:()=>now,json:(statusCode,body)=>({statusCode,body}),
    authorize:async()=>who,diagnostic:()=>{}});
  const insert=db.prepare(`INSERT INTO studio_public(account_id,device,im,grant_id,session,turn,item,seq,part,total,
    body,message,digest,receipt,created,expires,position,kind,detail)
    VALUES('test','mac','host','grant','room',?,?,0,1,1,?,?,'digest',?,?,?,0,'input',?)`);
  const fill=db.transaction((from,to,size)=>{
    const text='x'.repeat(size);
    for(let i=from;i<=to;i++){
      const id='turn-'+i;
      insert.run(id,id,text,id,id,now-15000+i,now+600000,null);
    }
  });
  fill(1,7473,430);
  const server=createServer({handle:({body})=>service.handle('history',body,{})});
  await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
  t.after(()=>server.close());
  const url='http://127.0.0.1:'+server.address().port+'/v1/auth/studio/maiim/history';
  const request=async (opts,encoding='identity')=>{
    const response=await fetch(url,{method:'POST',headers:{'Accept-Encoding':encoding,'Content-Type':'application/json'},
      body:JSON.stringify({chat_version:1,...opts})});
    assert.equal(response.status,200);
    const bytes=await response.arrayBuffer();
    assert.ok(bytes.byteLength<=12*1024*1024);
    return {encoding:response.headers.get('content-encoding'),size:bytes.byteLength,page:JSON.parse(Buffer.from(bytes))};
  };
  const small=await request({});
  assert.equal(small.page.rows.length,32);
  assert.equal(small.page.more,true);
  const first=await request({history_batch:1,recent_desktop:true},'gzip');
  assert.equal(first.encoding,'gzip');
  assert.equal(first.page.rows.length,7473);
  assert.equal(first.page.next,7473);
  assert.equal(first.page.more,false);
  assert.ok(first.size>1024*1024);
  if(process.env.STUDIO_BATCH_SAMPLE)
    require('node:fs').writeFileSync(process.env.STUDIO_BATCH_SAMPLE,JSON.stringify(first.page));
  fill(7474,10001,430);
  const preview=await request({history_batch:1,recent_desktop:true});
  assert.equal(preview.page.rows.length,10000);
  assert.equal(preview.page.rows.at(-1).itemId,'turn-10001');
  const gap=await request({history_batch:1,after:preview.page.next});
  assert.equal(new Set([...preview.page.rows,...gap.page.rows].map(row=>row.itemId)).size,10001);
  const bounded=await request({history_batch:1});
  assert.equal(bounded.encoding,null);
  assert.equal(bounded.page.rows.length,10000);
  assert.equal(bounded.page.more,true);
  fill(10002,12001,7200);
  const large=await request({history_batch:1,after:bounded.page.next});
  assert.equal(large.page.more,true);
  const rest=await request({history_batch:1,after:large.page.next});
  assert.equal(rest.page.more,false);
  assert.equal(rest.page.next,12001);
  assert.equal(new Set([...large.page.rows,...rest.page.rows].map(r=>r.itemId)).size,2001);
});
