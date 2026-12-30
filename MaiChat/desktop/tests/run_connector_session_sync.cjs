#!/usr/bin/env node
// Serve only ephemeral logins on loopback. Exercise the production socket,
// coordinator, room store and connector without a user profile or paid model.
const { spawn, execFileSync } = require('node:child_process')
const { once } = require('node:events')
const { randomUUID } = require('node:crypto')
const fs = require('node:fs')
const os = require('node:os')
const path = require('node:path')
const https = require('node:https')
const { attachWebSocket } = require('../../../services/auth/session-sync-server')
const { openSessionSyncStore } = require('../../../services/auth/session-sync-store')
const { createSessionSyncService } = require('../../../services/auth/session-sync-service')

async function run(imageOnly, mixed = false, voice = false) {
  const sameAccountOnly = process.argv[3] === '--same-account'
  if (process.argv.length !== (sameAccountOnly ? 4 : 3)) throw new Error('Expected bin directory [--same-account]')
  const bin = path.resolve(process.argv[2])
  const win = process.platform === 'win32'
  const executable = name => path.join(bin, name + (win ? '.exe' : ''))
  const owner = randomUUID()
  const phone = randomUUID()
  const visitor = randomUUID()
  const principals = new Map([
    [owner, { accountId: 'owned', slot: win ? 'windows' : 'mac', loginSessionId: 'desktop-login' }],
    [visitor, { accountId: 'visitor', slot: 'windows', loginSessionId: 'visitor-login' }],
    [phone, { accountId: 'owned', slot: 'ios_phone', loginSessionId: 'phone-login' }]
  ])
  const authorize = async headers => principals.get(headers.authorization?.slice(7)) || null
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'maichat-connector-wss-'))
  let server
  let db
  try {
    const certificate = path.join(temp, 'server.pem')
    const key = execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes',
      '-days', '1', '-subj', '/CN=localhost', '-addext', 'subjectAltName=IP:127.0.0.1',
      '-keyout', '-', '-out', certificate], { stdio: ['ignore', 'pipe', 'ignore'] })
    const cert = fs.readFileSync(certificate)
    db = openSessionSyncStore(':memory:')
    // Simulate an already uploaded phone PNG. Only the host may redeem the
    // reference and the signed read must not carry the account credential.
    const attachment = randomUUID()
    // One second of synthetic silence, AAC mono 16 kHz in the iOS M4A container.
    const audio = Buffer.from("AAAAHGZ0eXBNNEEgAAACAE00QSBpc29taXNvMgAAAAhmcmVlAAAAXW1kYXTeAgBMYXZjNjIuMjguMTAwAAIwQA4BGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHAAADP21vb3YAAABsbXZoZAAAAAAAAAAAAAAAAAAAA+gAAAPoAAEAAAEAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAIAAAJpdHJhawAAAFx0a2hkAAAAAwAAAAAAAAAAAAAAAQAAAAAAAAPoAAAAAAAAAAAAAAABAQAAAAABAAAAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAAJGVkdHMAAAAcZWxzdAAAAAAAAAABAAAD6AAABAAAAQAAAAAB4W1kaWEAAAAgbWRoZAAAAAAAAAAAAAAAAAAAPoAAAEKAVcQAAAAAAC1oZGxyAAAAAAAAAABzb3VuAAAAAAAAAAAAAAAAU291bmRIYW5kbGVyAAAAAYxtaW5mAAAAEHNtaGQAAAAAAAAAAAAAACRkaW5mAAAAHGRyZWYAAAAAAAAAAQAAAAx1cmwgAAAAAQAAAVBzdGJsAAAAanN0c2QAAAAAAAAAAQAAAFptcDRhAAAAAAAAAAEAAAAAAAAAAAABABAAAAAAPoAAAAAAADZlc2RzAAAAAAOAgIAlAAEABICAgBdAFQAAAAAAfQAAAAJ/BYCAgAUUCFblAAaAgIABAgAAACBzdHRzAAAAAAAAAAIAAAAQAAAEAAAAAAEAAAKAAAAAHHN0c2MAAAAAAAAAAQAAAAEAAAARAAAAAQAAAFhzdHN6AAAAAAAAAAAAAAARAAAAFQAAAAQAAAAEAAAABAAAAAQAAAAEAAAABAAAAAQAAAAEAAAABAAAAAQAAAAEAAAABAAAAAQAAAAEAAAABAAAAAQAAAAUc3RjbwAAAAAAAAABAAAALAAAABpzZ3BkAQAAAHJvbGwAAAACAAAAAf//AAAAHHNiZ3AAAAAAcm9sbAAAAAEAAAARAAAAAQAAAGJ1ZHRhAAAAWm1ldGEAAAAAAAAAIWhkbHIAAAAAAAAAAG1kaXJhcHBsAAAAAAAAAAAAAAAALWlsc3QAAAAlqXRvbwAAAB1kYXRhAAAAAQAAAABMYXZmNjIuMTIuMTAw", "base64")
    const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=', 'base64')
    const media = voice ? audio : png
    const mime = voice ? 'audio/mp4' : 'image/png'
    const doc = randomUUID()
    const file = Buffer.from('owned-document')
    let reads = 0
    server = https.createServer({ key, cert }, (req, res) => {
      const document = req.url === '/v1/session-attachments/' + doc + '/play-link'
      if ((document || req.url === '/v1/session-attachments/' + attachment + '/play-link') &&
          req.headers.authorization === 'Bearer ' + owner) {
        const room = db.prepare("SELECT slot,session_id FROM sync_sessions WHERE login_session_id='desktop-login'").get()
        if (room) {
          res.writeHead(200, { 'Content-Type': 'application/json' })
          if (document) return res.end(JSON.stringify({ attachment_id: doc, room_key: room.slot + ':' + room.session_id,
            name: 'notes.md', content_type: 'application/octet-stream', media_type: 'file', size_bytes: file.length,
            read_expires_in: 60, read_url: 'https://127.0.0.1:' + server.address().port + '/file?signature=test' }))
          return res.end(JSON.stringify({ attachment_id: attachment, room_key: room.slot + ':' + room.session_id,
            name: voice ? 'AA012345-codex-voice-12345678-0000-4000-8000-0123456789AB.m4a' : 'phone.png', content_type: mime, media_type: voice ? 'audio' : 'image', size_bytes: media.length,
            read_expires_in: 60, read_url: 'https://127.0.0.1:' + server.address().port + '/image?signature=test' }))
        }
      } else if (req.url === '/file?signature=test' && !req.headers.authorization) {
        ++reads
        res.writeHead(200, { 'Content-Type': 'application/octet-stream', 'Content-Length': file.length })
        return res.end(file)
      } else if (req.url === '/image?signature=test' && !req.headers.authorization) {
        ++reads
        res.writeHead(200, { 'Content-Type': mime, 'Content-Length': media.length })
        return res.end(media)
      }
      res.writeHead(404).end()
    })
    // Isolated friend authority. The auth service has its own friendship tests.
    const friendship = randomUUID()
    const friendAccess = async (headers, body) => {
      const principal = await authorize(headers)
      if (principal.accountId === 'visitor' && body.peer_im_id === 'owner-im')
        return {account:'visitor',actor:'visitor-im',peer:'owned',friendship}
      if (principal.accountId === 'owned' && body.peer_im_id === 'visitor-im')
        return {account:'owned',actor:'owner-im',peer:'visitor',friendship}
      return null
    }
    const service = createSessionSyncService({ db, authorize, friendAccess })
    const observe = service.observe
    let references = 0
    service.observe = (principal, forward) => observe(principal, event => {
      for (const ref of event.body?.inputRefs ?? []) {
        const row = event.body.messages[ref.index]
        if (row.parts.some(p => p.text || p.attachment_id)) throw new Error('Sender received redundant input')
        references++
      }
      forward(event)
    })
    attachWebSocket(server, service, authorize)
    server.listen(0, '127.0.0.1')
    await once(server, 'listening')
    const url = 'wss://127.0.0.1:' + server.address().port + '/v1/session-sync/ws'
    const env = {
      PATH: process.env.PATH, HOME: temp, CFFIXED_USER_HOME: temp, USERPROFILE: temp, CODEX_HOME: temp,
      TMPDIR: temp, TMP: temp, TEMP: temp, NO_PROXY: 'localhost,127.0.0.1',
      QT_QPA_PLATFORM: 'offscreen', MAICHAT_CONNECTOR_WSS_TEST: '1', MAICHAT_EXPECT_IMAGE: '1',
      MAICHAT_CONNECTOR_TEST_FIXTURE: executable('host_codex_connector_test')
    }
    // Only the isolated text-and-image case captures a reopened viewer.
    if (!win && process.platform === 'darwin' && process.env.MAICHAT_REOPEN_CAPTURE && !voice && !imageOnly && !mixed) {
      env.MAICHAT_REOPEN_CAPTURE = path.resolve(process.env.MAICHAT_REOPEN_CAPTURE)
      env.QT_QPA_PLATFORM = 'cocoa'
    }
    if (voice) env.MAICHAT_EXPECT_VOICE = audio.toString('base64')
    if (mixed) env.MAICHAT_EXPECT_DOCUMENT = '1'
    if (imageOnly) env.MAICHAT_EXPECT_IMAGE_ONLY = '1'
    if (win) Object.assign(env, {
      SystemRoot: process.env.SystemRoot, WINDIR: process.env.WINDIR, APPDATA: temp, LOCALAPPDATA: temp
    })
    const child = spawn(executable('desktop_codex_host_tools_test'),
      ['originalDynamicCallThroughSharedTools:sync-connector-wss'],
      { cwd: temp, env, stdio: ['pipe', 'inherit', 'inherit'], windowsHide: true, timeout: 90000 })
    const done = once(child, 'close')
    child.stdin.end(JSON.stringify({ url, owner, phone, visitor, sameAccountOnly, attachment, imageOnly, voice, doc: mixed ? doc : null, ca: cert.toString('base64') }) + '\n')
    const [code] = await done
    if (code !== 0) throw new Error('Connector WSS test failed')
    if (sameAccountOnly && !references) throw new Error('Expected compact sender confirmation')
    if (reads !== (mixed ? 3 : 2)) throw new Error('Expected downloads for the account switch and valid prompt only')
  } finally {
    if (server) server.close()
    if (db) db.close()
    fs.rmSync(temp, { recursive: true, force: true, maxRetries: 8, retryDelay: 200 })
  }
}

run(true, false, true).then(() => run(false)).then(() => run(true)).then(() => run(false, true)).catch(error => { console.error(error.message); process.exitCode = 1 })
