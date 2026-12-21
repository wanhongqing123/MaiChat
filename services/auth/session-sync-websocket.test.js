'use strict';

const assert = require('node:assert/strict');
const { after, test } = require('node:test');
const { once } = require('node:events');
const { WebSocket } = require('ws');
const { openSessionSyncStore } = require('./session-sync-store');
const { createSessionSyncService } = require('./session-sync-service');
const { createServer } = require('./session-sync-server');

function connected(url, token) {
  const socket = new WebSocket(url, { headers: { Authorization: `Bearer ${token}` } });
  const received = [];
  const waiters = [];
  socket.on('message', bytes => {
    const frame = JSON.parse(bytes.toString());
    const index = waiters.findIndex(waiter => waiter.matches(frame));
    if (index < 0) received.push(frame);
    else waiters.splice(index, 1)[0].resolve(frame);
  });
  function next(matches) {
    const index = received.findIndex(matches);
    if (index >= 0) return Promise.resolve(received.splice(index, 1)[0]);
    return new Promise((resolve, reject) => {
      const waiter = { matches, resolve: frame => { clearTimeout(timer); resolve(frame); } };
      const timer = setTimeout(() => {
        const active = waiters.indexOf(waiter);
        if (active >= 0) waiters.splice(active, 1);
        reject(new Error('Timed out waiting for WebSocket frame'));
      }, 3000);
      waiters.push(waiter);
    });
  }
  function request(id, op, body = {}) {
    socket.send(JSON.stringify({ id, op, body }));
    return next(frame => frame.type === 'response' && frame.id === id);
  }
  return { socket, next, request, received };
}

test('large complete replies use bounded history pages without truncation or disconnect', async () => {
  const db = openSessionSyncStore(':memory:');
  const principals = new Map([
    ['owner', { accountId:'large-history',slot:'windows',loginSessionId:'owner-login' }],
    ['phone', { accountId:'large-history',slot:'android_phone',loginSessionId:'phone-login' }]
  ]);
  const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null;
  const server = createServer(createSessionSyncService({ db,authorize }),authorize);
  server.listen(0,'127.0.0.1'); await once(server,'listening');
  const url = `ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`;
  const owner = connected(url,'owner'), phone = connected(url,'phone');
  let maximumFrame = 0;
  phone.socket.on('message', bytes => { maximumFrame = Math.max(maximumFrame,bytes.length); });
  try {
    await Promise.all([once(owner.socket,'open'),once(phone.socket,'open')]);
    assert.equal((await owner.request('owner-presence','presence',{
      device_id:'owner-install',name:'Owner',sessions:[{ id:'ses_large',title:'Complete reports',updated_at:Date.now() }]
    })).status,200);
    assert.equal((await phone.request('phone-presence','presence',{
      device_id:'phone-install',name:'Phone',sessions:[]
    })).status,200);
    const messages = Array.from({ length:20 },(_,index) => ({
      id:`msg_${String(index).padStart(3,'0')}`,role:'assistant',created:index+1,completed:index+2,active:false,
      parts:[{ id:`part_${index}`,kind:'text',text:`Complete report ${index}: `+'R'.repeat(70*1024) }]
    }));
    for (let index=0;index<messages.length;index++) {
      const body = { session_id:'ses_large',messages:[messages[index]],busy:false,turnId:'' };
      assert.ok(Buffer.byteLength(JSON.stringify(body)) < 95*1024);
      assert.equal((await owner.request(`publish-${index}`,'publish',body)).status,200);
    }
    const tooLarge = await phone.request('large-page','history',{
      owner_slot:'windows',session_id:'ses_large',before:'',limit:20
    });
    assert.equal(tooLarge.status,413,'An oversized response must be explicit, never silently shortened');
    assert.equal(tooLarge.body.errorCode,'HISTORY_RESPONSE_TOO_LARGE');
    assert.equal(phone.socket.readyState,WebSocket.OPEN);
    const received = [], pageSizes = [];
    let before = '';
    for (let index=0;index<3;index++) {
      const page = await phone.request(`bounded-page-${index}`,'history',{
        owner_slot:'windows',session_id:'ses_large',before,limit:8
      });
      assert.equal(page.status,200);
      pageSizes.push(page.body.messages.length);
      received.push(...page.body.messages);
      before = page.body.messages.at(-1).id;
    }
    assert.deepEqual(pageSizes,[8,8,4]);
    assert.deepEqual(received,messages.toReversed());
    assert.ok(maximumFrame <= 1024*1024,'Every response and inbox frame must fit installed shared sockets');
  } finally {
    const active = [owner,phone].filter(client => client.socket.readyState !== WebSocket.CLOSED);
    const closed = active.map(client => once(client.socket,'close'));
    active.forEach(client => client.socket.terminate()); await Promise.all(closed);
    await new Promise(resolve => server.close(resolve));
    await new Promise(resolve => setTimeout(resolve,20)); db.close();
  }
});

test('busy owner receives every new input before acknowledging earlier commands', async () => {
  const db = openSessionSyncStore(':memory:');
  const principals = new Map([
    ['owner', { accountId: 'queue-test', slot: 'mac', loginSessionId: 'owner-login' }],
    ['phone', { accountId: 'queue-test', slot: 'ios_phone', loginSessionId: 'phone-login' }]
  ]);
  const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null;
  const server = createServer(createSessionSyncService({ db, authorize }), authorize);
  server.listen(0, '127.0.0.1'); await once(server, 'listening');
  const url = `ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`;
  const owner = connected(url, 'owner'), phone = connected(url, 'phone');
  try {
    await Promise.all([once(owner.socket, 'open'), once(phone.socket, 'open')]);
    assert.equal((await owner.request('presence-owner', 'presence', {
      device_id: 'owner-device', name: 'Owner',
      sessions: [{ id: 'ses_queue', title: 'Held model', updated_at: Date.now(), busy: true, turnId: '' }]
    })).status, 200);
    assert.equal((await phone.request('presence-phone', 'presence', {
      device_id: 'phone-device', name: 'Phone', sessions: []
    })).status, 200);
    const received = [];
    for (let i = 0; i < 3; ++i) {
      const id = `input-${i}`;
      const sent = await phone.request(`send-${i}`, 'send', {
        to_slot: 'mac', to_login_session_id: 'owner-login', client_message_id: id,
        session_id: 'ses_queue', kind: 'command',
        payload: { action: 'prompt', requestId: `stable-${i}`, text: 'Identical text is a distinct click' }
      });
      assert.equal(sent.status, 200);
      const inbox = await owner.next(frame => frame.type === 'inbox' &&
        frame.messages.some(message => message.client_message_id === id));
      received.push(inbox.messages.find(message => message.client_message_id === id));
    }
    assert.deepEqual(received.map(message => message.payload.requestId), ['stable-0', 'stable-1', 'stable-2']);
    assert.equal(new Set(received.map(message => message.id)).size, 3);
    assert.ok(received.every(message => message.payload.turnId === undefined));
    // No command or model-completion acknowledgement was sent by the owner.
    assert.equal(db.prepare('SELECT COUNT(*) AS count FROM sync_envelopes WHERE acked_at IS NULL').get().count, 3);
  } finally {
    const active = [owner, phone].filter(client => client.socket.readyState !== WebSocket.CLOSED);
    const closed = active.map(client => once(client.socket, 'close'));
    active.forEach(client => client.socket.terminate()); await Promise.all(closed);
    await new Promise(resolve => server.close(resolve));
    await new Promise(resolve => setTimeout(resolve, 20)); db.close();
  }
});

test('WebSocket pushes same-account catalog and mailbox without HTTP polling', async () => {
  const db = openSessionSyncStore(':memory:');
  const principals = new Map([
    ['mac-token', { accountId: 'alice', slot: 'mac', loginSessionId: 'mac-login' }],
    ['phone-token', { accountId: 'alice', slot: 'ios_phone', loginSessionId: 'phone-login' }],
    ['other-token', { accountId: 'bob', slot: 'ios_phone', loginSessionId: 'other-login' }]
  ]);
  const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null;
  const service = createSessionSyncService({ db, authorize });
  const server = createServer(service, authorize);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const url = `ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`;
  const mac = connected(url, 'mac-token');
  const phone = connected(url, 'phone-token');
  const other = connected(url, 'other-token');
  let renewed;
  try {
    await Promise.all([once(mac.socket, 'open'), once(phone.socket, 'open'),
      once(other.socket, 'open')]);
    assert.equal((await phone.request('not-present', 'catalog')).status, 409);
    const macPresence = await mac.request('mac-presence', 'presence', {
      device_id: 'mac-install', name: 'Work Mac',
      sessions: [{ id: 'ses_mac', title: 'Build', updated_at: Date.now() }]
    });
    assert.equal(macPresence.status, 200);
    assert.equal((await phone.request('phone-presence', 'presence', {
      device_id: 'phone-install', name: 'iPhone', sessions: []
    })).status, 200);
    assert.equal((await other.request('other-presence', 'presence', {
      device_id: 'other-install', name: 'Other', sessions: []
    })).status, 200);
    const catalog = await phone.next(frame => frame.type === 'catalog' &&
      frame.sessions.some(session => session.id === 'ses_mac'));
    assert.equal(catalog.sessions[0].online, true);
    assert.equal((await mac.request('mac-update', 'presence', {
      device_id: 'mac-install', name: 'Work Mac',
      sessions: [{ id: 'ses_mac', title: 'Build', updated_at: Date.now() },
        { id: 'ses_new', title: 'New Session', updated_at: Date.now() }]
    })).status, 200);
    const pushed = await phone.next(frame => frame.type === 'catalog' &&
      frame.sessions.some(session => session.id === 'ses_new'));
    assert.equal(pushed.sessions.length, 2);
    const isolated = await other.request('other-catalog', 'catalog');
    assert.deepEqual(isolated.body.sessions, []);

    const body = { to_slot: 'mac', to_login_session_id: 'mac-login',
      client_message_id: 'request-one', session_id: 'ses_mac',
      kind: 'command', payload: { action: 'prompt', text: '你好' } };
    const first = await phone.request('send-one', 'send', body);
    assert.equal(first.status, 200);
    const delivered = await mac.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'request-one'));
    assert.equal(delivered.messages.length, 1);
    const duplicate = await phone.request('send-two', 'send', body);
    assert.equal(duplicate.status, 200);
    assert.equal(duplicate.body.duplicate, true);
    assert.equal(duplicate.body.id, first.body.id);
    assert.equal((await mac.request('ack-one', 'ack', {
      ids: [delivered.messages[0].id]
    })).status, 200);

    const retryBody = { ...body, client_message_id: 'request-reconnect' };
    assert.equal((await phone.request('send-reconnect', 'send', retryBody)).status, 200);
    await mac.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'request-reconnect'));

    const roomMessages = Array.from({ length: 12 }, (_, index) => ({
      id: `msg_batch_${index}`, role: 'assistant',
      parts: [{ kind: 'text', text: `reply ${index}` }]
    }));
    assert.equal((await mac.request('publish-batch', 'publish', {
      session_id: 'ses_mac', messages: roomMessages,
      permissions: [], questions: []
    })).status, 200);
    const firstBatch = await phone.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.kind === 'event'));
    assert.equal(firstBatch.messages.length, 8);
    assert.equal((await phone.request('phone-presence-repeat', 'presence', {
      device_id: 'phone-install', name: 'iPhone', sessions: []
    })).status, 200);
    assert.equal((await phone.request('phone-barrier', 'catalog')).status, 200);
    assert.equal(phone.received.some(frame => frame.type === 'inbox' &&
      frame.messages.some(message => firstBatch.messages.some(
        firstMessage => firstMessage.id === message.id))), false);
    assert.equal((await phone.request('ack-batch', 'ack', {
      ids: firstBatch.messages.map(message => message.id)
    })).status, 200);
    const secondBatch = await phone.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.kind === 'event'));
    assert.equal(secondBatch.messages.length, 4);

    mac.socket.close();
    await once(mac.socket, 'close');
    const offline = await phone.next(frame => frame.type === 'catalog' &&
      frame.sessions.some(session => session.id === 'ses_mac' && !session.online));
    assert.equal(offline.sessions[0].online, false);
    renewed = connected(url, 'mac-token');
    await once(renewed.socket, 'open');
    assert.equal((await renewed.request('mac-return', 'presence', {
      device_id: 'mac-install', name: 'Work Mac',
      sessions: [{ id: 'ses_mac', title: 'Build', updated_at: Date.now() }]
    })).status, 200);
    // A delivered command is not replayed after reconnect; the owner may already have run it.
  } finally {
    const connected = [mac, phone, other, renewed].filter(Boolean)
      .filter(client => client.socket.readyState !== WebSocket.CLOSED);
    const closed = connected.map(client => once(client.socket, 'close'));
    for (const client of connected) client.socket.terminate();
    await Promise.all(closed);
    await new Promise(resolve => server.close(resolve));
    await new Promise(resolve => setTimeout(resolve, 20));
    db.close();
  }
});

test('WebSocket routes create, switch and delete for the owning device', async () => {
  const db = openSessionSyncStore(':memory:');
  const principals = new Map([
    ['mac-token', { accountId: 'alice', slot: 'mac', loginSessionId: 'mac-login' }],
    ['phone-token', { accountId: 'alice', slot: 'ios_phone', loginSessionId: 'phone-login' }],
    ['other-token', { accountId: 'bob', slot: 'ios_phone', loginSessionId: 'other-login' }]
  ]);
  const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null;
  const server = createServer(createSessionSyncService({ db, authorize }), authorize);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const url = `ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`;
  const mac = connected(url, 'mac-token');
  const phone = connected(url, 'phone-token');
  const other = connected(url, 'other-token');
  try {
    await Promise.all([once(mac.socket, 'open'), once(phone.socket, 'open'),
      once(other.socket, 'open')]);
    assert.equal((await mac.request('mac-empty', 'presence', {
      device_id: 'mac-install', name: 'Work Mac', sessions: []
    })).status, 200);
    assert.equal((await phone.request('phone-empty', 'presence', {
      device_id: 'phone-install', name: 'iPhone', sessions: []
    })).status, 200);
    assert.equal((await other.request('other-empty', 'presence', {
      device_id: 'other-install', name: 'Other', sessions: []
    })).status, 200);
    const emptyCatalog = await phone.next(frame => frame.type === 'catalog' &&
      frame.devices?.some(device => device.device_slot === 'mac'));
    assert.deepEqual(emptyCatalog.sessions, []);
    assert.equal(emptyCatalog.devices.find(device => device.device_slot === 'mac').online,
      true);
    assert.equal((await other.request('other-catalog', 'catalog')).body.devices
      .some(device => device.device_slot === 'mac'), false);

    const create = { to_slot: 'mac', to_login_session_id: 'mac-login',
      client_message_id: 'create-first', session_id: 'session_lifecycle',
      kind: 'command', payload: { action: 'session_create' } };
    assert.equal((await other.request('other-create', 'send', create)).status, 409);
    assert.equal((await phone.request('phone-create', 'send', create)).status, 200);
    const requested = await mac.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'create-first'));
    assert.equal(requested.messages[0].payload.action, 'session_create');
    assert.equal((await mac.request('created-presence', 'presence', {
      device_id: 'mac-install', name: 'Work Mac',
      sessions: [{ id: 'ses_created', title: 'New Session', updated_at: Date.now() }]
    })).status, 200);
    const createdCatalog = await phone.next(frame => frame.type === 'catalog' &&
      frame.sessions.some(session => session.id === 'ses_created'));
    assert.equal(createdCatalog.sessions[0].device_slot, 'mac');
    assert.equal((await mac.request('create-result', 'send', {
      to_slot: 'ios_phone', to_login_session_id: 'phone-login',
      client_message_id: 'created-event', session_id: 'session_lifecycle',
      kind: 'event', payload: { type: 'command_result', command_id: 'create-first',
        result: { ok: true, session_id: 'ses_created' } }
    })).status, 200);
    const created = await phone.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'created-event'));
    assert.equal(created.messages[0].payload.command_id, 'create-first');

    const switchCommand = { ...create, client_message_id: 'switch-workspace',
      payload: { action: 'session_set_workspace',
        target_session_id: 'ses_created', workspace_path: '/tmp/project' } };
    assert.equal((await phone.request('switch-relative', 'send', {
      ...switchCommand, client_message_id: 'switch-invalid',
      payload: { ...switchCommand.payload, workspace_path: 'relative/project' }
    })).status, 400);
    assert.equal((await other.request('other-switch', 'send', switchCommand)).status,
      409);
    assert.equal((await phone.request('switch-send', 'send', switchCommand)).status, 200);
    const switching = await mac.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'switch-workspace'));
    assert.deepEqual(switching.messages[0].payload, switchCommand.payload);
    assert.equal((await mac.request('switch-result', 'send', {
      to_slot: 'ios_phone', to_login_session_id: 'phone-login',
      client_message_id: 'switched-event', session_id: 'session_lifecycle',
      kind: 'event', payload: { type: 'command_result', command_id: 'switch-workspace',
        result: { ok: true, session_id: 'ses_created' } }
    })).status, 200);
    const switched = await phone.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'switched-event'));
    assert.equal(switched.messages[0].payload.command_id, 'switch-workspace');

    assert.equal((await phone.request('phone-delete', 'send', {
      ...create, client_message_id: 'delete-created',
      payload: { action: 'session_delete', target_session_id: 'ses_created' }
    })).status, 200);
    const deleting = await mac.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'delete-created'));
    assert.equal(deleting.messages[0].payload.target_session_id, 'ses_created');
    assert.equal((await mac.request('deleted-presence', 'presence', {
      device_id: 'mac-install', name: 'Work Mac', sessions: []
    })).status, 200);
    const deletedCatalog = await phone.next(frame => frame.type === 'catalog' &&
      frame.sessions.length === 0 && frame.devices?.some(device =>
        device.device_slot === 'mac'));
    assert.equal(deletedCatalog.devices.find(device => device.device_slot === 'mac')
      .online, true);
    assert.equal((await mac.request('delete-result', 'send', {
      to_slot: 'ios_phone', to_login_session_id: 'phone-login',
      client_message_id: 'deleted-event', session_id: 'session_lifecycle',
      kind: 'event', payload: { type: 'command_result', command_id: 'delete-created',
        result: { ok: true, session_id: 'ses_created' } }
    })).status, 200);
    const deleted = await phone.next(frame => frame.type === 'inbox' &&
      frame.messages.some(message => message.client_message_id === 'deleted-event'));
    assert.equal(deleted.messages[0].payload.command_id, 'delete-created');
  } finally {
    const clients = [mac, phone, other].filter(client =>
      client.socket.readyState !== WebSocket.CLOSED);
    const closed = clients.map(client => once(client.socket, 'close'));
    for (const client of clients) client.socket.terminate();
    await Promise.all(closed);
    await new Promise(resolve => server.close(resolve));
    await new Promise(resolve => setTimeout(resolve, 20));
    db.close();
  }
});

test('WebSocket upgrade requires an authenticated account', async () => {
  const db = openSessionSyncStore(':memory:');
  const authorize = async () => null;
  const server = createServer(createSessionSyncService({ db, authorize }), authorize);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const socket = new WebSocket(`ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`);
    socket.on('error', () => {});
    const [, response] = await once(socket, 'unexpected-response');
    assert.equal(response.statusCode, 401);
    response.resume();
    socket.terminate();
  } finally {
    await new Promise(resolve => server.close(resolve));
    db.close();
  }
});

test('WebSocket refreshes its bearer without dropping the device connection', async () => {
  const db = openSessionSyncStore(':memory:');
  const original = 'a'.repeat(43);
  const renewed = 'b'.repeat(43);
  const anotherAccount = 'c'.repeat(43);
  const principal = { accountId: 'alice', slot: 'ios_phone',
    loginSessionId: 'phone-login' };
  const principals = new Map([[original, principal], [renewed, principal],
    [anotherAccount, { ...principal, accountId: 'bob' }]]);
  const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null;
  const service = createSessionSyncService({ db, authorize });
  // Requests already queued behind an invalid reauth must never be
  // dispatched with the previous account, regardless of their lane.
  const forwarded = [];
  const originalHandle = service.handle;
  service.handle = request => {
    if (request.method === 'POST' && !request.path.endsWith('/presence'))
      forwarded.push(request.path);
    return originalHandle(request);
  };
  let resolveDisconnected;
  const disconnected = new Promise(resolve => { resolveDisconnected = resolve; });
  const markDisconnected = service.markDisconnected;
  service.markDisconnected = disconnectedPrincipal => {
    const result = markDisconnected(disconnectedPrincipal);
    if (disconnectedPrincipal.accountId === principal.accountId &&
        disconnectedPrincipal.loginSessionId === principal.loginSessionId)
      resolveDisconnected();
    return result;
  };
  const server = createServer(service, authorize);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const client = connected(`ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`, original);
  try {
    await once(client.socket, 'open');
    assert.equal((await client.request('presence', 'presence', {
      device_id: 'phone-install', name: 'iPhone', sessions: []
    })).status, 200);
    principals.delete(original);
    assert.equal((await client.request('refresh', 'reauth', {
      access_token: renewed
    })).status, 200);
    assert.equal((await client.request('catalog', 'catalog')).status, 200);
    assert.equal(client.socket.readyState, WebSocket.OPEN);
    const closed = once(client.socket, 'close');
    client.socket.send(JSON.stringify({ id: 'wrong-account', op: 'reauth',
      body: { access_token: anotherAccount } }));
    for (const op of ['send', 'ack', 'publish'])
      client.socket.send(JSON.stringify({id: 'blocked-' + op, op, body: {}}));
    assert.equal((await closed)[0], 1008);
    assert.deepEqual(forwarded, []);
  } finally {
    if (client.socket.readyState !== WebSocket.CLOSED) {
      const closed = once(client.socket, 'close');
      client.socket.terminate();
      await closed;
    }
    await new Promise(resolve => server.close(resolve));
    // HTTP close does not drain upgraded sockets. Wait for the actual server
    // disconnect callback before closing its database; a client close alone
    // can precede this callback on Node 22/Linux.
    let disconnectDeadline;
    try {
      await Promise.race([disconnected, new Promise((_, reject) => {
        disconnectDeadline = setTimeout(() => reject(new Error('Server disconnect did not finish')), 3000);
      })]);
    } finally {
      clearTimeout(disconnectDeadline);
      db.close();
    }
  }
});

test('accepted friends can immediately exchange session inputs, removing and re-adding invalidates tickets', async () => {
  const { openStore } = require('./store');
  const { createFriendService } = require('./friends');
  const accounts = openStore(':memory:');
  const db = openSessionSyncStore(':memory:');
  let time = Date.now();
  const now = () => time;
  const friends = createFriendService({db:accounts, now});
  const users = ['alice','bob','eve'];
  for (const user of users)
    accounts.prepare('INSERT INTO users(id,account_id,im_user_id,created_at,updated_at) VALUES(?,?,?,?,?)')
      .run(user, user+'Account',user+'IM',now(),now());
  const add = () => accounts.prepare('INSERT INTO friendships VALUES(?,?,?)').run('alice','bob',now());
  add();
  const who = h => h.authorization.slice(7);
  const authorize = async h => ({accountId:who(h)+'Account',slot:'mac',loginSessionId:who(h)+'Login'});
  const friendAccess = async (h,body) => {
    const user = who(h);
    const res = friends.handle('POST','/v1/friends/session-access',body,{user_id:user,account_id:user+'Account'});
    return res.statusCode === 200 ? res.body : null;
  };
  const service = createSessionSyncService({db, authorize, friendAccess, now});
  const server = createServer(service,authorize);
  server.listen(0,'127.0.0.1'); await once(server,'listening');
  const url = `ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`;
  const clients = users.map(u => connected(url,u));
  const [a,b,e] = clients;
  let n=0;
  const op = (c,action,extra={}) => c.request(String(++n),'friend-session',
    {action,peer_im_id:c===a?'bobIM':'aliceIM',...extra});
  try {
    await Promise.all(clients.map(c => once(c.socket,'open')));
    const sessions = ['first','second'].map((id,i)=>({id,title:'Conversation '+i,updated_at:now()-i}));
    for (const c of clients) {
      const presence = await c.request('start','presence',{device_id:'desktop',name:'Desk',
        sessions:c===a?sessions:[{id:'other',title:'Other conversation',updated_at:now()}],friend_transport:'websocket',friend_controls:'codex'});
      assert.equal(presence.body.friend_sessions,true);
    }
    const posted = await a.request('write','publish',{session_id:'first',messages:[
      {id:'msg1',role:'assistant',parts:[{kind:'text',text:'display'},{kind:'tool',input:'private'}]},
      {id:'msg2',role:'system',parts:[{kind:'text',text:'private'}]}],busy:true,turnId:'running',permissions:[{id:'private'},
        {id:'permission',tool:'Shell',input:'git status',secret:'private'}],
        questions:[{id:'q',question:'Proceed?',sessionId:'private'}]});
    assert.equal(posted.status,200);
    assert.equal((await op(e,'catalog')).status,404);
    const reverse = (await op(a,'catalog')).body.sessions[0];
    assert.equal(reverse.title,'Other conversation');
    assert.equal((await op(a,'grant')).status,400);
    assert.equal((await op(a,'revoke')).status,400);
    assert.deepEqual((await b.request('own','catalog')).body.sessions.map(s=>s.id),['other']);
    const catalog = (await op(b,'catalog')).body;
    assert.equal(catalog.sessions.length,2);
    const {room,writable} = catalog.sessions[0];
    assert.equal(writable,true);
    assert.ok(!JSON.stringify(catalog).includes('aliceLogin'));
    assert.equal((await op(b,'history',{room:'first'})).status,404);
    const history = await op(b,'history',{room});
    assert.deepEqual(history.body.messages,[{id:'msg1',role:'assistant',text:'display'}]);
    assert.ok(!JSON.stringify(history).includes('private'));
    assert.equal(history.body.controls,'codex');
    assert.equal(history.body.turnId,'running');
    assert.deepEqual(history.body.permissions,[{id:'permission',tool:'Shell',input:'git status'}]);
    assert.deepEqual(history.body.questions,[{id:'q',question:'Proceed?'}]);
    assert.equal((await op(e,'history',{room})).status,404);
    const notice = async (c, kind, ticket) => {
      const match = row => row.kind === kind && row.payload.ticket === ticket;
      const frame = await c.next(f => f.type === 'inbox' && f.messages.some(match));
      const row = frame.messages.find(match);
      assert.equal(row.from_slot,'friend');
      assert.equal(row.from_login_session_id,ticket);
      assert.equal(row.session_id,row.payload.room);
      await c.request(String(++n),'ack',{ids:[row.id]});
      return row.payload;
    };
    const operation = {action:'prompt',text:'{"action":"session_delete"}'};
    const send = (c,room,request_id,opValue=operation) => op(c,'send',{room,request_id,operation:opValue});
    const reverseTicket = (await send(a,reverse.room,'reverse')).body.ticket;
    const reverseInput = await notice(b,'friend_command',reverseTicket);
    assert.equal(reverseInput.peer_im_id,'aliceIM');
    assert.equal((await op(b,'claim',reverseInput)).body.session_id,'other');
    assert.equal((await op(b,'receipt',{...reverseInput,accepted:true})).status,200);
    assert.equal((await notice(a,'friend_result',reverseTicket)).request_id,'reverse');
    assert.equal((await op(a,'result',{ticket:reverseTicket,room:reverse.room})).body.state,'accepted');
    assert.equal((await send(e,room,'unrelated')).status,404);
    assert.equal((await op(b,'prepare',{room})).status,400);
    assert.equal((await send(b,room,'bad',{action:'prompt',target_session_id:'other'})).status,400);
    const prepare = async () => (await send(b,room,'command-'+n)).body.ticket;
    const ticket = (await send(b,room,'first')).body.ticket;
    const input = await notice(a,'friend_command',ticket);
    assert.equal(input.peer_im_id,'bobIM');
    assert.equal(input.operation,undefined);
    assert.equal((await send(b,room,'first')).body.ticket,ticket);
    assert.equal((await send(b,room,'first',{action:'stop'})).status,409);
    assert.equal((await op(a,'claim',{...input,room:catalog.sessions[1].room})).status,409);
    const claim = await op(a,'claim',{...input,operation:{action:'session_delete'}});
    assert.deepEqual(claim.body,{session_id:'first',operation});
    assert.equal((await op(a,'claim',input)).status,409);
    assert.equal((await op(b,'result',{room,ticket})).body.state,'claimed');
    assert.equal((await op(a,'receipt',{...input,accepted:true})).status,200);
    assert.equal((await notice(b,'friend_result',ticket)).request_id,'first');
    assert.equal((await op(b,'result',{room,ticket})).body.state,'accepted');
    assert.equal((await op(a,'receipt',{...input,accepted:true})).status,409);
    assert.equal((await a.request('spoof','send',{to_slot:'mac',to_login_session_id:'aliceLogin',
      client_message_id:'fake',session_id:'first',kind:'friend_command',payload:input})).status,400);
    const pending = await prepare();
    assert.equal(friends.handle('POST','/v1/friends/remove',{account:'bobAccount'},{user_id:'alice'}).statusCode,200);
    assert.equal((await op(a,'claim',{...input,ticket:pending})).status,404);
    assert.equal((await op(b,'catalog')).status,404);
    assert.equal((await op(b,'history',{room})).status,404);
    add();
    assert.equal((await op(a,'claim',{...input,ticket:pending})).status,404);
    const newRoom = (await op(b,'catalog')).body.sessions[0].room;
    assert.notEqual(newRoom,room);
    const fresh = (await send(b,newRoom,'fresh')).body.ticket;
    time+=61000;
    assert.equal((await op(a,'claim',{room:newRoom,ticket:fresh})).status,409);
    assert.equal(friends.handle('POST','/v1/friends/remove',{account:'bobAccount'},{user_id:'alice'}).statusCode,200);
    add();
    assert.equal((await op(b,'catalog')).body.sessions.length,2);
    // A torn or out-of-order snapshot must leave the prior directory intact.
    const rows = Array.from({length:245},(_,i)=>({id:'room'+i,title:'Thread '+i,updated_at:now()}));
    const page = {name:'Desktop',device_id:'desktop',page:0,rows:rows.slice(0,100),final:false};
    a.socket.send(JSON.stringify({id:'torn',op:'presence',body:page}));
    assert.equal((await a.request('torn','presence',{...page,page:105,final:true})).status,400);
    assert.equal((await op(b,'catalog')).body.sessions.length,2);
    a.socket.send(JSON.stringify({id:'whole',op:'presence',body:page}));
    assert.equal((await a.request('whole','presence',{...page,page:100,rows:rows.slice(100),final:true})).status,200);
    assert.equal((await op(b,'catalog')).body.sessions.length,rows.length);
  } finally {
    await Promise.all(clients.map(c => {const closed=once(c.socket,'close');c.socket.terminate();return closed;}));
    await new Promise(resolve => server.close(resolve));
    await new Promise(resolve => setTimeout(resolve,20));
    db.close(); accounts.close();
  }
});

for (const delayed of ['history', 'ack', 'publish']) {
  test('live commands stay ordered while ' + delayed + ' is blocked', async () => {
    const db = openSessionSyncStore(':memory:');
    const authorize = async headers => {
      const slot = headers.authorization.slice(7);
      return { accountId: 'fixture', slot, loginSessionId: slot + '-login' };
    };
    const service = createSessionSyncService({ db, authorize });
    const handle = service.handle;
    let resume, entered;
    const gate = new Promise(resolve => { resume = resolve; });
    const reading = new Promise(resolve => { entered = resolve; });
    service.handle = async request => {
      if (request.path.split('?')[0] === '/v1/session-sync/' + delayed) {
        entered();
        await gate;
      }
      return handle(request);
    };
    const server = createServer(service, authorize);
    server.listen(0, '127.0.0.1'); await once(server, 'listening');
    const url = 'ws://127.0.0.1:' + server.address().port + '/v1/session-sync/ws';
    const mac = connected(url, 'mac'), pc = connected(url, 'windows');
    try {
      await Promise.all([once(mac.socket, 'open'), once(pc.socket, 'open')]);
      await pc.request('p1', 'presence', { device_id: 'pc', name: 'PC',
        sessions: [{ id: 'room', title: 'Project', updated_at: Date.now() }] });
      await mac.request('p2', 'presence', { device_id: 'mac', name: 'Mac',
        sessions: [{ id: 'own', title: 'Other project', updated_at: Date.now() }] });
      const pending = mac.request('slow', delayed, {
        history: { owner_slot: 'windows', session_id: 'room', limit: 8 },
        ack: { ids: [999999] },
        publish: { session_id: 'own', messages: [] }
      }[delayed]);
      await reading;
      const sends = ['first', 'second'].map(id => mac.request(id, 'send', {
        to_slot: 'windows', to_login_session_id: 'windows-login', session_id: 'room',
        client_message_id: id, kind: 'command', payload: { action: 'prompt', requestId: id, text: id }
      }));
      const delivered = [];
      // The timer only unblocks a broken implementation. Assert causal order
      // instead of depending on a particular machine's millisecond timing.
      let timedOut = false;
      const release = setTimeout(() => { timedOut = true; resume(); }, 1200);
      while (delivered.length < 2) {
        const frame = await pc.next(packet => packet.type === 'inbox');
        delivered.push(...frame.messages.map(message => message.client_message_id));
      }
      clearTimeout(release);
      resume();
      for (const result of await Promise.all(sends)) assert.equal(result.status, 200);
      assert.equal((await pending).status, 200);
      assert.equal(timedOut, false, 'the command waited for ' + delayed);
      assert.deepEqual(delivered, ['first', 'second']);
    } finally {
      resume();
      mac.socket.terminate(); pc.socket.terminate();
      await new Promise(resolve => server.close(resolve));
      await new Promise(resolve => setTimeout(resolve, 20));
      db.close();
    }
  });
}

test('MaiIM live input commits while viewer is disconnected and can be queried after ACK', async t => {
  const db = openSessionSyncStore(':memory:');
  const principals = {
    host: {accountId:'test',slot:'mac',loginSessionId:'mac-login'},
    viewer: {accountId:'test',slot:'ios_phone',loginSessionId:'ios-login'}
  };
  const authorize = async headers => principals[headers.authorization?.slice(7)];
  const service = createSessionSyncService({db,authorize});
  const departures = new Map();
  const server = createServer({...service, markDisconnected(principal) {
    service.markDisconnected(principal);
    departures.get(principal.slot)?.();
  }},authorize);
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  const url = `ws://127.0.0.1:${server.address().port}/v1/session-sync/ws`;
  const clients = [];
  t.after(async () => {
    // Let the server finish its close handlers (which update presence)
    // before closing the store.
    await Promise.all(clients.map(async ({socket,departed}) => {
      if (socket.readyState === WebSocket.CLOSED) return departed;
      const closed = once(socket,'close');
      socket.close();
      await Promise.all([closed,departed]);
    }));
    await new Promise(resolve => server.close(resolve));
    db.close();
  });
  async function join(token, sessions) {
    const client = connected(url, token);
    await once(client.socket,'open');
    client.departed = new Promise(resolve => departures.set(principals[token].slot,resolve));
    clients.push(client);
    assert.equal((await client.request('p','presence',{
      device_id:token,name:token,sessions,maiim_version:1
    })).status,200);
    return client;
  }
  const host = await join('host',[{id:'room',title:'Test',updated_at:1}]);
  const viewer = await join('viewer',[]);
  const [room] = (await viewer.request('dir','catalog')).body.sessions;
  const target = {to_slot:'mac',to_login_session_id:'mac-login',session_id:room.id,session_epoch:room.session_epoch};
  const input = {...target,request_id:'r',text:'test'};
  assert.equal((await viewer.request('s','session.submit',input)).body.state,'accepted');
  const [item] = (await host.next(frame=>frame.type==='inbox')).messages;
  assert.equal(item.kind,'session.input');
  assert.equal(item.payload.request_id,'r');
  viewer.socket.close();
  await Promise.all([once(viewer.socket,'close'),viewer.departed]);
  const committed = await host.request('c','session.commit',{
    input_id:item.id,from_slot:item.from_slot,from_login_session_id:item.from_login_session_id,
    session_id:item.session_id,session_epoch:item.session_epoch,request_id:item.payload.request_id,
    result:{ok:true,user_message_id:'msg1',error:'not forwarded'}
  });
  assert.equal(committed.body.state,'received');
  const back = await join('viewer',[]);
  const [notice] = (await back.next(frame=>frame.type==='inbox')).messages;
  assert.equal(notice.kind,'session.receipt');
  assert.deepEqual(notice.payload.result,{ok:true,user_message_id:'msg1'});
  await back.request('ack','ack',{ids:[notice.id]});
  const lookup = await back.request('q','session.query',{...target,request_ids:['r']});
  assert.deepEqual(lookup.body.receipts[0].result,notice.payload.result);
  assert.equal((await back.request('s2','session.submit',input)).body.duplicate,true);
  assert.equal(db.prepare("SELECT COUNT(*) FROM sync_envelopes WHERE kind='session.input'").pluck().get(),1);
});

test('desktop signaling stays online, device addressed, friend checked and outside the durable mailbox', async () => {
  const db = openSessionSyncStore(':memory:');
  const identities = {
    mac: {accountId:'a', imUserId:'im_a', slot:'mac', loginSessionId:'mac-one'},
    phone: {accountId:'a', imUserId:'im_a', slot:'ios_phone', loginSessionId:'phone-one'},
    friend: {accountId:'b', imUserId:'im_b', slot:'windows', loginSessionId:'win-one'}
  };
  const authorize = async h => identities[h.authorization.slice(7)];
  let friends = true;
  const friendAccess = async () => friends ? {account:'a',actor:'im_a',peer:'b'} : null;
  const server = createServer(createSessionSyncService({ db, authorize }), authorize, { friendAccess });
  server.listen(0,'127.0.0.1'); await once(server,'listening');
  const url = 'ws://127.0.0.1:' + server.address().port + '/v1/session-sync/ws';
  const clients = Object.keys(identities).map(name => connected(url, name));
  const [mac, phone, friend] = clients;
  const device = i => 'device_desktop_test_' + i;
  const signal = {v:2, type:'invite', sessionId:'s1', sourceDeviceId:device(1), targetDeviceId:device(0)};
  const request = (id, peer, changes) => phone.request(id, 'desktop.signal', {peer,signal:{...signal,...changes}});
  try {
    await Promise.all(clients.map(c => once(c.socket, 'open')));
    for (const [i, c] of clients.entries()) {
      const presence = await c.request('init', 'presence', {device_id:device(i), name:'desktop',
        sessions:[], remote_desktop:1});
      assert.equal(presence.body.remote_desktop, 1);
    }
    assert.equal((await request('spoof', 'im_a', {sourceDeviceId:device(2)})).status,400);
    assert.equal((await request('unknown', 'im_a', {targetDeviceId:device(9)})).status,409);
    assert.equal((await request('invite', 'im_a')).status,200);
    assert.deepEqual(await mac.next(m => m.type === 'desktop.signal'),
      {type:'desktop.signal', from:'im_a', signal});
    assert.equal((await request('discover','im_b',{type:'discover',targetDeviceId:''})).status,200);
    assert.equal((await friend.next(m=>m.type==='desktop.signal')).from,'im_a');
    friends=false;
    assert.equal((await request('revoked','im_b',{targetDeviceId:device(2)})).status,403);
    // The standalone My Computer entry works without any friend relationship.
    assert.equal((await request('own','im_a',{type:'discover',targetDeviceId:''})).status,200);
    assert.equal((await mac.next(m=>m.type==='desktop.signal')).signal.type,'discover');
    const answer = {v:2, type:'device', sessionId:'s1', sourceDeviceId:device(0),
      targetDeviceId:device(1), available:true, canShareScreen:true, platform:'macOS'};
    assert.equal((await mac.request('reply','desktop.signal',{peer:'im_a',signal:answer})).status,200);
    assert.deepEqual((await phone.next(m=>m.type==='desktop.signal')).signal,answer);
    identities.mac = null;
    assert.equal((await request('expired','im_a')).status,409);
    assert.ok(clients.every(c=>!c.received.some(m=>m.type==='inbox' || m.type==='desktop.signal')));
  } finally {
    for (const c of clients) c.socket.terminate();
    await new Promise(resolve=>server.close(resolve)); await server.drainSessions(); db.close();
  }
});

test('desktop discover and device reply work with the confirmed friend list alone', async () => {
  const { openStore } = require('./store');
  const { createFriendService } = require('./friends');
  const { createFriendAccess } = require('./session-sync-server');
  const accounts = openStore(':memory:');
  const friends = createFriendService({db:accounts, now:Date.now});
  const db = openSessionSyncStore(':memory:');
  const users = ['phone','desktop'];
  for (const user of users)
    accounts.prepare('INSERT INTO users(id,account_id,im_user_id,created_at,updated_at) VALUES(?,?,?,?,?)')
      .run(user, user+'Account', user+'IM', Date.now(), Date.now());
  accounts.prepare('INSERT INTO friendships VALUES(?,?,?)').run('desktop','phone',Date.now());
  const who = h => h.authorization.slice(7);
  const authorize = async h => ({accountId:who(h)+'Account', imUserId:who(h)+'IM',
    slot:who(h)==='phone'?'ios_phone':'mac', loginSessionId:who(h)+'Login'});
  let unavailable = false;
  const friendAccess = createFriendAccess('http://127.0.0.1:9100',async (url,options) => {
    // Older account services expose the canonical friend list but no session-access POST.
    if (unavailable) return new Response('{}',{status:503});
    if (!url.endsWith('/v1/friends') || (options.method || 'GET') !== 'GET')
      return new Response('{}',{status:404});
    const user = options.headers.Authorization.slice(7);
    const res = friends.handle('GET','/v1/friends',{}, {user_id:user,account_id:user+'Account'});
    return Response.json(res.body,{status:res.statusCode});
  });
  const server = createServer(createSessionSyncService({ db, authorize }), authorize, { friendAccess });
  server.listen(0,'127.0.0.1'); await once(server,'listening');
  const clients = users.map(name => connected('ws://127.0.0.1:'+server.address().port+'/v1/session-sync/ws', name));
  const [phone, mac] = clients;
  const src = 'phone_installation_1', dst = 'mac_installation_2';
  const discover = {v:2,type:'discover',sessionId:'lookup',sourceDeviceId:src};
  const query = id => phone.request(id,'desktop.signal',{peer:'desktopIM',signal:discover});
  try {
    await Promise.all(clients.map(c => once(c.socket, 'open')));
    for (const [i, c] of clients.entries()) {
      const res = await c.request('init','presence',{device_id:[src,dst][i],name:'fixture',sessions:[],remote_desktop:1});
      assert.equal(res.body.remote_desktop,1);
    }
    assert.equal((await query('first')).status,200);
    assert.equal((await mac.next(m=>m.type==='desktop.signal')).from,'phoneIM');
    const device = {v:2,type:'device',sessionId:'lookup',sourceDeviceId:dst,targetDeviceId:src,
      available:true,canShareScreen:true,platform:'mac'};
    assert.equal((await mac.request('answer','desktop.signal',{peer:'phoneIM',signal:device})).status,200);
    assert.deepEqual((await phone.next(m=>m.type==='desktop.signal')).signal,device);
    unavailable = true;
    assert.equal((await query('unavailable')).status,503);
    unavailable = false;
    accounts.prepare('DELETE FROM friendships').run();
    assert.equal((await query('removed')).status,403);
    assert.ok(!mac.received.some(m=>m.type==='desktop.signal'));
  } finally {
    for (const c of clients) c.socket.terminate();
    await new Promise(resolve=>server.close(resolve)); await server.drainSessions(); db.close();
    accounts.close();
  }
});
