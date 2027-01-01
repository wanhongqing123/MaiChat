'use strict';

// Local simulator fixture: one MaiChat test account and a fake Mac Session.
// It never calls a model or reaches Tencent IM. Bind only to loopback.
const http = require('node:http');
const https = require('node:https');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { execFileSync } = require('node:child_process');
const { randomUUID, createHash } = require('node:crypto');
const { openStore } = require('./store');
const { createAuthService } = require('./service');
const { openSessionSyncStore } = require('./session-sync-store');
const { createSessionSyncService } = require('./session-sync-service');
const { attachWebSocket, createAccountAuthorizer, createFriendAccess } = require('./session-sync-server');

const port = Number(process.env.MAICHAT_SYNC_UI_AUTH_PORT || 18190);
const socketPort = Number(process.env.MAICHAT_SYNC_UI_SOCKET_PORT || 18191);
const modelPort = Number(process.env.MAICHAT_SYNC_UI_MODEL_PORT || 18189);
const circlePort = Number(process.env.MAICHAT_SYNC_UI_CIRCLE_PORT || 18444);
const accountID = 'sync-ui-test';
const viewerAccountID = 'sync-ui-viewer';
const password = 'local sync UI test passphrase';
const sessionID = 'ses_mock_mac';
// The same isolated WSS peer exercises both mobile adapters. Only these
// fixture slots can be selected, never an arbitrary external destination.
const phoneSlot = process.env.MAIIM_ANDROID_FIXTURE === '1' ? 'android_phone' : 'ios_phone';
const authDb = openStore(':memory:');
const syncDb = openSessionSyncStore(':memory:');
let fixtureTime = Date.now();
const circleObjects = new Map();
const circleUploadKeys = new Map();
const auth = createAuthService({
  db: authDb,
  sms: { async send() {} },
  secret: 'local-sync-ui-auth-hmac-secret-123456789',
  imSecret: 'local-sync-ui-im-secret-1234567890123',
  sdkAppId: 123456789,
  now: () => fixtureTime,
  videoCircle: {
    verifyUpload: async (owner, key) => {
      const object = circleObjects.get(key);
      return object && key.startsWith(`video-circle/${owner}/`)
        ? { exists: true, size_bytes: object.length, content_type: 'video/mp4' }
        : { exists: false };
    },
    signRead: async key => circleObjects.has(key)
      ? `https://localhost:${circlePort}/object/${encodeURIComponent(key)}` : null,
    deleteObject: async key => { circleObjects.delete(key); }
  }
});
const chatPair = process.env.MAICHAT_TEST_CHAT_PAIR === '1';
const pairImage = chatPair && require('./fixtures/maiim-device-pair').localImage(port);
const sync = createSessionSyncService({ db: syncDb,
  ...(chatPair ? {trialAccounts:new Set([accountID,viewerAccountID]),
    chat:{storage:pairImage.storage,friendAccess:createFriendAccess(`http://127.0.0.1:${port}`)}} : {}),
  authorize: createAccountAuthorizer(`http://127.0.0.1:${port}`) });
let macToken;
let phoneSession;
let phoneSocket;
let phoneSocketGeneration = 0;
// Cut the test phone's first commit before it reaches storage. The app
// must reconnect and report the same input without another model call.
let phoneInput;
let disconnectCommit = false;
let commitAttempts = 0;
let genericInputAcks = 0;
let inputGeneration = 0;
let pages = 0, deltas = 0;
// Observe the phone's live events in this disposable fixture. The product
// no longer exposes a transcript endpoint to the simulated Mac.
const phoneApprovals=new Map(), promptIds=new Set();

const phoneService = {...sync, async handle(request) {
  if (request.path === '/v1/session-sync/ack' && request.body.ids.some(id =>
      syncDb.prepare("SELECT 1 FROM sync_envelopes WHERE id=? AND kind='session.input'").get(id)))
    ++genericInputAcks;
  if (request.path === '/v1/session-sync/session.commit' &&
      request.body.request_id === phoneInput?.request_id) {
    ++commitAttempts;
    if (disconnectCommit) {
      disconnectCommit = false;
      phoneSocket.destroy();
      return {statusCode:503, body:{}};
    }
  }
  const answer = await sync.handle(request);
  if (request.path === '/v1/session-sync/room.live' && answer.statusCode===200) {
    phoneApprovals.set(request.body.session_id,request.body.permissions||[]);
    for (const message of request.body.messages) {
      if (phoneInput && message.role==='user' && message.parts.some(part=>part.text===phoneInput.text))
        promptIds.add(message.id);
    }
  }
  if (request.path.startsWith('/v1/session-sync/history?')) ++pages;
  if (request.path === '/v1/session-sync/room.sync' && request.body.session_id === sessionID) {
    if (answer.body.mode === 'page') ++pages;
    if (answer.body.mode === 'delta') ++deltas;
  }
  return answer;
}};
let macCreatedCount = 0;
let macSessions = [{ id: sessionID, title: 'Mac 本地测试任务',
  updated_at: Date.now(), busy: false }];
const workspaceSwitches = [];
const connectorWorkspaces = [];
const connectorCommands = [];
let macPermissions = [];
const macPermissionDecisions = [];
const controlReceipts = [];
const phoneControls = new Map();
const modelCalls = [];
const modelRequests = [];
let holdInputReceipts = false;
let maiimVersion = 1;
const invocations = [];
async function confirmInput(envelope, message) {
  if (envelope.kind === 'session.input') {
    const committed = await call(macToken, 'POST', '/v1/session-sync/session.commit', {
      from_slot: envelope.from_slot, from_login_session_id: envelope.from_login_session_id,
      session_id: envelope.session_id, session_epoch: envelope.session_epoch,
      input_id: envelope.id, request_id: envelope.payload.request_id,
      result: {ok:true, user_message_id:message.id}
    });
    if (committed.statusCode !== 200) throw new Error('Fixture commit failed');
    return;
  }
  await sendPayload(envelope, 'event', {type:'command_result', command_id:envelope.client_message_id,
    result:{ok:true,user_message_id:message.id}});
}
const heldInputReceipts = [];
const receivedInputs = [];
const messages = [{ id: 'msg_0001', role: 'assistant', created: 1,
  completed: 2, active: false,
  parts: [{ id: 'part_0001', kind: 'text', text: '这条历史来自本机假 Mac Session。' }] }];

// The simulator keeps its local history across runs. Both directions need
// one ordered ID space, including several inputs accepted in one millisecond.
let lastMessageTime=0;
function nextTextRow(role,text) {
  const created=lastMessageTime=Math.max(Date.now(),lastMessageTime+1);
  const id='msg_step_'+String(created).padStart(16,'0')+'_'+randomUUID();
  return {id,role,created,turnId:id,completed:created,active:false,parts:[{id,kind:'text',text}],
    conversation:{ns:'mai.conversation',v:1,kind:role==='user'?'input':'message',id,turnId:id,sessionId:sessionID}};
}

async function call(token, method, path, body = {}) {
  if (maiimVersion && method==='POST' && path==='/v1/session-sync/publish') {
    path='/v1/session-sync/room.live';
    if (body.messages?.length) ++deltas;
  }
  return sync.handle({ method, path, body,
    headers: { authorization: `Bearer ${token}` } });
}

async function resolveAction(item,result) {
  return call(macToken,'POST','/v1/session-sync/session.resolve',{input_id:item.id,
    request_id:item.client_message_id,invoke_epoch:item.invoke_epoch,result});
}

async function sendPayload(to, kind, value) {
  if (to.invoke_epoch) {
    if (value.request_id && value.request_id!==to.client_message_id) {
      const invalid=await resolveAction(to,{...value.result,requestId:value.request_id});
      if (invalid.statusCode!==409) throw new Error('Unbound result accepted');
      return;
    }
    if ((await resolveAction(to,value.result)).statusCode!==200) throw new Error('Action result failed');
    return;
  }
  const data = Buffer.from(JSON.stringify(value));
  const digest = createHash('sha256').update(data).digest('hex');
  const transferId = randomUUID().replaceAll('-', '');
  const chunkSize = 24 * 1024;
  const count = Math.max(1, Math.ceil(data.length / chunkSize));
  for (let index = 0; index < count; index++) {
    const payload = { transfer_id: transferId, chunk_index: index,
      chunk_count: count, sha256: digest,
      data_base64: data.subarray(index * chunkSize, (index + 1) * chunkSize).toString('base64') };
    const sent = await call(macToken, 'POST', '/v1/session-sync/send', {
      to_slot: to.from_slot, to_login_session_id: to.from_login_session_id,
      client_message_id: randomUUID().replaceAll('-', ''),
      session_id: to.session_id ?? sessionID, kind, payload
    });
    if (sent.statusCode !== 200) throw new Error(`Fixture send failed: ${sent.statusCode}`);
  }
}

async function fakeMacLoop() {
  while (true) {
    const result = await call(macToken, 'GET', '/v1/session-sync/poll?wait_ms=1000');
    if (result.statusCode !== 200) throw new Error(`Fixture poll failed: ${result.statusCode}`);
    for (const envelope of result.body.messages) {
      if (envelope.kind==='session.invoke') {
        invocations.push(envelope.payload.action);
        envelope.kind='command';
        if (envelope.payload.action==='get_session') {
          await resolveAction(envelope,{ok:true,session:envelope.session_id,model:'deepseek-flash',
            reasoningEffort:'',wire:'responses'});
          continue;
        }
      }
      if (envelope.kind === 'command' && envelope.session_id === 'session_lifecycle') {
        let lifecycleResult;
        if (envelope.payload.action === 'session_create') {
          // The virtual Mac has one project outside its default workspace.
          // Record which branch the phone requested without probing host files.
          const connector = ['host-codex','host-antigravity'].includes(envelope.payload.backend);
          const folder = envelope.payload.workspace_path;
          if (connector && folder !== undefined && folder !== '/work/project') {
            lifecycleResult = { ok: false, error: '请选择所属电脑上已有的工作目录' };
          } else {
            const createdID = connector ? 'hcx_' + randomUUID() : 'ses_remote_created_' + (++macCreatedCount);
            macSessions = [{ id: createdID, title: connector ? 'Codex · 新对话' : 'New session',
              updated_at: Date.now(), busy: false }, ...macSessions];
            if (connector) connectorWorkspaces.push(folder ?? null);
            lifecycleResult = { ok: true, session_id: createdID };
          }
        } else if (envelope.payload.action === 'session_delete') {
          const target = envelope.payload.target_session_id;
          macSessions = macSessions.filter(session => session.id !== target);
          await call(macToken, 'POST', '/v1/session-sync/room-delete', { session_id: target });
          lifecycleResult = { ok: true, session_id: target };
        } else if (envelope.payload.action === 'session_set_workspace') {
          const target = envelope.payload.target_session_id;
          const workspacePath = envelope.payload.workspace_path;
          if (!macSessions.some(session => session.id === target) ||
              !path.isAbsolute(workspacePath || '') ||
              !fs.existsSync(workspacePath)) {
            lifecycleResult = { ok: false, error: 'Workspace 不存在' };
          } else {
            workspaceSwitches.push({ session_id: target, workspace_path: workspacePath });
            lifecycleResult = { ok: true, session_id: target };
          }
        } else lifecycleResult = { ok: false, error: '不支持的操作' };
        const sent = envelope.invoke_epoch ? await resolveAction(envelope,lifecycleResult) :
          await call(macToken, 'POST', '/v1/session-sync/send', {
          to_slot: envelope.from_slot,
          to_login_session_id: envelope.from_login_session_id,
          client_message_id: randomUUID().replaceAll('-', ''),
          session_id: 'session_lifecycle', kind: 'event',
          payload: { type: 'command_result', command_id: envelope.client_message_id,
            result: lifecycleResult }
        });
        if (sent.statusCode !== 200)
          throw new Error(`Fixture lifecycle result failed: ${sent.statusCode}`);
        await call(macToken, 'POST', '/v1/session-sync/presence', {
          device_id: 'localmacfixture', maiim_version: maiimVersion, maiim_actions: maiimVersion, maiim_controls: maiimVersion, name: '测试 Mac', sessions: macSessions
        });
        await call(macToken, 'POST', '/v1/session-sync/ack', { ids: [envelope.id] });
        continue;
      }
      // Check both negotiated and old peers. A mismatched request must
      // never consume the pending command or become a model message.
      if (envelope.kind === 'command' && envelope.payload.action === 'connector_command') {
        const { name, argument, requestId } = envelope.payload;
        if (!envelope.session_id.startsWith('hcx_') || requestId !== envelope.client_message_id ||
            typeof argument !== 'string') throw new Error('Invalid connector command binding');
        connectorCommands.push([name, argument].filter(Boolean).join(' '));
        const receipt = { type: 'command_result', command_id: requestId, request_id: requestId };
        await sendPayload(envelope, 'event', { ...receipt, request_id: 'other',
          result: { ok: true, text: 'wrong-request' } });
        const result = name === 'status' ? { ok: true, text: '### OpenAI Codex\n\n- **Model:** owned-connector-status' }
          : name === 'goal' ? { ok: true, text: 'owned-goal' }
          : name === 'clear' ? { ok: true, text: 'owned-cleared', cleared: true }
          : { ok: false, error: 'Unsupported test command' };
        await sendPayload(envelope, 'event', { ...receipt, result });
      }
      if (envelope.kind === 'session.input' || (envelope.kind === 'command' && envelope.payload.action === 'prompt')) {
        const text = envelope.payload.text;
        if (text === '从 iPhone 请求本机假 Mac')
          await new Promise(resolve => setTimeout(resolve, 2000));
        if (text === '请拒绝此操作') {
          await sendPayload(envelope, 'event', { type: 'command_result',
            command_id: envelope.client_message_id,
            result: { ok: false, error: '所属设备拒绝了操作' } });
          await call(macToken, 'POST', '/v1/session-sync/ack', { ids: [envelope.id] });
          continue;
        }
        const message = nextTextRow('user',text);
        messages.push(message);
        receivedInputs.push({ text, kind:envelope.kind, request_id: envelope.payload.request_id ?? envelope.payload.requestId,
          has_turn_id: Boolean(envelope.payload.turnId), command_id: envelope.client_message_id });
        if (holdInputReceipts) heldInputReceipts.push({ envelope, message });
        else {
          await confirmInput(envelope, message);
          await call(macToken, 'POST', '/v1/session-sync/publish', {
            session_id: sessionID, messages: [message], permissions: macPermissions, questions: []
          });
        }
      }
      if (envelope.kind === 'session.control') {
        const {action,id,turnId,decision,request_id} = envelope.payload;
        const target = action==='stop'?turnId:id;
        const valid = action==='permission'
          ? macPermissions.some(p=>p.id===id) && ['approved','denied'].includes(decision)
          : action==='stop' && macSessions.some(s=>s.busy && s.turnId===turnId);
        if (valid && action==='permission') {
          macPermissionDecisions.push(decision);
          macPermissions=[];
        }
        if (valid && action==='stop') macSessions=macSessions.map(s=>({...s,busy:false,turnId:''}));
        const committed = await call(macToken,'POST','/v1/session-sync/session.commit',{
          from_slot:envelope.from_slot,from_login_session_id:envelope.from_login_session_id,
          session_id:envelope.session_id,session_epoch:envelope.session_epoch,input_id:envelope.id,
          request_id,result:{ok:valid,action,target_id:target}
        });
        controlReceipts.push({action,target,state:committed.body.state});
        await call(macToken,'POST','/v1/session-sync/publish',{
          session_id:sessionID,messages:[],permissions:macPermissions,questions:[],
          busy:macSessions[0].busy,turnId:macSessions[0].turnId
        });
        continue;
      }
      if (envelope.kind === 'command' && envelope.payload.action === 'permission') {
        macPermissionDecisions.push(envelope.payload.decision);
        const valid = macPermissions.some(permission => permission.id === envelope.payload.id) &&
          ['approved', 'approved_for_session', 'denied'].includes(envelope.payload.decision);
        if (valid) macPermissions = [];
        await sendPayload(envelope, 'event', { type: 'command_result',
          command_id: envelope.client_message_id,
          result: valid ? { ok: true } : { ok: false, error: '权限决定无效' } });
        if (valid) await call(macToken, 'POST', '/v1/session-sync/publish', {
          session_id: sessionID, messages: [], permissions: macPermissions, questions: []
        });
      }
      if (envelope.kind !== 'session.input')
        await call(macToken, 'POST', '/v1/session-sync/ack', { ids: [envelope.id] });
    }
  }
}

async function targetPhone(kind, payload) {
  const catalog = await call(macToken, 'GET', '/v1/session-sync/sessions');
  const phone = catalog.body.sessions.find(entry => entry.device_slot === phoneSlot &&
    entry.online && entry.id !== sessionID);
  if (!phone) return { statusCode: 404, body: { error: 'Phone Session unavailable' } };
  phoneSession = phone;
  if (kind === 'session.input') {
    if (!phone.session_epoch) return {statusCode:409,body:{error:'Phone has not enabled MaiIM'}};
    commitAttempts = genericInputAcks = 0;
    inputGeneration = phoneSocketGeneration;
    disconnectCommit = true;
    phoneInput = {to_slot:phone.device_slot, to_login_session_id:phone.login_session_id,
      session_id:phone.id, session_epoch:phone.session_epoch, request_id:randomUUID(), text:payload.text};
    return call(macToken,'POST','/v1/session-sync/session.submit',phoneInput);
  }
  if (kind === 'history') return call(macToken, 'GET',
    `/v1/session-sync/history?owner_slot=${phoneSlot}&session_id=${phone.id}&limit=10`);
  return call(macToken, 'POST', '/v1/session-sync/send', {
    to_slot: phone.device_slot, to_login_session_id: phone.login_session_id,
    client_message_id: randomUUID().replaceAll('-', ''),
    session_id: phone.id, kind, payload
  });
}

async function targetPhoneLifecycle(action, targetSessionID = '') {
  const catalog = await call(macToken, 'GET', '/v1/session-sync/sessions');
  const phone = catalog.body.devices.find(entry => entry.device_slot === phoneSlot &&
    entry.online);
  if (!phone) return { statusCode: 404, body: { error: 'Phone device unavailable' } };
  const commandID = randomUUID().replaceAll('-', '');
  const payload = action === 'session_create'
    ? { action } : { action, target_session_id: targetSessionID };
  const owner=action==='session_create'?phone:catalog.body.sessions.find(s=>
    s.device_slot===phone.device_slot && s.id===targetSessionID);
  const sent = await call(macToken,'POST','/v1/session-sync/session.invoke',{
    to_slot:phone.device_slot,to_login_session_id:phone.login_session_id,request_id:commandID,
    session_id:'session_lifecycle',invoke_epoch:owner?.invoke_epoch,operation:payload
  });
  return { statusCode: sent.statusCode,
    body: { ...sent.body, command_id: commandID } };
}

function phoneLifecycleResults() {
  return syncDb.prepare(`SELECT payload FROM sync_envelopes
    WHERE from_slot='${phoneSlot}' AND to_slot='mac' AND kind='session.result'
      AND session_id='session_lifecycle' ORDER BY id`).all()
    .map(row => JSON.parse(row.payload))
    .map(payload=>({command_id:payload.request_id,result:payload.result}));
}

function decodedPhoneEvents() {
  const rows = syncDb.prepare(`SELECT kind,from_slot,payload FROM sync_envelopes
    WHERE from_slot='${phoneSlot}' AND to_slot='mac' ORDER BY id`).all();
  const transfers = new Map();
  for (const row of rows) {
    if (row.kind !== 'event') continue;
    const payload = JSON.parse(row.payload);
    const id = payload.transfer_id;
    if (!id || !Number.isInteger(payload.chunk_count)) continue;
    const transfer = transfers.get(id) || { kind: row.kind, count: payload.chunk_count,
      chunks: [] };
    transfer.chunks[payload.chunk_index] = payload.data_base64;
    transfers.set(id, transfer);
  }
  return [...transfers.values()].filter(item => item.chunks.filter(Boolean).length === item.count)
    .map(item => {
      try { return { kind: item.kind, body: JSON.parse(Buffer.concat(item.chunks.map(
        chunk => Buffer.from(chunk, 'base64'))).toString('utf8')) }; }
      catch { return null; }
    }).filter(Boolean);
}

async function start() {
  const certificateDirectory = fs.mkdtempSync(path.join(os.tmpdir(), 'maichat-sync-ui-'));
  const certificatePath = path.join(certificateDirectory, 'localhost.pem');
  const keyPath = path.join(certificateDirectory, 'localhost.key');
  execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-sha256', '-nodes',
    '-keyout', keyPath, '-out', certificatePath, '-days', '1',
    '-subj', '/CN=localhost',
    '-addext', 'subjectAltName=DNS:localhost,IP:127.0.0.1,IP:10.0.2.2'],
  { stdio: 'ignore' });
  const certificate = fs.readFileSync(certificatePath);
  const key = fs.readFileSync(keyPath);
  fs.rmSync(certificateDirectory, { recursive: true, force: true });
  const created = await auth.createTestAccount(accountID, password);
  if (created.statusCode !== 201) throw new Error('Could not create local test account');
  const viewerCreated = await auth.createTestAccount(viewerAccountID, password);
  if (viewerCreated.statusCode !== 201) throw new Error('Could not create local viewer account');
  const login = await auth.handle({ method: 'POST', path: '/v1/auth/password/login',
    ip: '127.0.0.1', body: { account_id: accountID, password,
      age_confirmed_14_plus: true, device_slot: 'mac' } });
  if (login.statusCode !== 200) throw new Error('Could not log in fake Mac');
  macToken = login.body.access_token;
  const pair = chatPair ? await require('./fixtures/maiim-device-pair')({
    auth,sync,owner:accountID,peer:viewerAccountID,password,macToken,image:pairImage
  }) : null;
  const server = http.createServer(async (request, response) => {
    if (pairImage && pairImage.serve(request,response)) return;
    if (pair && request.url.startsWith('/test/chat-pair/')) {
      response.setHeader('Content-Type','application/json');
      try {
        if (request.method !== 'POST') throw new Error('POST required');
        return response.end(JSON.stringify(await pair(request.url.slice('/test/chat-pair/'.length))));
      } catch {
        response.writeHead(400);
        return response.end('{}');
      }
    }
    if (request.url === '/test/desktop-owner' && process.env.MAICHAT_OWNED_SYNC_UI) {
      response.writeHead(200);
      response.end('paired');
      return;
    }
    if (request.url==='/test/mac-notification-target') {
      // Two equal titles, with the requested room deliberately second.
      macSessions=[{...macSessions[0],id:'ses_other',updated_at:Date.now()+1000},macSessions[0]];
      await call(macToken,'POST','/v1/session-sync/presence',{
        device_id:'localmacfixture',maiim_version:1,maiim_actions:1,maiim_controls:1,
        name:'测试 Mac',sessions:macSessions});
      const catalog=await call(macToken,'GET','/v1/session-sync/sessions');
      const target=catalog.body.sessions.find(row=>row.id===sessionID && row.device_slot==='mac');
      response.writeHead(target?.notification_route?200:404);
      return response.end(target?.notification_route||'');
    }
    if (request.url==='/test/mac-reply-retry' || request.url==='/test/mac-reconnect-step') {
      // Use a fresh marker to distinguish a real reconnect from a previously
      // stored fixture response. The ordinary viewer never downloads a remote
      // transcript. It stores only committed steps delivered to this viewer.
      const marker=request.url.endsWith('reconnect-step') ? randomUUID() : '';
      const text=marker ? '回环检查 ' + marker : '完成一轮回环测试';
      const row=nextTextRow('assistant',text);
      for (let i=0;i<2;i++) {
        const sent=await call(macToken,'POST','/v1/session-sync/room.live',
          {session_id:sessionID,messages:[row],permissions:[],questions:[]});
        if (sent.statusCode!==200) { response.writeHead(sent.statusCode); return response.end('failed'); }
      }
      response.writeHead(200);
      return response.end(marker || 'ok');
    }
    if (request.url.startsWith('/test/mac-input-control')) {
      const query = new URL(request.url, 'http://localhost').searchParams;
      // Each held batch is a separate scenario, even when two simulator
      // tests share this running fixture.
      if (!holdInputReceipts && query.get('hold') === '1') {
        receivedInputs.length = 0;
        pages = deltas = 0;
      }
      holdInputReceipts = query.get('hold') === '1';
      maiimVersion = Number(query.get('maiim') || 0);
      macSessions = macSessions.map(session => ({ ...session, busy: query.get('busy') === '1', turnId: '' }));
      await call(macToken, 'POST', '/v1/session-sync/presence', {
        device_id: 'localmacfixture', maiim_version: maiimVersion, maiim_actions: maiimVersion, maiim_controls: maiimVersion, name: '测试 Mac', sessions: macSessions });
      if (!holdInputReceipts) {
        for (const { envelope, message } of heldInputReceipts.splice(0)) {
          await confirmInput(envelope, message);
          await call(macToken, 'POST', '/v1/session-sync/publish', {
            session_id: sessionID, messages: [message], permissions: macPermissions, questions: [] });
        }
      }
      response.writeHead(200, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify({ hold: holdInputReceipts, received: receivedInputs.length }));
      return;
    }
    if (request.url === '/test/cert') {
      response.writeHead(200, { 'Content-Type': 'application/x-pem-file' });
      response.end(certificate);
      return;
    }
    if (request.url === '/test/status') {
      const devices = syncDb.prepare('SELECT slot,last_seen FROM sync_devices').all();
      const envelopes = syncDb.prepare(
        'SELECT kind,from_slot,to_slot,acked_at FROM sync_envelopes ORDER BY id').all();
      response.writeHead(200, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify({ ...(pair?{pairPid:process.pid}:{}), slots: devices.map(device => device.slot),
        phoneSocketGeneration, pages, deltas, invocations,
        phonePresenceMs: syncDb.prepare(`SELECT last_seen FROM sync_devices
          WHERE slot='${phoneSlot}'`).get()?.last_seen || 0,
        messages: messages.length, envelopes, phoneSession: phoneSession?.id,
        phoneEvents: decodedPhoneEvents(), modelCalls, modelRequests, receivedInputs,
        macSessions: macSessions.map(session => session.id), workspaceSwitches, connectorWorkspaces, connectorCommands,
        macPermissionDecisions,controlReceipts,
        phoneLifecycleResults: phoneLifecycleResults(),
        phoneSessions: syncDb.prepare(`SELECT session_id FROM sync_sessions
          WHERE slot='${phoneSlot}'`).all().map(row => row.session_id) }));
      return;
    }
    if (request.url === '/test/disconnect-phone-socket') {
      if (!phoneSocket) {
        response.writeHead(404);
        response.end();
        return;
      }
      phoneSocket.destroy();
      response.writeHead(200, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify({ phoneSocketGeneration }));
      return;
    }
    if (request.url === '/test/video-circle/status') {
      const posts = authDb.prepare(`SELECT id,title,status,author_user_id FROM
        video_circle_posts ORDER BY created_at`).all();
      response.writeHead(200, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify({ posts, objects: circleObjects.size }));
      return;
    }
    if (request.url === '/test/video-circle/source') {
      const sample = path.resolve(__dirname,
        '../../MaiChat/ios/MaiChat/MaiChatUITests/Fixtures/video-circle-source.mp4');
      response.writeHead(200, { 'Content-Type': 'video/mp4' });
      response.end(fs.readFileSync(sample));
      return;
    }
    if (request.url.startsWith('/test/video-circle/approve')) {
      const url = new URL(request.url, 'http://localhost');
      const postID = url.searchParams.get('post_id') || '';
      fixtureTime += 16 * 60_000;
      const result = await auth.videoCircleAdmin.review(postID, 'approve', 'fixture-admin');
      response.writeHead(result.statusCode, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify(result.body));
      return;
    }
    if (request.url === '/test/mac-permission') {
      maiimVersion=1;
      controlReceipts.length=macPermissionDecisions.length=0;
      macSessions=macSessions.map(row=>({...row,busy:true,turnId:'control_turn'}));
      await call(macToken,'POST','/v1/session-sync/presence',{
        device_id:'localmacfixture',maiim_version:1,maiim_actions:1,maiim_controls:1,name:'测试 Mac',sessions:macSessions
      });
      macPermissions = [{ id: 'permission_delete_remote_session',
        tool: 'maichat_remote_session_delete',
        input: JSON.stringify({ device_slot: phoneSlot, session_id: 'ses_test_delete' }),
        allowForSession: false, rememberOnApproval: false, fileCount: 0 }];
      const published = await call(macToken, 'POST', '/v1/session-sync/publish', {
        session_id: sessionID, messages: [], permissions: macPermissions, questions: []
      });
      response.writeHead(published.statusCode, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify(published.body));
      return;
    }
    if (request.url.startsWith('/test/phone-lifecycle')) {
      const url = new URL(request.url, 'http://localhost');
      const result = await targetPhoneLifecycle(
        url.searchParams.get('action') || '',
        url.searchParams.get('target') || '');
      response.writeHead(result.statusCode, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify(result.body));
      return;
    }
    if (request.url.startsWith('/test/phone-control?')) {
      // The fake Mac acts on a real pending request of the isolated phone.
      // Only denial and interrupt are allowed in this fixture.
      const params = new URL(request.url,'http://localhost').searchParams;
      const action = params.get('action');
      const request_id = params.get('request');
      if (!['permission','stop'].includes(action) || !request_id) { response.writeHead(400);response.end();return; }
      const prior = phoneControls.get(request_id);
      let result;
      if (prior) {
        const lookup = await call(macToken,'POST','/v1/session-sync/session.query',
          {...prior,request_ids:[request_id]});
        result = lookup.body.receipts?.[0];
      } else {
        const catalog = await call(macToken,'GET','/v1/session-sync/sessions');
        for (const row of catalog.body.sessions) {
          if (row.device_slot!==phoneSlot || !row.online || !row.maiim_controls || !row.busy || !row.turnId) continue;
          // Wait for the new turn to reach the viewer before issuing a control.
          if (params.has('turn') && params.get('turn') !== row.turnId) continue;
          const approval = phoneApprovals.get(row.id)?.find(p=>p.tool==='apply_patch');
          if (!approval) continue;
          const route = {to_slot:row.device_slot,to_login_session_id:row.login_session_id,
            session_id:row.id,session_epoch:row.session_epoch};
          const submit = await call(macToken,'POST','/v1/session-sync/session.control',{
            ...route,request_id,action,...(action==='stop'?{target_id:row.turnId}:{target_id:approval.id,decision:'denied'})
          });
          if (submit.statusCode===200) phoneControls.set(request_id,route);
          result = submit.body;
          break;
        }
      }
      response.writeHead(200,{'Content-Type':'application/json'});
      response.end(JSON.stringify(result || {state:'waiting'}));
      return;
    }
    if (request.url === '/test/phone-maiim') {
      const result = await targetPhone('session.input',{text:'maiim-owner-test'});
      response.writeHead(result.statusCode, {'Content-Type':'application/json'});
      response.end(JSON.stringify(result.body));
      return;
    }
    if (request.url === '/test/phone-receipt' && phoneInput) {
      const {request_id,text,...target} = phoneInput;
      const lookup = await call(macToken,'POST','/v1/session-sync/session.query',
        {...target,request_ids:[request_id]});
      const receipt = lookup.body.receipts?.[0];
      let duplicate = false;
      if (receipt?.state === 'received') {
        const retry = await call(macToken,'POST','/v1/session-sync/session.submit',phoneInput);
        duplicate = retry.body.duplicate === true && retry.body.result?.user_message_id === receipt.result.user_message_id;
      }
      const prompts = [...promptIds].map(message_id=>({message_id}));
      const deliveries = syncDb.prepare(`SELECT COUNT(*) n FROM sync_envelopes WHERE kind='session.input'
        AND to_slot='${phoneSlot}' AND json_extract(payload,'$.request_id')=?`).get(request_id).n;
      response.writeHead(200, {'Content-Type':'application/json'});
      response.end(JSON.stringify({receipt,duplicate,commitAttempts,prompts,deliveries,genericInputAcks,
        reconnected:phoneSocketGeneration > inputGeneration,
        calls:modelRequests.filter(row=>row.latestText.includes(text)).length}));
      return;
    }
    if (request.url === '/test/phone-subscribe' ||
        request.url.startsWith('/test/phone-prompt')) {
      const subscribe = request.url === '/test/phone-subscribe';
      const prompt = new URL(request.url, 'http://localhost').searchParams.get('text') || '你好';
      const result = await targetPhone(subscribe ? 'history' : 'command',
        subscribe ? { limit: 10 } : { action: 'prompt', text: prompt });
      response.writeHead(result.statusCode, { 'Content-Type': 'application/json' });
      response.end(JSON.stringify(result.body));
      return;
    }
    const chunks = [];
    for await (const chunk of request) chunks.push(chunk);
    let body = {};
    try { if (chunks.length) body = JSON.parse(Buffer.concat(chunks).toString('utf8')); }
    catch {
      response.writeHead(400);
      response.end(JSON.stringify({ error: 'Invalid JSON' }));
      return;
    }
    const isSync = request.url.startsWith('/v1/session-sync/');
    const result = isSync ? await sync.handle({ method: request.method,
      path: request.url, body, headers: request.headers }) :
      await auth.handle({ method: request.method, path: request.url,
        body, headers: request.headers, ip: '127.0.0.1' });
    response.writeHead(result.statusCode, { 'Content-Type': 'application/json' });
    response.end(JSON.stringify(result.body));
  });
  await new Promise(resolve => server.listen(port, '127.0.0.1', resolve));
  const modelServer = http.createServer(async (request, response) => {
    const chunks = [];
    for await (const chunk of request) chunks.push(chunk);
    let input = [];
    try {
      const body = JSON.parse(Buffer.concat(chunks).toString('utf8'));
      input = Array.isArray(body.input) ? body.input : [];
    } catch { /* The fake model can still return a fixed answer. */ }
    let latestUser = -1;
    for (let index = 0; index < input.length; index++)
      if (input[index]?.role === 'user') latestUser = index;
    const latestText = latestUser >= 0 ? JSON.stringify(input[latestUser]) : '';
    const toolOutput = input.slice(latestUser + 1).some(item =>
      item?.type === 'function_call_output');
    const toolOutputText = input.slice(latestUser + 1).filter(item =>
      item?.type === 'function_call_output').at(-1)?.output || '';
    const cameraAction = !toolOutput ?
      ['open', 'status', 'close'].find(action => latestText.includes(`camera-${action}`)) : null;
    const remoteCreateTool = !toolOutput &&
      latestText.includes('remote-session-create-tool');
    const remoteDeleteTool = !toolOutput &&
      latestText.includes('remote-session-delete-tool');
    const remoteWorkspaceTool = !toolOutput &&
      latestText.includes('remote-session-workspace-tool');
    // 唯一显式测试 marker 才返回改名工具；仍由真实 Agent/Store 执行，不在 fixture 直接改标题。
    const renameMatch = !toolOutput && latestText.match(/session-rename-tool:([A-Za-z0-9_-]{1,60})/);
    const renameCurrentTitle = renameMatch ? `Pinned ${renameMatch[1]}` : null;
    modelRequests.push({ latestText: latestText.slice(0, 180), toolOutput,
      cameraAction: cameraAction || '', toolOutputText: String(toolOutputText).slice(0, 300),
      renameTitle: renameCurrentTitle || '',
      inputTypes: input.map(item => item?.type || item?.role || '') });
    if (cameraAction) modelCalls.push(cameraAction);
    if (remoteCreateTool) modelCalls.push('remote_session_create');
    if (remoteDeleteTool) modelCalls.push('remote_session_delete');
    if (remoteWorkspaceTool) modelCalls.push('remote_session_set_workspace');
    if (renameCurrentTitle) modelCalls.push('session_rename');
    const marker = cameraAction ||
      ['open', 'status', 'close'].find(action => latestText.includes(`camera-${action}`));
    response.writeHead(200, { 'Content-Type': 'text/event-stream' });
    const events = [{ type: 'response.created' }];
    // apply_patch requests real approval under the simulator's on-request
    // policy. Its destination is the disposable workspace of this test.
    const controlProbe = !toolOutput && latestText.includes('maiim-approval-fixture');
    if (controlProbe || cameraAction || remoteCreateTool || remoteDeleteTool || remoteWorkspaceTool || renameCurrentTitle) {
      const call = controlProbe
        ? {type:'function_call',call_id:'patch_'+randomUUID().replaceAll('-',''),name:'apply_patch',
          arguments:JSON.stringify({patch:'*** Begin Patch\n*** Add File: maiim-fixture.txt\n+fixture\n*** End Patch'})}
        : renameCurrentTitle
        ? { type: 'function_call', call_id: `rename_${randomUUID().replaceAll('-', '')}`,
          name: 'session_rename', arguments: JSON.stringify({ title: renameCurrentTitle }) }
        : cameraAction
        ? { type: 'function_call', call_id: `camera_${randomUUID().replaceAll('-', '')}`,
          name: 'maichat_camera_command', arguments: JSON.stringify({ action: cameraAction }) }
        : remoteDeleteTool
          ? { type: 'function_call', call_id: `remote_${randomUUID().replaceAll('-', '')}`,
            name: 'maichat_remote_session_delete', arguments: JSON.stringify({
              device_slot: 'mac', session_id: sessionID }) }
        : remoteWorkspaceTool
          ? { type: 'function_call', call_id: `remote_${randomUUID().replaceAll('-', '')}`,
            name: 'maichat_remote_session_set_workspace', arguments: JSON.stringify({
              device_slot: 'mac', session_id: sessionID, workspace_path: '/tmp' }) }
          : { type: 'function_call', call_id: `remote_${randomUUID().replaceAll('-', '')}`,
          name: 'maichat_remote_session_create',
          arguments: JSON.stringify({ device_slot: 'mac' }) };
      events.push({ type: 'response.output_item.added', output_index: 0, item: call });
      events.push({ type: 'response.function_call_arguments.done', output_index: 0,
        arguments: call.arguments });
      events.push({ type: 'response.completed', response: {
        status: 'completed', output: [call] } });
    } else {
      const answer = latestText.includes('session-rename-tool:') ? 'SESSION_RENAME_TOOL_DONE' :
        marker ? `CAMERA_${marker.toUpperCase()}_DONE` :
        latestText.includes('remote-session-create-tool')
          ? 'REMOTE_CREATE_TOOL_DONE' :
          latestText.includes('remote-session-delete-tool')
            ? 'REMOTE_DELETE_TOOL_DONE' :
          latestText.includes('remote-session-workspace-tool')
            ? 'REMOTE_WORKSPACE_TOOL_DONE' : '收到';
      events.push({ type: 'response.output_text.delta', output_index: 0,
        content_index: 0, delta: answer });
      events.push({ type: 'response.completed', response: { status: 'completed', output: [
        { type: 'message', content: [{ type: 'output_text', text: answer }] }
      ] } });
    }
    for (const event of events) response.write(`data: ${JSON.stringify(event)}\n\n`);
    response.end();
  });
  await new Promise(resolve => modelServer.listen(modelPort, '127.0.0.1', resolve));
  const socketServer = attachWebSocket(
    https.createServer({ key, cert: certificate }, (_request, response) => {
      response.writeHead(404);
      response.end();
    }), phoneService, createAccountAuthorizer(`http://127.0.0.1:${port}`)
  );
  socketServer.on('upgrade', (request, socket) => {
    if (request.url !== '/v1/session-sync/ws') return;
    phoneSocket = socket;
    phoneSocketGeneration += 1;
    socket.on('close', () => {
      if (phoneSocket === socket) phoneSocket = undefined;
    });
  });
  await new Promise(resolve => socketServer.listen(socketPort, '127.0.0.1', resolve));
  const circleServer = https.createServer({ key, cert: certificate },
    async (request, response) => {
      const url = new URL(request.url, `https://localhost:${circlePort}`);
      const chunks = [];
      for await (const chunk of request) chunks.push(chunk);
      const data = Buffer.concat(chunks);
      const send = (status, body, headers = {}) => {
        response.writeHead(status, { 'Content-Type': 'application/json', ...headers });
        response.end(typeof body === 'string' ? body : JSON.stringify(body));
      };
      if (request.method === 'GET' && url.pathname.startsWith('/object/')) {
        const object = circleObjects.get(decodeURIComponent(url.pathname.slice(8)));
        if (!object) return send(404, { error: 'Not found' });
        response.writeHead(200, { 'Content-Type': 'video/mp4' });
        response.end(object);
        return;
      }
      if (request.method === 'PUT' && url.pathname.startsWith('/video-circle/')) {
        const ticket = url.searchParams.get('fixture_upload') || '';
        const key = circleUploadKeys.get(ticket);
        if (!key || url.pathname.slice(1) !== key || circleObjects.has(key) ||
            request.headers['x-oss-forbid-overwrite'] !== 'true' ||
            request.headers['content-type'] !== 'video/mp4')
          return send(409, { error: 'Invalid or duplicate upload' });
        circleObjects.set(key, data);
        circleUploadKeys.delete(ticket);
        response.writeHead(200);
        response.end();
        return;
      }
      if (request.method === 'POST' && url.pathname === '/sign-upload') {
        const me = await auth.handle({ method: 'GET', path: '/v1/auth/me',
          headers: request.headers, ip: '127.0.0.1' });
        if (me.statusCode !== 200) return send(401, { error: 'Authentication required' });
        let input;
        try { input = JSON.parse(data.toString('utf8')); }
        catch { return send(400, { error: 'Invalid JSON' }); }
        if (input.purpose !== 'video_circle' || input.size_bytes < 1 ||
            input.size_bytes > 200_000_000 || input.filename !== 'video.mp4')
          return send(400, { error: 'Invalid upload' });
        const id = randomUUID();
        const date = new Date(fixtureTime).toISOString().slice(0, 10);
        const objectKey = `video-circle/${me.body.user.id}/${date}/${id}.mp4`;
        circleUploadKeys.set(id, objectKey);
        return send(200, { upload_url:
          `https://localhost:${circlePort}/${objectKey}?fixture_upload=${id}`,
          upload_headers: { 'Content-Type': 'video/mp4',
            'x-oss-forbid-overwrite': 'true' },
          object_key: objectKey, upload_expires_in: 900 });
      }
      let body = {};
      try { if (data.length) body = JSON.parse(data.toString('utf8')); }
      catch { return send(400, { error: 'Invalid JSON' }); }
      const result = await auth.handle({ method: request.method,
        path: url.pathname, query: url.searchParams, body,
        headers: request.headers, ip: '127.0.0.1' });
      send(result.statusCode, result.body, result.headers);
    });
  await new Promise(resolve => circleServer.listen(circlePort, '127.0.0.1', resolve));
  // Optional real Qt/Codex owner in place of the scripted Mac. Only the
  // local, disposable fixture credential crosses this anonymous pipe.
  if (process.env.MAICHAT_OWNED_SYNC_UI) {
    const owner = require('node:child_process').spawn(process.env.MAICHAT_OWNED_SYNC_UI,
      ['originalDynamicCallThroughSharedTools:phone-ui-owner'], { stdio: ['pipe', 'inherit', 'inherit'] });
    owner.stdin.end(JSON.stringify({ token: macToken, ca: certificate.toString('base64') }) + '\n');
    owner.once('error', () => process.exit(1));
    owner.once('exit', code => process.exit(code ?? 1));
    return;
  }
  const present = await call(macToken, 'POST', '/v1/session-sync/presence', {
    device_id: 'localmacfixture', maiim_version: maiimVersion, maiim_actions: maiimVersion, maiim_controls: maiimVersion, name: '测试 Mac',
    sessions: macSessions
  });
  if (present.statusCode !== 200) throw new Error('Could not publish fake Mac Session');
  const seeded = await call(macToken, 'POST', '/v1/session-sync/publish', {
    session_id: sessionID, messages, permissions: [], questions: []
  });
  if (seeded.statusCode !== 200) throw new Error('Could not publish fake Mac history');
  setInterval(() => call(macToken, 'POST', '/v1/session-sync/presence', {
    device_id: 'localmacfixture', maiim_version: maiimVersion, maiim_actions: maiimVersion, maiim_controls: maiimVersion, name: '测试 Mac',
    sessions: macSessions
  }), 15_000);
  fakeMacLoop().catch(error => { process.stderr.write(`${error.message}\n`); process.exitCode = 1; });
  process.stdout.write(`Local Session sync fixture HTTP ${port}, WSS ${socketPort}, video circle TLS ${circlePort}\n`);
}

start().catch(error => { process.stderr.write(`${error.message}\n`); process.exitCode = 1; });
