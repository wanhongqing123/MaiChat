'use strict';

// PutBucketLifecycle replaces the full private bucket policy. All expiring
// prefixes share preflight, backup and complete readback verification.
const { open } = require('node:fs/promises');
const BUCKET = 'maichat-private-cloud-drive-gz-20261025-f346b709';
const REGION = 'oss-cn-guangzhou';
function fingerprint(value) {
  // OSS XML parsing can return day counts as strings. Compare every field,
  // tolerating only that representation change during the readback.
  if (Array.isArray(value)) return value.map(fingerprint);
  if (value && typeof value === 'object')
    return Object.fromEntries(Object.keys(value).sort().map(key =>
      [key,key === 'days' && /^\d+$/.test(String(value[key]))
        ? Number(value[key]) : fingerprint(value[key])]));
  return value;
}

function lifecycleRules(response) {
  // The SDK uses null for a verified empty configuration. A missing or invalid
  // field is not deletion evidence and must never become an empty PUT base.
  if (!response || !Object.hasOwn(response,'rules') ||
      (response.rules !== null && !Array.isArray(response.rules)))
    throw new Error('Invalid lifecycle rule list response');
  return response.rules || [];
}

async function requireUnversioned(storage) {
  if (typeof storage.getBucketVersioning !== 'function')
    throw new Error('Bucket versioning cannot be verified');
  const response = await storage.getBucketVersioning(BUCKET);
  // The pinned SDK exposes an explicit undefined versionStatus for a bucket
  // that has never enabled versioning. Enabled/Suspended may retain historical
  // image versions after current-object Expiration; this rule cannot clear them.
  if (!response || !Object.hasOwn(response,'versionStatus') ||
      (response.versionStatus !== undefined && response.versionStatus !== ''))
    throw new Error('Object expiry requires an unversioned bucket');
}

async function applyPlan(plan,storage, { apply = false,backup } = {}) {
  await requireUnversioned(storage);
  const first = lifecycleRules(await storage.getBucketLifecycle(BUCKET));
  const prepared = plan(first);
  if (prepared.status === 'already-configured') return prepared.status;
  if (!apply) return 'ready-to-upgrade';
  if (typeof backup !== 'function') throw new Error('A durable lifecycle backup is required');
  await backup(structuredClone(first));
  await requireUnversioned(storage);
  const second = lifecycleRules(await storage.getBucketLifecycle(BUCKET));
  if (JSON.stringify(second) !== JSON.stringify(first))
    throw new Error('Lifecycle rules changed during preflight');
  await storage.putBucketLifecycle(BUCKET,structuredClone(prepared.rules));
  const after = lifecycleRules(await storage.getBucketLifecycle(BUCKET));
  if (JSON.stringify(fingerprint(after)) !== JSON.stringify(fingerprint(prepared.rules)))
    throw new Error('Lifecycle full rule-list readback did not match');
  return 'updated';
}

async function run(plan,args = process.argv.slice(2), env = process.env) {
  const apply = args.includes('--apply');
  const confirmation = `--confirm-bucket=${BUCKET}`;
  const backups = args.filter(arg => arg.startsWith('--backup='));
  if (!args.includes(confirmation) || backups.length !== (apply ? 1 : 0) ||
      args.length !== (apply ? 3 : 1) ||
      args.some(arg => arg !== confirmation && arg !== '--apply' && !backups.includes(arg)) ||
      (apply && backups[0].length === '--backup='.length))
    throw new Error('Use --confirm-bucket=<reviewed-private-bucket> [--apply --backup=<new-file>]');
  if (apply && process.getuid?.() !== 0)
    throw new Error('Apply must run as the authorized ECS administrator');
  if (!env.ALIBABA_CLOUD_ACCESS_KEY_ID || !env.ALIBABA_CLOUD_ACCESS_KEY_SECRET)
    throw new Error('Temporary administrator OSS credentials are missing');
  const OSS = require('ali-oss');
  const storage = new OSS({ accessKeyId:env.ALIBABA_CLOUD_ACCESS_KEY_ID,
    accessKeySecret:env.ALIBABA_CLOUD_ACCESS_KEY_SECRET,
    bucket:BUCKET,region:REGION,authorizationV4:true,secure:true });
  const backup = apply ? async rules => {
    const file = await open(backups[0].slice('--backup='.length),'wx',0o600);
    try {
      await file.writeFile(`${JSON.stringify({ bucket:BUCKET,
        captured_at:new Date().toISOString(),rules },null,2)}\n`);
      await file.sync();
    } finally { await file.close(); }
  } : undefined;
  process.stdout.write(`${await applyPlan(plan,storage,{ apply,backup })}\n`);
}

function lifecycleTool(plan) {
  return { BUCKET,plan,upgrade:(storage,options)=>applyPlan(plan,storage,options),
    main:(args,env)=>run(plan,args,env) };
}
module.exports={ lifecycleTool,fingerprint };
