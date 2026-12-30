#!/usr/bin/env node
'use strict';

// PutBucketLifecycle replaces every rule. This reviewed temporary prefix has
// separate completed-object and unfinished-Multipart actions; it never changes
// the persistent attachment rules. OSS applies both actions asynchronously.
const { lifecycleTool } = require('./private-bucket-lifecycle');
const PREFIX = 'session-temp-images/';
const RULE_ID = 'maichat-session-temp-images-expire-abort-1d';

function plan(rules) {
  if (!Array.isArray(rules)) throw new Error('Invalid lifecycle rule list');
  let configured = false;
  for (const rule of rules) {
    if (!rule || typeof rule !== 'object') throw new Error('Invalid lifecycle rule');
    if (rule.id === RULE_ID && rule.prefix !== PREFIX)
      throw new Error('Temporary lifecycle rule identifier is already in use');
    if (rule.prefix === PREFIX) {
      if (configured || rule.id !== RULE_ID || rule.status !== 'Enabled' ||
          Number(rule.expiration?.days) !== 1 ||
          Number(rule.abortMultipartUpload?.days) !== 1 ||
          !Object.keys(rule).every(key =>
            ['id','prefix','status','expiration','abortMultipartUpload'].includes(key)) ||
          Object.keys(rule.expiration).some(key => key !== 'days') ||
          Object.keys(rule.abortMultipartUpload).some(key => key !== 'days'))
        throw new Error('Temporary image lifecycle rule differs from the reviewed rule');
      configured = true;
    } else {
      // An absent/empty prefix may apply to the whole bucket. Refuse an
      // ambiguous overlap rather than hide an existing retention action.
      const prefix = rule.prefix || '';
      if (typeof prefix !== 'string' || PREFIX.startsWith(prefix) || prefix.startsWith(PREFIX))
        throw new Error('An overlapping temporary image lifecycle rule already exists');
    }
  }
  if (configured) return { status:'already-configured',rules };
  return { status:'ready',rules:[...rules,{
    id:RULE_ID,prefix:PREFIX,status:'Enabled',
    expiration:{ days:1 },abortMultipartUpload:{ days:1 }
  }] };
}

const { main,upgrade,BUCKET } = lifecycleTool(plan);
if (require.main === module) {
  main().catch(error => {
    process.stderr.write(`Temporary image lifecycle upgrade failed: ${error.message}\n`);
    process.exitCode = 1;
  });
}

module.exports = { plan,upgrade,main,BUCKET,PREFIX };
