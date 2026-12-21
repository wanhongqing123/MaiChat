'use strict';

const { createHash, createHmac } = require('node:crypto');
const { isIPv4 } = require('node:net');
const { createUserSig } = require('./usersig');

// IM 仍按账号登录。TRTC 按账号+设备派生独立身份，避免同账号两端进同房互踢。
// 身份格式与 Qt/iOS 共用固定测试向量；不可接受客户端自报的任意 UserID。
function remoteDesktopUserId(ownerUserId, deviceId) {
  if (typeof ownerUserId !== 'string' || !/^[A-Za-z0-9_-]{1,32}$/.test(ownerUserId) ||
      typeof deviceId !== 'string' || !/^[A-Za-z0-9_-]{16,128}$/.test(deviceId))
    throw new TypeError('Invalid remote desktop device');
  return 'rd_' + createHash('sha256')
    .update('maichat-remote-v2\0' + ownerUserId + '\0' + deviceId).digest('hex').slice(0, 24);
}

function remoteDesktopCredential(ownerUserId, body, sdkAppId, secret, issuedAt) {
  if (!body || typeof body !== 'object' || Array.isArray(body) ||
      Object.keys(body).length !== 1 || !Object.hasOwn(body, 'device_id')) return null;
  let userId;
  try { userId = remoteDesktopUserId(ownerUserId, body.device_id); } catch { return null; }
  const lifetime = 7 * 24 * 60 * 60; // 沿用现有 IM 凭据有效期，不额外缩短长时间远控会话的重连窗口。
  return { sdk_app_id: sdkAppId, owner_user_id: ownerUserId, device_id: body.device_id,
    user_id: userId, user_sig: createUserSig(sdkAppId, userId, secret, issuedAt, lifetime),
    expires_at: issuedAt + lifetime };
}

// Only operator-configured relay addresses can be signed. Never include raw
// configuration or JSON parsing errors in logs, as they may contain secrets.
function readIceNodes(value) {
  if (!value) return [];
  let nodes;
  try { nodes = JSON.parse(value); } catch {}
  if (!Array.isArray(nodes) || !nodes.length || nodes.length > 2 ||
      nodes.some(node => !node || !isIPv4(node.host) ||
        typeof node.secret !== 'string' || !/^[a-f0-9]{64}$/.test(node.secret)) ||
      new Set(nodes.map(n => n.host)).size !== nodes.length ||
      new Set(nodes.map(n => n.secret)).size !== nodes.length)
    throw new Error('Invalid remote desktop ICE configuration');
  return nodes;
}

// TURN REST uses the shared secret as text, not hex-decoded bytes. WebRTC
// clients only receive expiring passwords, never the server provisioning key.
function remoteDesktopIce(ownerUserId, body, nodes, issuedAt) {
  if (!body || typeof body !== 'object' || Array.isArray(body) ||
      Object.keys(body).length !== 1 || !Object.hasOwn(body, 'device_id')) return null;
  let userId;
  try { userId = remoteDesktopUserId(ownerUserId, body.device_id); } catch { return null; }
  const expires = issuedAt + 3600;
  const username = expires + ':' + userId;
  const ice = nodes.map(({ host, secret }) => ({
    urls: ['turn:' + host + ':3478?transport=udp', 'turn:' + host + ':3478?transport=tcp'],
    username, credential: createHmac('sha1', secret).update(username).digest('base64')
  }));
  return { owner_user_id: ownerUserId, device_id: body.device_id, user_id: userId,
    expires_at: expires, ice_transport_policy: 'relay', ice_servers: ice };
}

module.exports = { remoteDesktopUserId, remoteDesktopCredential, readIceNodes, remoteDesktopIce };
