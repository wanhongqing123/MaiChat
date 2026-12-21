'use strict';

// Online-only control frames on the existing MaiIM connection. No mailbox,
// history, push notification, application-level retry or independent socket.
function createRemoteDesktopRelay(authorize, friendAccess, send) {
  const endpoints = new Map();
  const id = value => typeof value === 'string' && /^[A-Za-z0-9_-]{1,128}$/.test(value);
  const kinds = new Set(['discover', 'device', 'invite', 'accept', 'reject', 'stop', 'notice']);

  function remove(socket) { endpoints.delete(socket); }

  function register(endpoint, device) {
    const {socket, principal} = endpoint;
    if (!id(device) || device.length < 16 || !id(principal.imUserId)) return false;
    const previous = endpoints.get(socket);
    if (previous) return previous.device === device;
    endpoints.set(socket, { ...endpoint, device });
    return true;
  }

  async function verified(endpoint) {
    const fresh = await authorize(endpoint.headers);
    const {principal, socket} = endpoint;
    return fresh && fresh.accountId === principal.accountId && fresh.slot === principal.slot &&
      fresh.loginSessionId === principal.loginSessionId && fresh.imUserId === principal.imUserId &&
      endpoint.current() && endpoints.get(socket) === endpoint;
  }

  async function forward(socket, body, deadline) {
    const source = endpoints.get(socket);
    const { peer, signal } = body;
    if (!source) return 409;
    if (!id(peer) || !signal || !kinds.has(signal.type) || signal.v !== 2 ||
        signal.sourceDeviceId !== source.device || !id(signal.sessionId) ||
        Buffer.byteLength(JSON.stringify(signal)) > 49152) return 400;
    const discovery = signal.type === 'discover';
    if (discovery ? !!signal.targetDeviceId : !id(signal.targetDeviceId)) return 400;
    if (signal.sdp !== undefined && (signal.type !== 'notice' || typeof signal.sdp !== 'string' ||
        !['webrtc-offer', 'webrtc-answer'].includes(signal.noticeCode))) return 400;
    const bearer = source.headers.authorization;
    if (!await verified(source) || bearer !== source.headers.authorization) return 401;
    const { accountId, imUserId } = source.principal;
    let targetAccount = accountId;
    if (imUserId !== peer) {
      // Look up the destination under the same bearer just verified for this socket.
      // No account identifiers or contact names supplied by the client confer access.
      const link = await friendAccess({ authorization:bearer }, { action:'desktop', peer_im_id:peer });
      if (!link || !id(link.peer) || link.peer === accountId) return 403;
      targetAccount = link.peer;
    }
    // Bind to the exact socket generation. Never deliver a stale invite to a
    // replacement login, even when the installation ID remains unchanged.
    const targets = [...endpoints.values()].filter(other => other.socket !== socket &&
      other.principal.accountId === targetAccount && other.principal.imUserId === peer &&
      (discovery || other.device === signal.targetDeviceId));
    if (!discovery && targets.length !== 1) return 409;
    const valid = await Promise.all(targets.map(verified));
    if (!source.current() || endpoints.get(socket) !== source || Date.now() > deadline) return 409;
    let count = 0;
    for (const [index, target] of targets.entries()) {
      if (valid[index] && target.current() && endpoints.get(target.socket) === target &&
          send(target.socket, { type: 'desktop.signal', from: imUserId, signal })) ++count;
    }
    return discovery || count ? 200 : 409;
  }
  return { register, remove, forward };
}

module.exports = { createRemoteDesktopRelay };
