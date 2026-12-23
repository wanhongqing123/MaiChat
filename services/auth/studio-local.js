// Isolated loopback fixture. Never read deployment settings or forward to Tencent.
'use strict';
const { randomBytes } = require('node:crypto');
const { openStore } = require('./store');
const { createServer } = require('./server');
const { createAuthService } = require('./service');

function localStudio() {
  const db = openStore(':memory:');
  const key = () => randomBytes(32).toString('hex');
  let code;
  const service = createAuthService({ db, secret: key(), imSecret: key(), sdkAppId: 1,
    sms: { async send(_, value) { code = value; } },
    studio: { mock: true, provision: async () => true, friend: async () => {} } });
  let phone;
  async function login() {
    const post = (path, body) => service.handle({ method: 'POST', ip: '127.0.0.1',
      path: '/v1/auth/sms/' + path, headers: {}, body: { phone: '13900000001',
        age_confirmed_14_plus: true, ...body } });
    const challenge = await post('challenge', {});
    const result = await post('verify', { challenge_id: challenge.body.challenge_id,
      code, device_slot: 'ios_phone' });
    code = undefined;
    if (result.statusCode !== 200) throw new Error('Local phone unavailable');
    return { statusCode: 200, body: { access_token: result.body.access_token,
      user: result.body.user, mock: true } };
  }
  const server = createServer({ handle(req) {
    if (req.headers.origin || !/^(127\.0\.0\.1|localhost):\d+$/.test(req.headers.host || ''))
      return { statusCode: 403, body: {} };
    if (['/__test/phone', '/v1/test/studio-phone'].includes(req.path) && req.method === 'POST') return phone ??= login();
    if (!req.path.startsWith('/v1/auth/studio/')) return { statusCode: 404, body: {} };
    return service.handle({ ...req, ip: '127.0.0.1' });
  } });
  server.on('close', () => db.close());
  return server;
}
if (require.main === module) {
  const port = Number(process.argv[2] || 19111);
  localStudio().listen(port, '127.0.0.1', () => console.log('Studio mock listening on 127.0.0.1:' + port));
}
module.exports = { localStudio };
