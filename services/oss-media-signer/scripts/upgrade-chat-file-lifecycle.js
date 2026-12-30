#!/usr/bin/env node
'use strict';

const {lifecycleTool,fingerprint} = require('./private-bucket-lifecycle');
const {isDeepStrictEqual} = require('node:util');

// The only accepted migration is the previous abort-only Session rule.
// A conflicting prefix, filter or unrelated bucket-wide rule needs review.
const oldSession = {id:'maichat-session-attachments-abort-multipart-8d',
  prefix:'session-attachments/',status:'Enabled',abortMultipartUpload:{days:8}};
const targets = ['studio-mail/','session-attachments/'].map(prefix=>({
  id:'maichat-'+prefix.slice(0,-1)+'-expire-abort-7d',prefix,status:'Enabled',
  expiration:{days:7},abortMultipartUpload:{days:7}
}));

function plan(rules) {
  if (!Array.isArray(rules)) throw Error('Invalid lifecycle rule list');
  let changed=false;
  const next=structuredClone(rules);
  for (const target of targets) {
    let found=false;
    for (const [index,rule] of next.entries()) {
      const prefix=rule?.prefix;
      if (!prefix || typeof prefix!=='string') throw Error('Unscoped lifecycle rule');
      if (prefix!==target.prefix) {
        if (prefix.startsWith(target.prefix) || target.prefix.startsWith(prefix) || rule.id===target.id)
          throw Error('Overlapping chat lifecycle rule');
        continue;
      }
      if (found) throw Error('Duplicate lifecycle prefix');
      found=true;
      if (isDeepStrictEqual(fingerprint(rule),target)) continue;
      if (!isDeepStrictEqual(fingerprint(rule),oldSession))
        throw Error('Unexpected chat lifecycle policy');
      next[index]=structuredClone(target);
      changed=true;
    }
    if (!found) {
      next.push(structuredClone(target));
      changed=true;
    }
  }
  return {status:changed?'ready':'already-configured',rules:next};
}
module.exports=lifecycleTool(plan);
if (require.main===module) module.exports.main().catch(error=>{
  process.stderr.write('Chat lifecycle upgrade failed: '+error.message+'\n');
  process.exitCode=1;
});
