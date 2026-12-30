'use strict';

const http = require('node:http');
const { openStore } = require('./store');
const { readIceNodes } = require('./remote-desktop-credential');
const { createAuthService } = require('./service');
const { createAliyunSmsSender } = require('./sms');
const { createArkCredentialIssuer } = require('./ark-credential');
const { createBailianCredentialIssuer } = require('./bailian-credential');
const { createSocialVerifiers } = require('./social-providers');
const { createAccountModelKeyIssuer } = require('./account-model-keys');
const { createAsrCredentialIssuer } = require('./asr-credential');
const { createAliyunAsrCredentialIssuer } = require('./aliyun-asr-credential');
const { createAdminServer } = require('./admin-server');
const { createTencentFriendWriter, syncPendingFriendActions } = require('./tim-friend-sync');
const { createTencentProfileWriter, syncPendingProfileActions } =
  require('./tim-profile-sync');
const { createTencentAccountProvisioner } = require('./tim-account-provision');
const { validAccountId } = require('./account-id');

const MAX_BODY_BYTES = 4096;

function requireDeviceSlotFromEnv(value) {
  if (value === undefined || value === '' || value === '0') return false;
  if (value === '1') return true;
  throw new Error('MAICHAT_AUTH_REQUIRE_DEVICE_SLOT must be 0 or 1');
}

function videoCircleFromEnv(env, fetcher = fetch) {
  if (env.MAICHAT_VIDEO_CIRCLE_ENABLED === undefined ||
      env.MAICHAT_VIDEO_CIRCLE_ENABLED === '0') return null;
  if (env.MAICHAT_VIDEO_CIRCLE_ENABLED !== '1')
    throw new Error('MAICHAT_VIDEO_CIRCLE_ENABLED must be 0 or 1');
  const secret = env.MAICHAT_VIDEO_CIRCLE_INTERNAL_KEY || '';
  const port = Number(env.MAICHAT_MEDIA_PORT || 9000);
  if (secret.length < 32 || !Number.isInteger(port) || port < 1 || port > 65535)
    throw new Error('Video circle internal signer is not configured');
  const request = async (action, body) => {
    const response = await fetcher(`http://127.0.0.1:${port}/video-circle/${action}`, {
      method: 'POST', redirect: 'error', signal: AbortSignal.timeout(5000),
      headers: { 'Content-Type': 'application/json',
        'X-MaiChat-Video-Circle-Key': secret }, body: JSON.stringify(body)
    });
    if (response.status !== 200) throw new Error('Video circle signer rejected the request');
    return response.json();
  };
  return {
    verifyUpload: async (accountId, objectKey, bytes) =>
      request('verify', { account_id: accountId, object_key: objectKey,
        expected_bytes: bytes }),
    signRead: async objectKey =>
      (await request('read', { object_key: objectKey })).read_url,
    deleteObject: async objectKey => {
      const reply = await request('delete', { object_key: objectKey });
      if (reply.deleted !== true) throw new Error('Video object was not deleted');
    }
  };
}

// Verify the exact published image in Sync's own database. Keep this call on
// loopback and forward only the already authenticated account Bearer; there is
// no new shared secret or caller-controlled service origin.
function sessionAttachmentAuthorizerFromEnv(env,fetcher = fetch) {
  const port = Number(env.MAICHAT_SESSION_SYNC_PORT || 9102);
  if (!Number.isInteger(port) || port < 1 || port > 65535)
    throw new Error('Invalid Session Sync port');
  return async (binding,headers) => {
    const bearer = headers?.authorization || headers?.Authorization;
    if (typeof bearer !== 'string' || !bearer.startsWith('Bearer ')) return false;
    const response = await fetcher(`http://127.0.0.1:${port}/v1/session-sync/authorize-attachment`,{
      method:'POST',redirect:'error',signal:AbortSignal.timeout(5000),
      headers:{'Content-Type':'application/json',Authorization:bearer,
        'X-MaiChat-Image-Generation':'1'},body:JSON.stringify(binding)
    });
    if ([400,401,403,404,409,410].includes(response.status)) return false;
    if (response.status !== 200) throw new Error('Session ownership verification unavailable');
    const grant = await response.json();
    if (grant?.ok !== true) return false;
    if (binding.operation !== 'create') return true;
    // A fixed-capability HTTP grant must prove its generation, including zero.
    // An old Sync process can see persisted next-generation pending data; treating
    // its untyped ok:true as zero would allocate the wrong lifetime after rollback.
    const generation = grant.generation;
    return Number.isSafeInteger(generation) && generation >= 0 ? {ok:true,generation} : false;
  };
}

function cloudDriveFromEnv(env, fetcher = fetch) {
  if (env.MAICHAT_CLOUD_DRIVE_ENABLED === undefined ||
      env.MAICHAT_CLOUD_DRIVE_ENABLED === '0') return null;
  if (env.MAICHAT_CLOUD_DRIVE_ENABLED !== '1')
    throw new Error('MAICHAT_CLOUD_DRIVE_ENABLED must be 0 or 1');
  const secret = env.MAICHAT_CLOUD_DRIVE_INTERNAL_KEY || '';
  const port = Number(env.MAICHAT_MEDIA_PORT || 9000);
  // Private media shares the account quota. Session overrides remain separate.
  const quotaBytes = Number(env.MAICHAT_CLOUD_DRIVE_QUOTA_BYTES || 10_000_000_000);
  if (secret.length < 32 || !Number.isInteger(port) || port < 1 || port > 65535 ||
      !Number.isSafeInteger(quotaBytes) ||
      quotaBytes < 1)
    throw new Error('Cloud drive signer or quota is not configured');
  const allowedAccountIds = cloudDriveAllowedAccountsFromEnv(
    env.MAICHAT_CLOUD_DRIVE_ALLOWED_ACCOUNTS);
  const request=require('./storage-signer-client').signerRequest(port,secret,fetcher);
  return {
    quotaBytes,allowedAccountIds,
    authorizeAttachment:sessionAttachmentAuthorizerFromEnv(env,fetcher),
    startUpload:async (accountId,key,contentType) =>
      (await request('init',{ account_id:accountId,object_key:key,
        content_type:contentType })).upload_id,
    signPart:async (accountId,key,uploadId,partNumber,bytes,md5,expiresAt) =>
      request('sign-part',{ account_id:accountId,object_key:key,upload_id:uploadId,
        part_number:partNumber,expected_bytes:bytes,content_md5_base64:md5,
        ...(expiresAt !== undefined ? {expires_at:expiresAt} : {}) }),
    listParts:async (accountId,key,uploadId) =>
      (await request('list-parts',{ account_id:accountId,object_key:key,
        upload_id:uploadId })).parts,
    listUploads:async (accountId,key) =>
      (await request('list-uploads',{ account_id:accountId,
        object_key:key })).upload_ids,
    completeUpload:async (accountId,key,uploadId,parts) => {
      const reply = await request('complete',{ account_id:accountId,object_key:key,
        upload_id:uploadId,parts });
      if (reply.completed !== true) throw new Error('OSS multipart complete was not confirmed');
    },
    abortUpload:async (accountId,key,uploadId) => {
      const reply = await request('abort',{ account_id:accountId,object_key:key,
        upload_id:uploadId });
      if (reply.aborted !== true) throw new Error('OSS multipart abort was not confirmed');
    },
    verifyObject:async (accountId,key,bytes,contentType) =>
      request('verify',{ account_id:accountId,object_key:key,
        expected_bytes:bytes,content_type:contentType }),
    signRead:async (accountId,key,expiresAt) =>
      (await request('read',{ account_id:accountId,object_key:key,
        ...(expiresAt !== undefined ? {expires_at:expiresAt} : {}) })).read_url,
    signThumbnail:async (accountId,key,expiresAt) =>
      (await request('thumbnail',{ account_id:accountId,object_key:key,
        ...(expiresAt !== undefined ? {expires_at:expiresAt} : {}) })).thumbnail_url,
    deleteObject:async (accountId,key) => {
      const reply = await request('delete',{ account_id:accountId,object_key:key });
      if (reply.deleted !== true) throw new Error('Cloud video object was not deleted');
    }
  };
}

function sessionAttachmentOptionsFromEnv(env,cloudDriveOptions) {
  if (!cloudDriveOptions) return null;
  // Reuse the existing signer transport, not the cloud-only media policy.
  // Session/temporary images retain their original sizes and separate quota.
  return { ...cloudDriveOptions,maxVideoBytes:2_000_000_000,maxImageBytes:20_000_000,
    quotaBytes:Number(env.MAICHAT_SESSION_ATTACHMENT_QUOTA_BYTES || 10_000_000_000) };
}

function cloudDriveAllowedAccountsFromEnv(value) {
  if (value === undefined || value === '*') return null;
  if (typeof value !== 'string')
    throw new Error('Invalid MAICHAT_CLOUD_DRIVE_ALLOWED_ACCOUNTS');
  const ids = value.split(',').map(id => id.trim());
  if (ids.some(id => !validAccountId(id)) || new Set(ids).size !== ids.length)
    throw new Error('Invalid MAICHAT_CLOUD_DRIVE_ALLOWED_ACCOUNTS');
  return new Set(ids);
}

// Do not put a credential, account name, or installation ID on this link.
// The short-lived notification is optional. Connecting and reconnecting
// workstations also refresh their own and sibling directories.
function studioRosterNotifier(env,fetcher=fetch) {
  const port=Number(env.MAICHAT_SESSION_SYNC_PORT||9102);
  if (!Number.isInteger(port) || port<1 || port>65535) throw Error('Invalid Session Sync port');
  const {binding}=require('./studio-stream');
  return account=>{
    void fetcher('http://127.0.0.1:'+port+'/internal/maiim/studio-roster',{
      method:'POST',redirect:'error',signal:AbortSignal.timeout(3000),
      headers:{'Content-Type':'application/json'},body:JSON.stringify({scope:binding(account)})
    }).then(r=>r.body?.cancel()).catch(()=>{});
  };
}

function createServer(service, routes = () => undefined) {
  return http.createServer(async (request, response) => {
    response.setHeader('Content-Type', 'application/json; charset=utf-8');
    response.setHeader('Cache-Control', 'no-store');
    response.setHeader('X-Content-Type-Options', 'nosniff');
    try {
      if (request.method === 'GET' && request.url === '/health') {
        response.end(JSON.stringify({ ok: true }));
        return;
      }
      // Only the loopback message service consumes this read-only grant
      // snapshot. Never expose this path via the public /v1 reverse proxy.
      if (request.url==='/internal/maiim/authority' && request.method==='GET') {
        if (request.socket.remoteAddress!=='127.0.0.1' || request.headers['x-real-ip'] ||
            request.headers['x-forwarded-for'] || request.headers.origin || !service.authorizeStudio) {
          response.writeHead(403); response.end('{}'); return;
        }
        const snapshot=service.authorizeStudio(request.headers);
        response.writeHead(snapshot ? 200 : 401);
        response.end(JSON.stringify(snapshot || {}));
        return;
      }

      let bytes = 0;
      const chunks = [];
      for await (const chunk of request) {
        bytes += chunk.length;
        if (bytes > MAX_BODY_BYTES) {
          response.writeHead(413);
          response.end(JSON.stringify({ error: 'Request is too large' }));
          return;
        }
        chunks.push(chunk);
      }
      let body = {};
      if (bytes) {
        try { body = JSON.parse(Buffer.concat(chunks, bytes).toString('utf8')); }
        catch {
          response.writeHead(400);
          response.end(JSON.stringify({ error: 'Invalid JSON' }));
          return;
        }
      }
      const url = new URL(request.url, 'http://localhost');
      const path = url.pathname;
      // 本进程只监听 loopback。Nginx 必须覆盖 X-Real-IP，不能透传客户端自填值。
      const ip = request.headers['x-real-ip'] || request.socket.remoteAddress;
      const result = await service.handle({ method: request.method, path, body,
                                            headers: request.headers, ip,
                                            query: url.searchParams });
      // Only successful account login and token renewal carry node routes.
      // Unrelated credential and media endpoints keep their original schemas.
      if (result.statusCode === 200 && path.startsWith('/v1/auth/') &&
          result.body?.access_token && result.body.refresh_token && result.body.user?.id) {
        const nodes = routes(result.body.user.id, result.body.device_slot);
        if (nodes) result.body = {...result.body, maiim_nodes:nodes};
      }
      response.writeHead(result.statusCode, result.headers || {});
      response.end(result.statusCode === 302 ? '' : JSON.stringify(result.body));
    } catch {
      if (!response.headersSent) response.writeHead(500);
      response.end(JSON.stringify({ error: 'Internal service error' }));
    }
  });
}

function start(env = process.env) {
  const requireDeviceSlot = requireDeviceSlotFromEnv(env.MAICHAT_AUTH_REQUIRE_DEVICE_SLOT);
  if (env.MAICHAT_VIDEO_CIRCLE_ENABLED === '1' &&
      (!env.MAICHAT_AUTH_ADMIN_SECRET || env.MAICHAT_AUTH_ADMIN_SECRET.length < 32))
    throw new Error('Video circle requires an authenticated admin review server');
  if (!env.MAICHAT_AUTH_DB_PATH || !env.MAICHAT_AUTH_HMAC_KEY ||
      !env.MAICHAT_IM_SECRET_KEY || !env.MAICHAT_IM_SDK_APP_ID)
    throw new Error('Auth database or server signing secrets are missing');
  const db = openStore(env.MAICHAT_AUTH_DB_PATH);
  const sms = createAliyunSmsSender(env);
  const cloudDriveOptions = cloudDriveFromEnv(env);
  const imOptions = {
    sdkAppId: Number(env.MAICHAT_IM_SDK_APP_ID), imSecret: env.MAICHAT_IM_SECRET_KEY,
    adminUser: env.MAICHAT_IM_ADMIN_USER || 'administrator',
    origin: env.MAICHAT_IM_REST_ORIGIN || 'https://console.tim.qq.com'
  };
  const friendWriter = createTencentFriendWriter(imOptions);
  const provision = createTencentAccountProvisioner(imOptions);
  const service = createAuthService({
    remoteIceNodes: readIceNodes(env.MAICHAT_REMOTE_ICE_NODES),
    db, sms, secret: env.MAICHAT_AUTH_HMAC_KEY,
    imSecret: env.MAICHAT_IM_SECRET_KEY,
    videoCircle: videoCircleFromEnv(env),
    cloudDrive: cloudDriveOptions,
    sessionAttachments: sessionAttachmentOptionsFromEnv(env,cloudDriveOptions),
    issueArkCredential: createArkCredentialIssuer(env),
    issueBailianCredential: createBailianCredentialIssuer(env),
    issueAccountModelKeys: createAccountModelKeyIssuer(env),
    issueAsrCredential: createAsrCredentialIssuer(env),
    issueSentenceCredential: createAsrCredentialIssuer(env, { sentence: true }),
    issueAliyunAsrCredential: createAliyunAsrCredentialIssuer(env),
    socialVerifiers: createSocialVerifiers(env),
    sdkAppId: Number(env.MAICHAT_IM_SDK_APP_ID),
    provisionTestImAccount: provision,
    // Studio rollout is independent of MaiChat desktop login. The loopback
    // fixture has its own process and cannot be enabled by this flag.
    studio: env.MAICHAT_STUDIO_ENABLED === '1' ? { provision,rosterChanged:studioRosterNotifier(env) } : null,
    requireDeviceSlot
  });
  const profileWriter = createTencentProfileWriter({
    sdkAppId: Number(env.MAICHAT_IM_SDK_APP_ID), imSecret: env.MAICHAT_IM_SECRET_KEY,
    adminUser: env.MAICHAT_IM_ADMIN_USER || 'administrator',
    origin: env.MAICHAT_IM_REST_ORIGIN || 'https://console.tim.qq.com'
  });
  const port = Number(env.MAICHAT_AUTH_PORT || 9100);
  if (!Number.isInteger(port) || port < 1 || port > 65535)
    throw new Error('Invalid auth port');
  // 即使长期无人登录，也按天清理过期安全记录；重启时先补做一次。
  service.cleanupExpiredRecords();
  const maintenance = setInterval(() => service.cleanupExpiredRecords(),
    24 * 60 * 60 * 1000);
  maintenance.unref();
  let cloudSweepRunning = false;
  const cloudSweep = async () => {
    if (cloudSweepRunning) return;
    cloudSweepRunning = true;
    try {
      // Drive maintenance failure must not skip the independent chat deadlines.
      for (const sweep of [service.cleanupSessionAttachments,service.cleanupCloudDrive]) {
        if (!sweep) continue;
        try { await sweep(); }
        catch { process.stderr.write('MaiChat storage cleanup failed\n'); }
      }
    } finally { cloudSweepRunning = false; }
  };
  void cloudSweep();
  const cloudMaintenance = setInterval(cloudSweep, 60 * 60 * 1000);
  cloudMaintenance.unref();
  let friendSyncRunning = false;
  const friendSync = setInterval(async () => {
    if (friendSyncRunning) return;
    friendSyncRunning = true;
    try { await syncPendingFriendActions(db, friendWriter); }
    catch { process.stderr.write('MaiChat friend IM sync failed\n'); }
    finally { friendSyncRunning = false; }
  }, 5_000);
  friendSync.unref();
  let profileSyncRunning = false;
  const profileSync = setInterval(async () => {
    if (profileSyncRunning) return;
    profileSyncRunning = true;
    try { await syncPendingProfileActions(db, profileWriter); }
    catch { process.stderr.write('MaiChat profile IM sync failed\n'); }
    finally { profileSyncRunning = false; }
  }, 5_000);
  profileSync.unref();
  const server = createServer(service, require('./maiim-routes').sessionRoutes(env.MAIIM_NODES));
  // An isolated peer preview may use the account process for route metadata
  // only. Never mount private directory methods on the public HTTP router.
  if (Object.hasOwn(env,'MAIIM_DIRECTORY_PORT')) {
    const directory=require('./maiim-directory').startDirectory(env);
    server.once('close',()=>directory.close());
  }
  server.on('close', () => {
    clearInterval(maintenance); clearInterval(cloudMaintenance);
    clearInterval(friendSync); clearInterval(profileSync);
  });
  server.listen(port, '127.0.0.1');
  if (env.MAICHAT_AUTH_ADMIN_SECRET) {
    const adminPort = Number(env.MAICHAT_AUTH_ADMIN_PORT || 9101);
    if (!Number.isInteger(adminPort) || adminPort < 1 || adminPort > 65535 || adminPort === port)
      throw new Error('Invalid admin port');
    const adminServer = createAdminServer({ db, service,
      secret: env.MAICHAT_AUTH_ADMIN_SECRET });
    adminServer.listen(adminPort, '127.0.0.1');
    server.on('close', () => adminServer.close());
  }
  return server;
}

if (require.main === module) start();

module.exports = { createServer, start, requireDeviceSlotFromEnv, studioRosterNotifier,
  videoCircleFromEnv, cloudDriveFromEnv, cloudDriveAllowedAccountsFromEnv,
  sessionAttachmentAuthorizerFromEnv,sessionAttachmentOptionsFromEnv };
