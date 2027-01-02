'use strict';

const http = require('node:http');
const gzip = require('node:util').promisify(require('node:zlib').gzip);
const {createHash}=require('node:crypto');
const { wireFor } = require('./maiim-wire');
const { WebSocket, WebSocketServer } = require('ws');
const { openSessionSyncStore } = require('./session-sync-store');
const { createSessionSyncService, DEVICE_SLOTS } = require('./session-sync-service');
const { configured,accountReader } = require('./maiim-origin');

const logs=require('./maiim-diagnostics');
const {budget:studioBudget}=require('./studio-stream');
const MAX_BODY_BYTES = 96 * 1024;
// Installed shared sockets accept at most 1 MiB per complete WS message.
// Live events are chunked, but a history response is one correlated message.
const MAX_HISTORY_RESPONSE_BYTES = 1024 * 1024;

function createServer(service, authorize = async () => null, options = {}) {
  const server = http.createServer(async (request, response) => {
    response.setHeader('Content-Type', 'application/json; charset=utf-8');
    response.setHeader('Cache-Control', 'no-store');
    response.setHeader('X-Content-Type-Options', 'nosniff');
    try {
      // Preserve the smaller Studio wire budgets on the message listener.
      const studio=request.url.startsWith('/v1/auth/studio/maiim/');
      const budget=studio ? studioBudget(request.url.split('/').at(-1)) : MAX_BODY_BYTES;
      let bytes = 0;
      const chunks = [];
      for await (const chunk of request) {
        bytes += chunk.length;
        if (bytes > budget) {
          if (studio) logs.emit({op:'http',status:413,reason:'request_oversize'});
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
          if (studio) logs.emit({op:'http',status:400,reason:'invalid_json'});
          response.writeHead(400);
          response.end(JSON.stringify({ error: 'Invalid JSON' }));
          return;
        }
      }
      const path = new URL(request.url, 'http://localhost').pathname;
      if (request.method === 'GET' && path === '/health') {
        response.end(JSON.stringify({ ok: true }));
        return;
      }
      // Only the co-located account service can invalidate a roster. The
      // opaque scope is a wake-up hint, never authentication or new roster data.
      if (path==='/internal/maiim/studio-roster') {
        if (request.method!=='POST' || request.socket.remoteAddress!=='127.0.0.1' ||
            request.headers['x-real-ip'] || request.headers['x-forwarded-for'] || request.headers.origin ||
            !service.studioStream || typeof body?.scope!=='string' || !/^[0-9a-f]{64}$/.test(body.scope)) {
          response.writeHead(403);response.end('{}');return;
        }
        service.studioStream.rosterChanged(body.scope);
        response.writeHead(204);response.end();return;
      }
      const result = await service.handle({ method: request.method,
        path: request.url, body, headers: request.headers });
      // Only negotiated, read-only history batches may exceed the legacy
      // page budget. Compress asynchronously and keep small polls cheap.
      let payload=JSON.stringify(result.body);
      if (request.url==='/v1/auth/studio/maiim/history' && body?.history_batch===1 &&
          result.statusCode===200 && payload.length>4096 &&
          request.headers['accept-encoding']?.split(',').some(v=>v.trim().toLowerCase()==='gzip')) {
        payload=await gzip(payload,{level:1});
        response.setHeader('Content-Encoding','gzip');
      }
      response.writeHead(result.statusCode);
      response.end(payload);
    } catch (error) {
      if (!response.headersSent)
        response.writeHead(error?.code === 'AUTH_UNAVAILABLE' ? 503 : 500);
      response.end(JSON.stringify({ error: error?.code === 'AUTH_UNAVAILABLE'
        ? 'Account service is unavailable' : 'Internal service error' }));
    }
  });
  return attachWebSocket(server, service, authorize, options);
}

function attachWebSocket(server, service, authorize = async () => null, options = {}) {
  const desktop = require('./remote-desktop-relay').createRemoteDesktopRelay(authorize, options.friendAccess, send);
  const sockets = new Map();
  const connected = new Set();
  const drains = new Set();
  // The HTTP close event may precede WebSocket close callbacks. Keep the
  // database alive until even superseded sockets have released their routes.
  server.drainSessions = () => new Promise(resolve=>{
    if (!connected.size) return resolve();
    drains.add(resolve);
    for (const socket of connected) socket.terminate();
  });
  const upgrades = new WebSocketServer({ noServer: true, clientTracking: false,
    maxPayload: MAX_BODY_BYTES, perMessageDeflate: false });

  function rejectUpgrade(socket, status) {
    socket.end(`HTTP/1.1 ${status}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
  }
  function send(socket, value) {
    if (socket.readyState !== WebSocket.OPEN) return false;
    if (socket.bufferedAmount > 1024 * 1024) {
      socket.close(1013, 'Device is not receiving messages');
      return false;
    }
    socket.send(JSON.stringify(value));
    return true;
  }
  // Token families are disjoint. A failed workstation handshake must never
  // fall through to account presence, session controls or desktop signaling.
  function authenticate(headers,stream) {
    if (/^Bearer mi1_[A-Za-z0-9_-]{43}$/.test(headers?.authorization))
      return service.studioStream?.identify(headers) ?? null;
    return authorize(headers,stream);
  }
  function removed(socket) {
    connected.delete(socket);
    if (!connected.size) {
      for (const resolve of drains) resolve();
      drains.clear();
    }
  }
  function connect(socket, request, principal) {
    if (principal.workstation) {
      connected.add(socket);
      const transport=socket.stream ? (socket.stream.encrypted?'tls':'quic') : 'wss';
      return service.studioStream.connect(socket,{authorization:request.headers.authorization},
        principal,send,()=>removed(socket),op=>options.observeStudio?.(transport,op));
    }
    const route = `${principal.accountId}:${principal.slot}:${principal.loginSessionId}`;
    const previous = sockets.get(route);
    if (previous && previous !== socket) previous.close(4001, 'Device connection replaced');
    sockets.set(route, socket);
    connected.add(socket);
    // Framing errors (including payload budget violations) are isolated
    // to the offending connection. ws initiates its protocol close.
    socket.on('error',()=>{ if (socket.readyState===WebSocket.OPEN) socket.terminate(); });
    let alive = true;
    let announced = false;
    let directory, wire, resolving;
    // Studio has independent installation IDs. Keep its snapshots out of the
    // creator replica, but use the same authenticated QUIC / TLS / WSS stream.
    let wantsStudio=false;
    const studioVersions=new Map();
    let incremental = false, localTimeline = false, releaseObserver, catalogTimer, snapshot;
    let catalogRevision = 0, catalogReading = false, catalogDirty = false;
    const identity = row => row.device_slot + '/' + row.id;
    // One synchronous write per directory. Split large directories on row
    // boundaries, never expose a partial directory to a desktop observer.
    function sendDirectory(frame, rows) {
      if (rows.length <= 500 || Buffer.byteLength(JSON.stringify(frame)) <= MAX_HISTORY_RESPONSE_BYTES)
        return send(socket,frame);
      const id = frame.id || '';
      for (let offset=0; offset<rows.length; offset+=500) {
        if (!send(socket,{type:'directory',id,offset,sessions:rows.slice(offset,offset+500)})) return false;
      }
      return send(socket, {...frame, directorySize:rows.length, ...(frame.body ?
        {body:{...frame.body,sessions:[]}} : {sessions:[]})});
    }
    let pushing = false;
    let pushAgain = false;
    let windowStarted = Date.now();
    let framesInWindow = 0;
    const headers = { ...request.headers };
    // A transport-local identity is never taken from client headers. A
    // delayed operation cannot renew the route of a replacement socket.
    const connection = {principal, current:()=>sockets.get(route)===socket && socket.readyState===WebSocket.OPEN};
    const call = (method, path, body = {}) => service.handle({ method, path, body, headers, connection });
    function emitCatalog({sessions,devices,studios}) {
      if (wantsStudio && studios) for (const entry of studios) {
        if (studioVersions.get(entry.deviceId)===entry.revision) continue;
        if (!send(socket,{type:'studio.catalog',ownerId:principal.accountId,entry})) return;
        studioVersions.set(entry.deviceId,entry.revision);
      }
      if (!incremental) return sendDirectory({type:'catalog',sessions,devices},sessions);
      const rows = new Map(sessions.map(row=>[identity(row),JSON.stringify(row)]));
      const previous = snapshot;
      snapshot = {rows,devices:JSON.stringify(devices)};
      const base = String(catalogRevision);
      if (previous) {
        const changed = sessions.filter(row=>previous.rows.get(identity(row))!==rows.get(identity(row)));
        const removed = [...previous.rows.keys()].filter(id=>!rows.has(id));
        if (!changed.length && !removed.length && previous.devices===snapshot.devices) return;
        const delta = {type:'catalog.delta',base,revision:String(catalogRevision+1),sessions:changed,removed,devices};
        if (Buffer.byteLength(JSON.stringify(delta)) < 96*1024) {
          ++catalogRevision;
          return send(socket,delta);
        }
      }
      return sendDirectory({type:'catalog',revision:String(++catalogRevision),sessions,devices},sessions);
    }
    // Coalesce bursts before fetching a directory. Serialize reads so a
    // slower authorization cannot overwrite a newer directory snapshot.
    async function pushCatalog() {
      if (catalogReading) { catalogDirty = true; return; }
      catalogReading = true;
      try {
        do {
          catalogDirty = false;
          if (socket.readyState !== WebSocket.OPEN) return;
          const result = await call('GET','/v1/session-sync/sessions',wantsStudio?{studio_catalog:1}:{});
          if (socket.readyState !== WebSocket.OPEN) return;
          if (result.statusCode !== 200) { socket.close(1008,'Account session expired'); return; }
          emitCatalog(result.body);
        } while (catalogDirty);
      } finally { catalogReading = false; }
    }
    async function pushInbox() {
      if (!announced) return;
      if (pushing) { pushAgain = true; return; }
      pushing = true;
      try {
        do {
          pushAgain = false;
          if (socket.readyState !== WebSocket.OPEN) return;
          const result = await call('GET', '/v1/session-sync/poll?wait_ms=0');
          if (result.statusCode === 409 || result.statusCode === 401) {
            socket.close(1008, 'Device login replaced');
            return;
          }
          if (result.statusCode !== 200) return;
          const messages = result.body.messages;
          // Keep large responses out of the control frame. Reuse ordered
          // binary credits so a stalled diff cannot block a stop receipt.
          const ordinary = [], large = [];
          for (const row of messages) {
            if (row.kind==='session.result' && Buffer.byteLength(JSON.stringify(row))>88*1024)
              large.push(row);
            else ordinary.push(row);
          }
          if (ordinary.length) send(socket,{type:'inbox',messages:ordinary});
          for (const row of large) {
            const page={type:'inbox',messages:[row]};
            if (wire) wire.respond('room.sync',page);
            else send(socket,page);
          }
        } while (pushAgain && socket.readyState === WebSocket.OPEN);
      } finally { pushing = false; }
    }
    const unsubscribe = service.subscribe(principal,
      () => { void pushInbox().catch(() => socket.close(1011)); },
      change => {
        if (change?.studio && !wantsStudio) return;
        if (!announced || (change && !incremental && !change.stateChanged)) return;
        if (!incremental || !change) return void pushCatalog().catch(() => socket.close(1011));
        if (!catalogTimer) catalogTimer = setTimeout(() => {
          catalogTimer = undefined;
          void pushCatalog().catch(() => socket.close(1011));
        },60);
      });
    const heartbeat = setInterval(() => {
      if (!alive) { socket.terminate(); return; }
      alive = false;
      socket.ping();
    }, 25000);
    socket.on('pong', () => { alive = true; });
    socket.on('close', () => {
      desktop.remove(socket);
      clearInterval(heartbeat);
      clearTimeout(catalogTimer);
      releaseObserver?.();
      unsubscribe();
      if (sockets.get(route) === socket) {
        sockets.delete(route);
        service.markDisconnected(principal,connection);
      }
      removed(socket);
    });
    // Validate and charge each incoming frame before scheduling. Limit work
    // to one active request per lane, even during large history backfills.
    let live = Promise.resolve();
    let acknowledgements = Promise.resolve();
    let background = Promise.resolve();
    const failed = () => socket.close(1011, 'Device request failed');
    socket.on('message', (data, binary) => {
      if (socket.readyState !== WebSocket.OPEN) return;
      if (binary && !wire) { socket.close(1003, 'Negotiate binary frames first'); return; }
      let frame;
      try {
        frame = binary ? wire.receive(data) : JSON.parse(data.toString('utf8'));
        // Only a matching outstanding history fragment earns a credit.
        if (binary && frame===null) return;
      } catch { socket.close(1007, 'Invalid device frame'); return; }
      if (Date.now() - windowStarted >= 60_000) {
        windowStarted = Date.now();
        framesInWindow = 0;
      }
      if (++framesInWindow > 600) { socket.close(1008, 'Device request rate exceeded'); return; }
      const id = frame?.id;
      const op = frame?.op;
      if (typeof id !== 'string' || !/^[A-Za-z0-9_-]{1,64}$/.test(id) ||
          !['presence', 'catalog', 'send', 'ack', 'publish', 'history',
            'room.live','room.follow','room-delete', 'friend-session', 'reauth', 'room.sync', 'heartbeat', 'session.submit', 'session.control', 'session.commit', 'session.query',
            'session.invoke','session.resolve','session.lookup','desktop.signal'].includes(op) ||
          !frame.body || typeof frame.body !== 'object' || Array.isArray(frame.body)) {
        socket.close(1008, 'Invalid device request');
        return;
      }
      // One bounded response assembly per authenticated connection. Check
      // the inner ID and opcode before dispatch through normal authorization.
      if (op==='session.resolve' && frame.body.part!==undefined) {
        const {part,final,chunk}=frame.body;
        if (!announced || typeof chunk!=='string' || !chunk.length || typeof final!=='boolean' ||
            (!resolving && part!==0) || (resolving && (resolving.id!==id || resolving.count!==part))) {
          socket.close(1008,'Invalid result part'); return;
        }
        resolving ??= {id,count:0,bytes:0,chunks:[]};
        resolving.bytes+=Buffer.byteLength(chunk);
        if (++resolving.count>32 || resolving.bytes>800*1024) { socket.close(1009,'Result too large');return; }
        resolving.chunks.push(chunk);
        if (!final) return;
        try { frame=JSON.parse(resolving.chunks.join('')); } catch { socket.close(1007,'Invalid result');return; }
        resolving=undefined;
        if (frame?.op!==op || frame.id!==id || !frame.body || typeof frame.body!=='object' ||
            Array.isArray(frame.body) || frame.body.part!==undefined) {
          socket.close(1008,'Mismatched result');return;
        }
      }
      const desktopDeadline = Date.now() + 10000;
      const execute = async () => {
        if (socket.readyState !== WebSocket.OPEN || sockets.get(route) !== socket) return;
        if (op === 'presence' && frame.body.page !== undefined) {
          // All pages share one response ID and socket. Older servers reject
          // these packets (no sessions field) instead of replacing the catalog.
          const {page,rows,final} = frame.body;
          if (page === 0) directory = {id,rows:[]};
          if (directory?.id !== id || !Array.isArray(rows) || rows.length < 1 ||
              page !== directory.rows.length || page+rows.length > 4096 || typeof final !== 'boolean') {
            directory = undefined;
            send(socket,{type:'response',id,status:400,body:{error:'Invalid directory page'}});
            return;
          }
          directory.rows.push(...rows);
          if (!final) return;
          frame.body.sessions = directory.rows;
        }
        directory = undefined;
        if (op === 'reauth') {
          const token = frame.body.access_token;
          if (typeof token !== 'string' || !/^[A-Za-z0-9_-]{43}$/.test(token)) {
            socket.close(1008, 'Invalid reauthorization');
            return;
          }
          let next;
          try { next = await authorize({ authorization: `Bearer ${token}` }); }
          catch {
            send(socket, { type: 'response', id, status: 503,
              body: { error: 'Account service is unavailable' } });
            return;
          }
          if (!next || next.accountId !== principal.accountId ||
              next.slot !== principal.slot ||
              next.loginSessionId !== principal.loginSessionId) {
            socket.close(1008, 'Device login replaced');
            return;
          }
          headers.authorization = `Bearer ${token}`;
          send(socket, { type: 'response', id, status: 200, body: {} });
          return;
        }
        if (!announced && op !== 'presence') {
          send(socket, { type: 'response', id, status: 409,
            body: { error: 'Device presence is required' } });
          return;
        }
        if (op === 'desktop.signal') {
          let status;
          try { status = await desktop.forward(socket, frame.body, desktopDeadline); }
          catch { status = 503; }
          send(socket, { type:'response', id, status,
            body:status === 200 ? {} : { error:'Remote desktop unavailable' } });
          return;
        }
        if (localTimeline && ['room.sync','publish','history'].includes(op)) {
          send(socket,{type:'response',id,status:409,body:{error:'Session history is local'}});
          return;
        }
        if ((op==='room.sync' || op==='heartbeat') && !incremental) {
          send(socket,{type:'response',id,status:409,body:{error:'Negotiate sync first'}});
          return;
        }
        const method = op === 'catalog' || op === 'history' ? 'GET' : 'POST';
        const path = op === 'history'
          ? `/v1/session-sync/history?${new URLSearchParams(frame.body)}`
          : `/v1/session-sync/${op === 'catalog' ? 'sessions' : op}`;
        // Device notification credentials are never part of catalog state,
        // the cross-node protocol or a persisted presence record.
        const desktopCapable = op === 'presence' && frame.body.remote_desktop === 1;
        if (op === 'presence') delete frame.body.remote_desktop;
        const registration = op==='presence' ? frame.body.session_push : undefined;
        if (registration!==undefined) delete frame.body.session_push;
        const result = await call(method, path, frame.body);
        if (desktopCapable && result.statusCode === 200 && sockets.get(route) === socket &&
            desktop.register({ socket, principal, headers, current: () =>
              sockets.get(route) === socket && socket.readyState === WebSocket.OPEN }, frame.body.device_id))
          result.body.remote_desktop = 1;
        if (result.statusCode===200 && op==='presence' && frame.body.maiim_sync===1 && service.observe && options.incremental!==false) {
          incremental = true;
          wantsStudio=frame.body.studio_catalog===1;
          // The authenticated socket owns its subscriptions. A replaced
          // login or closed socket must never receive delayed live events.
          releaseObserver ??= service.observe(principal, event=>{
            if (sockets.get(route)===socket && announced) send(socket,event);
          });
          localTimeline=frame.body.maiim_local===1;
          result.body.maiim_local=1;
          // Only an upgraded client should originate resume packets. Older
          // servers would interpret a replay as a fresh room publication.
          if (localTimeline && frame.body.maiim_resume===1) {
            result.body.maiim_resume=1;
            if (frame.body.maiim_mailbox===1) result.body.maiim_mailbox=1;
            result.body.owner_slot=principal.slot;
          }
          // A new viewer login must not hide that installation's own rows.
          // Derive this partition from the authenticated account, never a
          // caller-provided account identifier. It is not a routing grant.
          result.body.timeline_scope=createHash('sha256').update(JSON.stringify([
            principal.accountId,principal.slot,frame.body.device_id])).digest('hex');
          if (options.push && registration && sockets.get(route)===socket)
            options.push.bind(principal,result.body.timeline_scope,registration);
          result.body.maiim_sync = 1;
          result.body.maiim_parts = 1;
          if (frame.body.maiim_wire===1 && options.binary!==false) {
            wire ??= wireFor(socket);
            result.body.maiim_wire = 1;
          }
        }
        let response = { type:'response',id,status:result.statusCode,body:result.body };
        if (result.statusCode === 200 && (op === 'catalog' || (op === 'friend-session' &&
            frame.body.action === 'catalog')) && Array.isArray(result.body.sessions)) {
          sendDirectory(response,result.body.sessions);
          return;
        }
        if ((op === 'history' || op === 'room.sync' || op === 'friend-session') && Buffer.byteLength(JSON.stringify(response)) > MAX_HISTORY_RESPONSE_BYTES) {
          // Preserve the request and the socket. Shortening the successful page
          // would make count-based clients falsely mark history as exhausted.
          response = { type:'response',id,status:413,body:{
            error:'History response is too large; request fewer messages.',
            errorCode:'HISTORY_RESPONSE_TOO_LARGE'
          } };
        }
        if (binary && ['session.invoke','session.lookup'].includes(op) &&
            Buffer.byteLength(JSON.stringify(response))>88*1024) wire.respond('room.sync',response);
        else if (binary) wire.respond(op,response);
        else send(socket,response);
        if (op==='heartbeat' && result.statusCode===200) {
          if (frame.body.revision!==String(catalogRevision)) snapshot = undefined;
          await pushCatalog();
        }
        if (op === 'presence' && result.statusCode === 200) {
          announced = true;
          await pushInbox();
          await pushCatalog();
        }
        if (result.statusCode === 401 || result.statusCode === 403)
          socket.close(1008, 'Account session expired');
      };
      // Keep FIFO within each lane. A directory change, reauth, room
      // deletion or friend operation fences all three. A burst of per-message
      // delivery ACKs must not block the user's next command or its result.
      // Each operation still authenticates independently in service.handle.
      if (['send','session.submit','session.control','session.commit','session.query','session.invoke','session.resolve','session.lookup','desktop.signal'].includes(op)) {
        live = live.then(execute).catch(failed);
      } else if (op === 'ack') {
        acknowledgements = acknowledgements.then(execute).catch(failed);
      } else if (op === 'history' || op === 'room.sync' || op === 'catalog' || op === 'publish' || op==='room.live') {
        background = background.then(execute).catch(failed);
      } else {
        const barrier = Promise.all([live, acknowledgements, background]).then(execute).catch(failed);
        live = acknowledgements = background = barrier;
      }
    });
  }
  // Both transports share the same authenticated route and disconnect guard.
  if (options.tcp) {
    const ingress=require('./maiim-quic').listenTls(options.tcp,authenticate,connect);
    server.tcpReady=ingress.listening;
    server.once('close',ingress.close);
    server.tcpReady.catch(()=>console.error('MaiIM TCP listener unavailable. WSS remains available.'));
  }
  if (options.quic) {
    const ingress = require('./maiim-quic').listenQuic(options.quic,authenticate,connect);
    server.quicReady = ingress.listening;
    server.once('close',ingress.close);
    server.quicReady.catch(()=>console.error('MaiIM UDP unavailable. WSS remains available.'));
  }
  server.on('upgrade', async (request, socket, head) => {
    const path = new URL(request.url, 'http://localhost').pathname;
    if (path !== '/v1/session-sync/ws') { rejectUpgrade(socket, '404 Not Found'); return; }
    try {
      const principal = await authenticate(request.headers);
      if (!principal) { rejectUpgrade(socket, '401 Unauthorized'); return; }
      if (!principal.accountId || !principal.slot || !principal.loginSessionId) {
        rejectUpgrade(socket, '403 Forbidden');
        return;
      }
      upgrades.handleUpgrade(request, socket, head,
        connection => connect(connection, request, principal));
    } catch { rejectUpgrade(socket, '503 Service Unavailable'); }
  });
  return server;
}

function createAccountAuthorizer(origin, fetcher = fetch) {
  const read=accountReader(origin,fetcher);
  return async headers => {
    const bearer = headers?.authorization;
    if (typeof bearer !== 'string' || !/^Bearer [A-Za-z0-9_-]{43}$/.test(bearer))
      return null;
    try {
      const response = await read('/v1/auth/me',{headers:{Authorization:bearer}});
      if (response.status===401 || response.status===403) return null;
      if (response.status !== 200) throw new Error('Account service is unavailable');
      const body = await response.json();
      const valid=value=>typeof value==='string' && /^[A-Za-z0-9_-]{1,128}$/.test(value);
      if (!valid(body.user?.id) || !valid(body.login_session_id) || !DEVICE_SLOTS.has(body.device_slot))
        throw Error('Invalid account response');
      return {accountId:body.user.id,slot:body.device_slot,loginSessionId:body.login_session_id,
        ...(valid(body.user.im_user_id) ? { imUserId:body.user.im_user_id } : {})};
    } catch {
      const error = new Error('Account service is unavailable');
      error.code = 'AUTH_UNAVAILABLE';
      throw error;
    }
  };
}

// Every operation is authorized against the account process. A workstation
// token is never promoted to a regular session or cached across a re-scan.
function createStudioAuthorizer(origin,fetcher=fetch) {
  const read=accountReader(origin,fetcher);
  return async headers=>{
    const bearer=headers?.authorization;
    if (typeof bearer!=='string' || !/^Bearer (?:mi1_)?[a-zA-Z0-9_-]{43}$/.test(bearer)) return null;
    try {
      const response=await read('/internal/maiim/authority',{headers:{Authorization:bearer}});
      if ([401,403].includes(response.status)) return null;
      if (response.status!==200) throw Error();
      const principal=await response.json();
      if (!principal.account || !principal.receiver || !principal.sender || !principal.human ||
          !Number.isSafeInteger(principal.expires) || !Array.isArray(principal.devices) ||
          !Array.isArray(principal.copies) || !principal.device ||
          (principal.device!=='owner' && !principal.grant_id)) throw Error();
      return principal;
    } catch {
      throw Object.assign(Error('Account service unavailable'),{code:'AUTH_UNAVAILABLE'});
    }
  };
}

function createFriendAccess(origin, fetcher = fetch) {
  const read=accountReader(origin,fetcher);
  return async (headers, request) => {
    // Desktop discovery only needs a confirmed account pair. The account service
    // can support this read without enabling shared Agent sessions or issuing an epoch.
    if (request.action === 'desktop' || request.action === 'chat' || request.action === 'chat-users') {
      const response = await read('/v1/friends', {headers:{Authorization:headers.authorization}});
      if (response.status !== 200) throw new Error('Friend list unavailable');
      const { friends } = await response.json();
      if (!Array.isArray(friends)) throw new Error('Invalid friend list');
      // The trial list is indexed by account ID. A user's IM address can
      // differ and must only be used for delivery after that filter.
      if (request.action === 'chat-users')
        return friends.map(row=>({peer:row.account_id,imUserId:row.im_user_id}));
      const match = friends.find(friend => friend?.im_user_id === request.peer_im_id);
      return match ? { peer:match.account_id } : null;
    }
    // This POST only reads the current relationship. Never retry a command.
    const response = await read(request.action === 'relay' ? '/v1/friends/relationship' : '/v1/friends/session-access', {
      method:'POST',
      headers:{Authorization:headers.authorization, 'Content-Type':'application/json'},
      body:JSON.stringify(request)
    });
    if (response.status === 404) return null;
    if (response.status !== 200) throw new Error('Friend access unavailable');
    return response.json();
  };
}

function start(env = process.env) {
  const dbPath = env.MAICHAT_SESSION_SYNC_DB_PATH;
  const port = Number(env.MAICHAT_SESSION_SYNC_PORT || 9102);
  const authPort = Number(env.MAICHAT_AUTH_PORT || 9100);
  if (!dbPath || !Number.isInteger(port) || port < 1 || port > 65535 ||
      !Number.isInteger(authPort) || authPort < 1 || authPort > 65535 ||
      port === authPort)
    throw new Error('Session sync configuration is incomplete');
  const db = openSessionSyncStore(dbPath);
  const origins=configured(env,'MAIIM_AUTH_ORIGIN','MAIIM_AUTH_ORIGINS',`http://127.0.0.1:${authPort}`);
  const authorize = createAccountAuthorizer(origins);
  const friendAccess = createFriendAccess(origins);
  const studio=env.MAICHAT_STUDIO_ENABLED==='1' ? {
    authorize:createStudioAuthorizer(origins),
    storage:require('./storage-signer-client').studioStorageFromEnv(env)
  } : null;
  // Opt-in parallel testing never changes existing Tencent conversations.
  const trialAccounts=require('./maiim-trial').trialAccounts(env.MAIIM_TRIAL_ACCOUNTS);
  if (trialAccounts && env.MAIIM_CHAT_GROUPS && env.MAIIM_CHAT_GROUPS!=='{}')
    throw Error('Trial groups must be created by participating accounts');
  const chat = env.MAIIM_CHAT_ENABLED === '1' ? {friendAccess,
    storage:require('./storage-signer-client').studioStorageFromEnv(env),
    groupMembers:require('./maiim-chat').chatDirectory(JSON.parse(env.MAIIM_CHAT_GROUPS || '{}'))} : null;
  const service = createSessionSyncService({ db, authorize, friendAccess, studio, chat, trialAccounts,
    relay:env.MAIIM_SESSION_RELAY_ENABLED==='1' ? {friendAccess} : null });
  // Roll back framing independently of the durable input/receipt ledger.
  const {sessionPush,appleProvider}=require('./maiim-push');
  const push=sessionPush(db,appleProvider(env),Date.now,chat && {trialAccounts,groupMembers:chat.groupMembers},!!studio);
  const server = createServer(service, authorize, {
    push, friendAccess,
    tcp:env.MAIIM_TCP_PORT ? {
      host:env.MAIIM_TCP_HOST,port:Number(env.MAIIM_TCP_PORT),
      certificate:env.MAIIM_TCP_CERT || env.MAIIM_QUIC_CERT,key:env.MAIIM_TCP_KEY || env.MAIIM_QUIC_KEY
    } : undefined,
    quic:env.MAIIM_QUIC_PORT ? {
      executable:env.MAIIM_QUIC_EXECUTABLE, certificate:env.MAIIM_QUIC_CERT, key:env.MAIIM_QUIC_KEY,
      host:env.MAIIM_QUIC_HOST, port:Number(env.MAIIM_QUIC_PORT)
    } : undefined,
    incremental:env.MAIIM_INCREMENTAL !== '0', binary:env.MAIIM_BINARY !== '0'
  });
  const alerts=push && setInterval(()=>push.tick().catch(()=>{}),2000);
  alerts?.unref();
  // Storage I/O belongs to maintenance, never the request or delivery path.
  let cleaning;
  const cleanFiles = () => {
    if (!service.cleanupChatFiles || cleaning) return;
    cleaning = service.cleanupChatFiles().then(pending=>{
      if (pending) process.stderr.write('MaiChat chat object cleanup pending: '+pending+'\n');
    }).catch(()=>process.stderr.write('MaiChat chat object cleanup failed\n'))
      .finally(()=>{ cleaning=undefined; });
  };
  cleanFiles();
  const maintenance = setInterval(() => { service.cleanup(); cleanFiles(); }, 60_000);
  maintenance.unref();
  server.on('close', () => {
    clearInterval(maintenance);
    clearInterval(alerts);
    push?.close();
    void Promise.all([server.drainSessions(),cleaning]).then(()=>db.close());
  });
  server.listen(port, '127.0.0.1');
  return server;
}

module.exports = { createServer, attachWebSocket, createAccountAuthorizer, createStudioAuthorizer, createFriendAccess, start };

if (require.main === module) {
  // Never silently open an independent writer when cluster configuration
  // is incomplete. Leave existing single-node deployments opt-in.
  const preview=['MAIIM_PEER_PREVIEW','MAIIM_DIRECTORY_URL','MAIIM_DIRECTORY_URLS',
    'MAIIM_DIRECTORY_ID','MAIIM_PEER_DB'].some(key=>Object.hasOwn(process.env,key));
  if (preview || ['MAIIM_NODE_ID','MAIIM_LEDGER_URL','MAIIM_MEMBERS','MAIIM_WORKERS'].some(k=>Object.hasOwn(process.env,k))) {
    const runtime=preview?require('./maiim-peer'):require('./maiim-cluster');
    runtime.start(process.env).catch(()=>{
      console.error('Session cluster configuration or startup failed');
      process.exit(1);
    });
  } else start();
}
