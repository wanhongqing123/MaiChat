'use strict';

const test=require('node:test');
const assert=require('node:assert/strict');
const {plan,BUCKET,upgrade}=require('./upgrade-chat-file-lifecycle');

test('preserve private drive and one-day images, replace only known Session abort rule, expire chat orphans',async()=>{
  const drive={id:'drive',prefix:'cloud-drive/',status:'Enabled',abortMultipartUpload:{days:8}};
  const before=require('./upgrade-session-temp-image-lifecycle').plan(
    require('./upgrade-session-attachment-lifecycle').plan([drive]).rules).rules;
  let rules=structuredClone(before), saved, writes=0, xml;
  // Serialize using the pinned SDK, without issuing an OSS request.
  const OSS=require('ali-oss');
  const sdk=new OSS({bucket:BUCKET,region:'oss-cn-guangzhou',accessKeyId:'test',accessKeySecret:'test',
    authorizationV4:true,secure:true});
  sdk.request=async params=>{xml=params.content;return {res:{status:200}};};
  const storage={
    getBucketVersioning:async()=>({versionStatus:undefined}),
    getBucketLifecycle:async()=>({rules:structuredClone(rules)}),
    putBucketLifecycle:async(bucket,next)=>{
      assert.deepEqual(saved,before);
      ++writes;
      await sdk.putBucketLifecycle(bucket,structuredClone(next));
      rules=next;
    }
  };
  assert.equal(await upgrade(storage),'ready-to-upgrade');
  assert.equal(writes,0);
  await assert.rejects(upgrade(storage,{apply:true}),/backup/);
  const options={apply:true,backup:async snapshot=>{saved=snapshot;}};
  assert.equal(await upgrade(storage,options),'updated');
  assert.equal(await upgrade(storage,options),'already-configured');
  assert.equal(writes,1);
  assert.deepEqual(rules[0],drive);
  assert.deepEqual(rules[2],before[2]);
  assert.deepEqual(rules.filter(r=>r.expiration?.days===7).map(r=>r.prefix).sort(),
    ['session-attachments/','studio-mail/']);
  assert.equal(xml.match(/<Expiration><Days>7<\/Days><\/Expiration>/g).length,2);
  assert.equal(xml.match(/<AbortMultipartUpload><Days>7<\/Days><\/AbortMultipartUpload>/g).length,2);
  assert.match(xml,/<Expiration><Days>1<\/Days><\/Expiration>/);
  storage.getBucketVersioning=async()=>({versionStatus:'Enabled'});
  await assert.rejects(upgrade(storage,options),/version/i);
  assert.equal(writes,1);
});

test('do not overwrite unknown, duplicate, overlapping or filtered retention rules',()=>{
  const [mail]=plan([]).rules;
  for (const rules of [[mail,mail],[{...mail,prefix:''}],[{...mail,prefix:'studio-mail/account_a/'}],
      [{...mail,prefix:'session-'}],[{...mail,status:'Disabled'}],[{...mail,expiration:{days:30}}],
      [{...mail,tag:{key:'user'}}],[{...mail,prefix:'personal/'}]]) assert.throws(()=>plan(rules));
});
