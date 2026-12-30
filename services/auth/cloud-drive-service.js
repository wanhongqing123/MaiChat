'use strict';

// Account-bound metadata and resumable OSS multipart control. Media bytes never enter this service.
const { randomUUID } = require('node:crypto');

// OSS has at most 10,000 parts of 5 GiB. Use the same deterministic
// geometry on resume so all existing 8 MiB checkpoints stay valid.
const OSS_OBJECT_BYTES = 10_000 * 5 * 1024 ** 3;
const partSize = bytes => Math.max(PART_BYTES, Math.ceil(bytes / (10_000 * 1024 ** 2)) * 1024 ** 2);
// Storage limits are separate from OSS processing and the existing Session policy.
const SESSION_VIDEO_BYTES = 2_000_000_000;
const SESSION_IMAGE_BYTES = 20_000_000;
const THUMBNAIL_BYTES = 2_000_000;
const DEFAULT_QUOTA_BYTES = 10_000_000_000;
const PART_BYTES = 8 * 1024 * 1024;
const UPLOAD_TTL_MS = 7 * 24 * 60 * 60_000;
const SESSION_FILE_TTL_MS = 7 * 86400000;
const TEMP_IMAGE_TTL_MS = 24 * 60 * 60_000;
const COMPLETION_HOLD_MS = 24 * 60 * 60_000;
const CLEANUP_RETRY_MS = 60 * 60_000;
const PAGE_SIZE = 50;
const MAX_FOLDERS = 1000;

function result(statusCode, body) { return { statusCode, body }; }

function validID(value) {
  return typeof value === 'string' &&
    /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(value);
}

function validUploadID(value) {
  return typeof value === 'string' && /^[A-Za-z0-9_+\/=-]{1,512}$/.test(value);
}

function validFolderName(value) {
  return typeof value === 'string' && value === value.trim() &&
    value.length > 0 && Buffer.byteLength(value,'utf8') <= 240 &&
    Buffer.byteLength(value.normalize('NFC'),'utf8') <= 240 &&
    value !== '.' && value !== '..' && !/[. ]$/u.test(value) &&
    !/[\u0000-\u001f\u007f-\u009f\ud800-\udfff\u2028\u2029<>:"|?*/\\]/u.test(value) &&
    !/^(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)/i.test(value);
}

function folderID(value) {
  return value === '' ? null : validID(value) ? value : false;
}

function mediaType(name, mode = 'drive') {
  if (typeof name !== 'string' || name !== name.trim() ||
      Buffer.byteLength(name,'utf8') > 240 || [...name].length < 1 ||
      /[\u0000-\u001f\u007f-\u009f\u2028\u2029/\\]/u.test(name)) return null;
  if (mode === 'session' && (/[<>:"|?*]/u.test(name) || /[. ]$/u.test(name) ||
      /^(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)/i.test(name))) return null;
  // Keep M4V as its own original format. Session attachments have a separate contract.
  if (mode === 'drive' && /\.m4v$/i.test(name))
    return { contentType:'video/x-m4v', extension:'.m4v',kind:'video' };
  if (/\.mp4$/i.test(name)) return { contentType:'video/mp4', extension:'.mp4',kind:'video' };
  if (/\.mov$/i.test(name)) return { contentType:'video/quicktime', extension:'.mov',kind:'video' };
  if (/\.jpe?g$/i.test(name))
    return { contentType:'image/jpeg',extension:/\.jpeg$/i.test(name) ? '.jpeg' : '.jpg',kind:'image' };
  if (/\.png$/i.test(name)) return { contentType:'image/png',extension:'.png',kind:'image' };
  if (/\.webp$/i.test(name)) return { contentType:'image/webp',extension:'.webp',kind:'image' };
  if (/\.heic$/i.test(name)) return { contentType:'image/heic',extension:'.heic',kind:'image' };
  if (mode === 'session') {
    if (/\.gif$/i.test(name))
      return { contentType:'image/gif',extension:'.gif',kind:'image' };
    const audio = { mp3:'audio/mpeg', m4a:'audio/mp4', aac:'audio/aac',
      wav:'audio/wav', flac:'audio/flac', ogg:'audio/ogg' };
    const suffix = name.match(/\.([a-zA-Z0-9]{1,12})$/);
    if (suffix) {
      const extension = '.' + suffix[1].toLowerCase();
      return { contentType:audio[suffix[1].toLowerCase()] ||
        'application/octet-stream',extension,
        kind:audio[suffix[1].toLowerCase()] ? 'audio' : 'file' };
    }
  }
  return null;
}

function encodeCursor(row) {
  return Buffer.from(JSON.stringify([row.created_at,row.id])).toString('base64url');
}

function decodeCursor(value) {
  if (!value) return null;
  if (typeof value !== 'string' || value.length > 160) return false;
  try {
    const pair = JSON.parse(Buffer.from(value,'base64url').toString('utf8'));
    return Array.isArray(pair) && pair.length === 2 &&
      Number.isSafeInteger(pair[0]) && pair[0] > 0 && validID(pair[1])
      ? pair : false;
  } catch { return false; }
}

function validMD5(value) {
  return typeof value === 'string' && /^[A-Za-z0-9+/]{22}==$/.test(value) &&
    Buffer.from(value,'base64').length === 16 &&
    Buffer.from(value,'base64').toString('base64') === value;
}

function createCloudDriveService({ db, now = Date.now, startUpload, signPart,
  listParts, listUploads, completeUpload, abortUpload, verifyObject, signRead,
  signThumbnail, deleteObject, authorizeAttachment,
  newID = randomUUID, maxVideoBytes,
  maxImageBytes,
  quotaBytes = DEFAULT_QUOTA_BYTES, allowedAccountIds = null,
  mode = 'drive' }) {
  const videoCeiling = mode === 'session' ? SESSION_VIDEO_BYTES : OSS_OBJECT_BYTES;
  const imageCeiling = mode === 'session' ? SESSION_IMAGE_BYTES : OSS_OBJECT_BYTES;
  maxVideoBytes ??= videoCeiling;
  maxImageBytes ??= imageCeiling;
  if (!db || !Number.isSafeInteger(maxVideoBytes) || maxVideoBytes < PART_BYTES ||
      maxVideoBytes > videoCeiling ||
      !Number.isSafeInteger(maxImageBytes) || maxImageBytes < 1 ||
      maxImageBytes > imageCeiling ||
      !Number.isSafeInteger(quotaBytes) || quotaBytes < 1 ||
      (allowedAccountIds !== null && !(allowedAccountIds instanceof Set)) ||
      !['drive','session'].includes(mode))
    throw new Error('Invalid cloud drive configuration');

  const table = mode === 'session' ? 'session_attachments' : 'cloud_drive_videos';
  const root = mode === 'session' ? '/v1/session-attachments' :
    '/v1/cloud-drive/videos';
  // The table name comes only from the two constants above, never from a request.
  const prepare = sql => db.prepare(sql.replaceAll('cloud_drive_videos',table));
  const roomKey = body => {
    const slot = body?.owner_slot;
    const login = body?.owner_login_session_id;
    const session = body?.session_id;
    if (!['ios_phone','android_phone','tablet','mac','windows'].includes(slot) ||
        !/^[A-Za-z0-9_-]{1,128}$/.test(login || '') ||
        !/^[A-Za-z0-9_-]{1,128}$/.test(session || '')) return null;
    // Session history survives a new login on the same owner slot.
    return `${slot}:${session}`;
  };

  const storageReady = (...callbacks) => callbacks.every(callback =>
    typeof callback === 'function');
  const expiresISO = value => new Date(value).toISOString();
  const partsTotal = row => Math.ceil(row.size_bytes/partSize(row.size_bytes));
  const partBytes = (row,partNumber) => Math.min(partSize(row.size_bytes),
    row.size_bytes-(partNumber-1)*partSize(row.size_bytes));
  const own = (id,userId) => prepare(`SELECT * FROM cloud_drive_videos
    WHERE id=? AND owner_user_id=?`).get(id,userId);
  // The JPEG is an associated physical resource, never another visible item.
  const thumbnailResource = row => mode === 'drive' && row?.thumbnail_object_key ? {
    ...row,object_key:row.thumbnail_object_key,upload_id:row.thumbnail_upload_id,
    size_bytes:row.thumbnail_size_bytes,content_type:'image/jpeg',
    status:row.thumbnail_status,name:row.thumbnail_object_key.split('/').at(-1)
  } : null;
  const physicalResources = row => [row,thumbnailResource(row)].filter(Boolean);
  const thumbnailFields = mode === 'drive'
    ? ',thumbnail_object_key,thumbnail_upload_id,thumbnail_size_bytes,thumbnail_status' : '';
  const completionMayBeInFlight = `status='completing' OR (status='uploading' AND
    (upload_id IS NULL${mode === 'drive' ? ` OR (thumbnail_object_key IS NOT NULL AND
      (thumbnail_upload_id IS NULL OR thumbnail_status='completing'))` : ''}))`;
  const temporary = row => mode === 'session' && row?.retention === 'temporary';
  const expired = row => temporary(row) && row.object_expires_at <= now();
  // Completed chat files expire from their original completion, including
  // pre-upgrade rows. Do not extend the shorter image publication lifetime.
  const readDeadline = row => mode !== 'session' ? undefined : temporary(row)
    ? row.object_expires_at : (row.ready_at ?? row.created_at) + SESSION_FILE_TTL_MS;
  const readSeconds = deadline => deadline === undefined ? 60 :
    Math.min(60,Math.floor((deadline-now())/1000));
  const attachmentExpired = () => result(410,{ error:'Attachment expired',error_code:'attachment_expired' });
  const signingExpired = row => temporary(row) && Math.floor((row.object_expires_at-now())/1000) < 1;
  const imageExpired = () => result(410,{ error:'Image expired',error_code:'image_expired' });
  const imageBinding = row => ({ owner_slot:row.owner_slot,
    owner_login_session_id:row.owner_login_session_id,session_id:row.session_id,
    message_id:row.message_id,part_id:row.part_id });
  const renewalTable = 'session_image_publication_generations';
  const publicationIdentity = (body,principal) => [principal.user_id,body.owner_slot,
    body.owner_login_session_id,body.session_id,body.message_id,body.part_id];
  const publicationWhere = `owner_user_id=? AND owner_slot=? AND owner_login_session_id=?
    AND session_id=? AND message_id=? AND part_id=?`;
  const logicalPublicationWhere = `owner_user_id=? AND owner_slot=? AND session_id=? AND message_id=? AND part_id=?`;
  const logicalPublicationIdentity = (body,principal) => [principal.user_id,body.owner_slot,
    body.session_id,body.message_id,body.part_id];
  const imageGeneration = row => db.prepare(`SELECT generation FROM ${renewalTable}
    WHERE attachment_id=?`).get(row.id)?.generation || 0;
  const temporaryMetadata = row => temporary(row) ? {
    retention:'temporary',expires_at:row.object_expires_at,...imageBinding(row),
    ...(imageGeneration(row) > 0 ? {generation:imageGeneration(row)} : {}) } : {};
  async function authorizeImage(operation,row,headers) {
    if (typeof authorizeAttachment !== 'function')
      return result(503,{ error:'Session ownership verification is unavailable' });
    try {
      const accepted = await authorizeAttachment({ operation,...imageBinding(row),
        ...(operation === 'read' ? { attachment_id:row.id,
          expires_at:row.object_expires_at } : {}) },headers);
      if (operation !== 'create')
        return accepted === true ? null : result(404,{ error:'Session image not found' });
      // Boolean callbacks and old loopback replies retain generation zero. Client
      // JSON never supplies this value, and malformed grants never become zero.
      const generation = accepted === true ? 0 : accepted?.ok === true
        ? accepted.generation === undefined ? 0 : accepted.generation : null;
      return Number.isSafeInteger(generation) && generation >= 0 ? {generation} :
        result(404,{ error:'Session image not found' });
    } catch { return result(503,{ error:'Session ownership verification is unavailable' }); }
  }
  function initialReceipt(row) {
    return { video_id:row.id,upload_id:row.upload_id,
      attachment_id:row.id,room_key:row.room_key,media_type:'image',
      ...temporaryMetadata(row),part_size:partSize(row.size_bytes),parts_total:partsTotal(row),
      upload_expires_at:expiresISO(row.upload_expires_at),quota:quota(row.owner_user_id) };
  }
  function imageReceiptResult(receipt,body,principal) {
    if (!receipt) return null;
    if (receipt.generation > 0 && receipt.owner_login_session_id !== body.owner_login_session_id ||
        receipt.name !== body.name || receipt.size_bytes !== body.size_bytes ||
        receipt.content_type !== body.content_type)
      return result(409,{ error:'Image publication identity was reused' });
    if (receipt.expires_at <= now()) return imageExpired();
    const row = own(receipt.attachment_id,principal.user_id);
    if (!row || row.status === 'deleted')
      return result(409,{ error:'Image publication is no longer available' });
    // Keep the original Multipart receipt even when already ready: the shared
    // uploader resolves ListParts-ready -> Complete without sending bytes.
    if (row.status === 'ready') return result(201,initialReceipt(row));
    return row.upload_id ? result(201,initialReceipt(row)) :
      result(409,{ error:'Image publication is starting' });
  }
  function previousImage(body,principal,generation) {
    const receipt = generation === 0 ? db.prepare(`SELECT * FROM session_image_publications
      WHERE ${publicationWhere}`).get(...publicationIdentity(body,principal)) :
      db.prepare(`SELECT * FROM ${renewalTable} WHERE ${logicalPublicationWhere} AND generation=?`)
        .get(...logicalPublicationIdentity(body,principal),generation);
    return imageReceiptResult(receipt,body,principal);
  }
  function latestImage(body,principal) {
    const renewed = db.prepare(`SELECT * FROM ${renewalTable} WHERE ${publicationWhere}
      ORDER BY generation DESC LIMIT 1`).get(...publicationIdentity(body,principal));
    return renewed ? imageReceiptResult(renewed,body,principal) : previousImage(body,principal,0);
  }
  async function authorizeImageUpload(row,principal,headers) {
    if (!temporary(row)) return null;
    if (principal.device_slot !== row.owner_slot || principal.id !== row.owner_login_session_id)
      return result(403,{error:'Only the image owner can publish it'});
    const grant = await authorizeImage('create',row,headers);
    if (grant.statusCode) return grant;
    return grant.generation === imageGeneration(row) ? null :
      result(409,{error:'Image publication generation changed'});
  }

  function quota(owner) {
    const physicalBytes = mode === 'drive' ? 'size_bytes+COALESCE(thumbnail_size_bytes,0)' : 'size_bytes';
    const usage = prepare(`SELECT
      COALESCE(SUM(CASE WHEN status='ready' THEN ${physicalBytes} ELSE 0 END),0) AS used_bytes,
      COALESCE(SUM(CASE WHEN status IN ('uploading','completing') OR cleanup_pending=1
        THEN ${physicalBytes} ELSE 0 END),0) AS reserved_bytes
      FROM cloud_drive_videos WHERE owner_user_id=?`).get(owner);
    return { ...usage, limit_bytes:quotaBytes };
  }

  function publicReady(row) {
    return { video_id:row.id,status:'ready',name:row.name,
      size_bytes:row.size_bytes,content_type:row.content_type,
      media_type:row.content_type.startsWith('image/') ? 'image' :
        row.content_type.startsWith('audio/') ? 'audio' :
        row.content_type.startsWith('video/') ? 'video' : 'file',
      ...(mode === 'session' ? { attachment_id:row.id,room_key:row.room_key } : {}),
      ...(mode === 'drive' ? { folder_id:row.folder_id ?? null } : {}),
      created_at:row.created_at,...temporaryMetadata(row) };
  }

  const ownFolder = (id,principal) => db.prepare(`SELECT * FROM cloud_drive_folders
    WHERE id=? AND owner_user_id=?`).get(id,principal.user_id);
  const publicFolder = row => ({ id:row.id,name:row.name,parent_id:row.parent_id,
    created_at:row.created_at,updated_at:row.updated_at });
  const folderExists = (id,principal) => id === null || Boolean(ownFolder(id,principal));
  const siblingExists = (name,parentId,principal,except = null) =>
    Boolean(db.prepare(`SELECT 1 FROM cloud_drive_folders
      WHERE owner_user_id=? AND parent_id IS ? AND name=? AND (? IS NULL OR id<>?)`)
      .get(principal.user_id,parentId,name,except,except));

  function listFolders(principal) {
    const rows = db.prepare(`SELECT * FROM cloud_drive_folders
      WHERE owner_user_id=? ORDER BY created_at,id`).all(principal.user_id);
    return result(200,{ folders:rows.map(publicFolder) });
  }

  function createFolder(body,principal) {
    const parent = Object.hasOwn(body,'parent_id') ? folderID(body.parent_id) : null;
    if (!validFolderName(body.name) || parent === false)
      return result(400,{ error:'Invalid folder name or parent' });
    const name = body.name.normalize('NFC');
    return db.transaction(() => {
      if (!db.prepare('SELECT 1 FROM users WHERE id=? AND disabled_at IS NULL')
        .get(principal.user_id))
        return result(401,{ error:'Account is no longer active' });
      if (!folderExists(parent,principal)) return result(404,{ error:'Folder not found' });
      if (siblingExists(name,parent,principal))
        return result(409,{ error:'A folder with that name already exists' });
      const count = db.prepare(`SELECT COUNT(*) AS count FROM cloud_drive_folders
        WHERE owner_user_id=?`).get(principal.user_id).count;
      if (count >= MAX_FOLDERS) return result(429,{ error:'Folder limit reached' });
      const id = newID();
      if (!validID(id)) throw new Error('Invalid cloud folder ID');
      const timestamp = now();
      db.prepare(`INSERT INTO cloud_drive_folders
        (id,owner_user_id,name,parent_id,created_at,updated_at) VALUES(?,?,?,?,?,?)`)
        .run(id,principal.user_id,name,parent,timestamp,timestamp);
      return result(201,publicFolder(ownFolder(id,principal)));
    }).immediate();
  }

  function updateFolder(id,body,principal) {
    if (!validID(id)) return result(404,{ error:'Folder not found' });
    const rename = Object.hasOwn(body,'name');
    const move = Object.hasOwn(body,'parent_id');
    const parent = move ? folderID(body.parent_id) : null;
    if ((!rename && !move) || (rename && !validFolderName(body.name)) ||
        (move && parent === false))
      return result(400,{ error:'Invalid folder update' });
    return db.transaction(() => {
      const folder = ownFolder(id,principal);
      if (!folder) return result(404,{ error:'Folder not found' });
      const parentId = move ? parent : folder.parent_id;
      const name = rename ? body.name.normalize('NFC') : folder.name;
      if (!folderExists(parentId,principal)) return result(404,{ error:'Folder not found' });
      if (parentId !== null && db.prepare(`WITH RECURSIVE ancestors(id,parent_id) AS (
          SELECT id,parent_id FROM cloud_drive_folders WHERE id=? AND owner_user_id=?
          UNION SELECT f.id,f.parent_id FROM cloud_drive_folders f JOIN ancestors a
            ON f.id=a.parent_id WHERE f.owner_user_id=?
        ) SELECT 1 FROM ancestors WHERE id=?`)
        .get(parentId,principal.user_id,principal.user_id,id))
        return result(409,{ error:'A folder cannot be moved into itself or a descendant' });
      if (siblingExists(name,parentId,principal,id))
        return result(409,{ error:'A folder with that name already exists' });
      db.prepare(`UPDATE cloud_drive_folders SET name=?,parent_id=?,updated_at=?
        WHERE id=? AND owner_user_id=?`).run(name,parentId,now(),id,principal.user_id);
      return result(200,publicFolder(ownFolder(id,principal)));
    }).immediate();
  }

  function deleteFolder(id,principal) {
    if (!validID(id)) return result(404,{ error:'Folder not found' });
    return db.transaction(() => {
      if (!ownFolder(id,principal)) return result(404,{ error:'Folder not found' });
      const child = db.prepare(`SELECT 1 FROM cloud_drive_folders
        WHERE owner_user_id=? AND parent_id=? LIMIT 1`).get(principal.user_id,id);
      const media = db.prepare(`SELECT 1 FROM cloud_drive_videos
        WHERE owner_user_id=? AND folder_id=? AND status<>'deleted' LIMIT 1`)
        .get(principal.user_id,id);
      if (child || media) return result(409,{ error:'Folder is not empty' });
      db.prepare('DELETE FROM cloud_drive_folders WHERE id=? AND owner_user_id=?')
        .run(id,principal.user_id);
      return result(200,{ folder_id:id,status:'deleted' });
    }).immediate();
  }

  function updateMedia(id,body,principal) {
    if (!validID(id)) return result(404,{ error:'Video not found' });
    if (!body || typeof body !== 'object' || Array.isArray(body) ||
        Object.keys(body).some(key => !['name','folder_id'].includes(key)))
      return result(400,{ error:'Invalid media update' });
    const rename = Object.hasOwn(body,'name');
    const move = Object.hasOwn(body,'folder_id');
    const name = rename && typeof body.name === 'string' ? body.name.normalize('NFC') : null;
    const target = move ? folderID(body.folder_id) : null;
    if ((!rename && !move) || (rename && !validFolderName(name)) ||
        (move && target === false))
      return result(400,{ error:'Invalid media name or folder placement' });
    return db.transaction(() => {
      const row = own(id,principal.user_id);
      if (!row || row.status !== 'ready') return result(404,{ error:'Video not found' });
      const nextFolder = move ? target : row.folder_id;
      const nextName = rename ? name : row.name;
      if (!folderExists(nextFolder,principal)) return result(404,{ error:'Folder not found' });
      if (rename) {
        const media = mediaType(nextName);
        const extension = nextName.slice(nextName.lastIndexOf('.')).toLowerCase();
        const originalExtension = row.name.slice(row.name.lastIndexOf('.')).toLowerCase();
        if (!media || nextName.lastIndexOf('.') <= 0 ||
            extension !== originalExtension || media.contentType !== row.content_type)
          return result(400,{ error:'The existing media extension and type must be preserved' });
      }
      db.prepare(`UPDATE cloud_drive_videos SET name=?,folder_id=?
        WHERE id=? AND owner_user_id=? AND status='ready'`)
        .run(nextName,nextFolder,id,principal.user_id);
      return result(200,publicReady({ ...row,name:nextName,folder_id:nextFolder }));
    }).immediate();
  }

  async function settleDeletedCompletion(row,principal,associated = false) {
    const liveReceipt = current => {
      if (!current || current.status === 'deleted') return null;
      const resource = associated ? thumbnailResource(current) : current;
      return resource?.status === 'ready' ? result(200,publicReady(resource)) :
        result(409,{error:'Upload completion is in progress'});
    };
    // A failed resource CAS also happens when a concurrent request already
    // acknowledged that child. Its live parent is not a deletion tombstone.
    // Only a truly deleted/missing parent may enter physical cleanup below.
    const acknowledged = liveReceipt(own(row.id,principal.user_id));
    if (acknowledged) return acknowledged;
    const timestamp = now();
    const changed = prepare(`UPDATE cloud_drive_videos SET cleanup_pending=1,
      cleanup_after=?,cleanup_hold_until=MAX(COALESCE(cleanup_hold_until,0),?),
      cleanup_revision=cleanup_revision+1
      WHERE id=? AND owner_user_id=? AND status='deleted'`)
      .run(timestamp,timestamp+COMPLETION_HOLD_MS,row.id,principal.user_id).changes;
    if (changed) {
      await sweep();
      return result(404,{ error:'Video not found' });
    }
    const current = own(row.id,principal.user_id);
    const concurrentReceipt = liveReceipt(current);
    if (concurrentReceipt) return concurrentReceipt;
    // A completed account purge can remove the row after its hold horizon.
    // Still attempt to delete any late object observed by this running handler.
    try {
      if (typeof deleteObject === 'function')
        for (const resource of physicalResources(row))
          await deleteObject(principal.account_id,resource.object_key);
    } catch { /* operator OSS lifecycle/prefix purge remains the final fallback */ }
    return result(404,{ error:'Video not found' });
  }

  async function begin(body,principal,headers) {
    const media = mediaType(body.name,mode);
    const bytes = body.size_bytes;
    const binding = mode === 'session' ? roomKey(body) : null;
    const isTemporary = mode === 'session' && body.purpose === 'temporary_session_image';
    const hasThumbnail = Object.hasOwn(body,'thumbnail_size_bytes');
    const thumbnailBytes = hasThumbnail ? body.thumbnail_size_bytes : 0;
    let generation = 0;
    if (mode === 'session' && !binding)
      return result(400,{ error:'Invalid Session binding' });
    if (mode === 'session' && body.purpose !== undefined && !isTemporary)
      return result(400,{ error:'Invalid Session attachment purpose' });
    if (!media || body.content_type !== media.contentType ||
        !Number.isSafeInteger(bytes) || bytes < 1 ||
        bytes > (media.kind === 'image' ? maxImageBytes : maxVideoBytes) ||
        (hasThumbnail && (mode !== 'drive' || media.kind !== 'image' ||
          !Number.isSafeInteger(thumbnailBytes) || thumbnailBytes < 1 || thumbnailBytes > THUMBNAIL_BYTES)))
      return result(400,{ error:'Invalid cloud media upload' });
    if (isTemporary) {
      const fields = new Set(['purpose','name','size_bytes','content_type',
        'owner_slot','owner_login_session_id','session_id','message_id','part_id']);
      if (media.kind !== 'image' || Object.keys(body).some(key => !fields.has(key)) ||
          !/^[A-Za-z0-9_-]{1,128}$/.test(body.message_id || '') ||
          !/^[A-Za-z0-9_-]{1,128}$/.test(body.part_id || ''))
        return result(400,{ error:'Invalid temporary image publication' });
      if (principal.device_slot !== body.owner_slot || principal.id !== body.owner_login_session_id)
        return result(403,{ error:'Only the image owner can publish it' });
      const grant = await authorizeImage('create',body,headers);
      // A completed/pending receipt remains idempotent after Sync moves to ready
      // or becomes unavailable. This fallback only returns existing state; it
      // never authorizes a new object or changes an expired lifetime.
      if (grant.statusCode) return latestImage(body,principal) || grant;
      generation = grant.generation;
      const previous = previousImage(body,principal,generation);
      if (previous) return previous;
    }
    if (!storageReady(startUpload,abortUpload))
      return result(503,{ error:'Cloud video upload is unavailable' });
    const id = newID();
    if (!validID(id)) throw new Error('Invalid cloud video ID');
    const created = now();
    const key = `${isTemporary ? 'session-temp-images' : mode === 'session' ? 'session-attachments' : 'cloud-drive'}/${principal.account_id}/` +
      `${new Date(created).toISOString().slice(0,10)}/${id}${media.extension}`;
    const thumbnailID = hasThumbnail ? newID() : null;
    if (hasThumbnail && (!validID(thumbnailID) || thumbnailID === id))
      throw new Error('Invalid associated thumbnail ID');
    const thumbnailKey = hasThumbnail ? `cloud-drive/${principal.account_id}/` +
      `${new Date(created).toISOString().slice(0,10)}/${thumbnailID}.jpg` : null;
    const expires = created+(isTemporary ? TEMP_IMAGE_TTL_MS : UPLOAD_TTL_MS);
    const reservation = db.transaction(() => {
      if (!prepare('SELECT 1 FROM users WHERE id=? AND disabled_at IS NULL')
        .get(principal.user_id))
        return result(401,{ error:'Account is no longer active' });
      if (isTemporary) {
        // Another request can finish the ownership check while this one awaits
        // Sync. Reserve one immutable identity in the same quota transaction.
        const previous = previousImage(body,principal,generation);
        if (previous) return previous;
        const latest = db.prepare(`SELECT MAX(generation) AS generation FROM ${renewalTable}
          WHERE ${logicalPublicationWhere}`).get(...logicalPublicationIdentity(body,principal));
        if (latest.generation > generation)
          return result(409,{error:'Image publication generation changed'});
        const reused = db.prepare(`SELECT 1 FROM session_image_publications WHERE attachment_id=?
          UNION ALL SELECT 1 FROM ${renewalTable} WHERE attachment_id=? LIMIT 1`).get(id,id);
        if (reused) return result(409,{error:'Image publication object identity was reused'});
      }
      const available = quota(principal.user_id);
      if (available.used_bytes+available.reserved_bytes+bytes+thumbnailBytes > quotaBytes)
        return result(413,{ error:'Cloud drive quota exceeded',quota:available });
      const pending = prepare(`SELECT COUNT(*) AS count FROM cloud_drive_videos
        WHERE owner_user_id=? AND status IN ('uploading','completing')`)
        .get(principal.user_id).count;
      if (pending >= 10)
        return result(429,{ error:'Too many unfinished uploads' });
      prepare(`INSERT INTO cloud_drive_videos
        (id,owner_user_id,name,object_key,size_bytes,content_type,status,
        created_at,upload_expires_at${mode === 'session' ? ',room_key' : ''})
        VALUES(?,?,?,?,?,?,'uploading',?,?${mode === 'session' ? ',?' : ''})`)
        .run(id,principal.user_id,body.name,key,bytes,media.contentType,created,
          expires,...(mode === 'session' ? [binding] : []));
      if (hasThumbnail)
        prepare(`UPDATE cloud_drive_videos SET thumbnail_object_key=?,thumbnail_size_bytes=?,
          thumbnail_status='uploading' WHERE id=?`).run(thumbnailKey,thumbnailBytes,id);
      if (isTemporary) {
        db.prepare(`UPDATE session_attachments SET retention='temporary',object_expires_at=?,
          owner_slot=?,owner_login_session_id=?,session_id=?,message_id=?,part_id=? WHERE id=?`)
          .run(expires,body.owner_slot,body.owner_login_session_id,body.session_id,
            body.message_id,body.part_id,id);
        // Table/column names come from the server-owned generation, never JSON.
        const receiptTable = generation > 0 ? renewalTable : 'session_image_publications';
        db.prepare(`INSERT INTO ${receiptTable}
          (owner_user_id,owner_slot,owner_login_session_id,session_id,message_id,part_id,
          attachment_id,expires_at,name,size_bytes,content_type${generation > 0 ? ',generation' : ''})
          VALUES(?,?,?,?,?,?,?,?,?,?,?${generation > 0 ? ',?' : ''})`)
          .run(principal.user_id,body.owner_slot,body.owner_login_session_id,body.session_id,
            body.message_id,body.part_id,id,expires,body.name,bytes,media.contentType,
            ...(generation > 0 ? [generation] : []));
      }
      return null;
    })();
    if (reservation) return reservation;
    // Both immutable keys are durable before either OSS init. A lost response is
    // reconciled by exact-key discovery for both resources, retaining quota.
    for (const resource of physicalResources(own(id,principal.user_id))) {
      const associated = resource.object_key === thumbnailKey;
      const idColumn = associated ? 'thumbnail_upload_id' : 'upload_id';
      if (own(id,principal.user_id)?.status !== 'uploading')
        return result(409,{ error:'Upload was canceled' });
      let uploadId;
      try { uploadId = await startUpload(principal.account_id,resource.object_key,resource.content_type); }
      catch { /* reconcile the ambiguous init below */ }
      if (!validUploadID(uploadId)) {
        // The OSS init request may have succeeded if its response was lost.
        // Keep both exact keys until discovery can prove their absence.
        prepare(`UPDATE cloud_drive_videos SET status='deleted',deleted_at=?,
          cleanup_pending=1,cleanup_after=?,cleanup_hold_until=?,
          cleanup_revision=cleanup_revision+1
          WHERE id=? AND owner_user_id=? AND status='uploading'
          AND ${idColumn} IS NULL`)
          .run(now(),now(),now()+COMPLETION_HOLD_MS,id,principal.user_id);
        await sweep();
        return result(502,{ error:'Could not begin the video upload' });
      }
      const saved = prepare(`UPDATE cloud_drive_videos SET ${idColumn}=?
        WHERE id=? AND owner_user_id=? AND status='uploading' AND ${idColumn} IS NULL`)
        .run(uploadId,id,principal.user_id).changes;
      if (!saved) {
        // Keep a late init ID in the same tombstone so abort can be retried.
        const retained = prepare(`UPDATE cloud_drive_videos SET ${idColumn}=?,
          cleanup_pending=1,cleanup_after=?,
          cleanup_hold_until=MAX(COALESCE(cleanup_hold_until,0),?),
          cleanup_revision=cleanup_revision+1
          WHERE id=? AND owner_user_id=? AND status='deleted' AND ${idColumn} IS NULL`)
          .run(uploadId,now(),now()+COMPLETION_HOLD_MS,id,principal.user_id).changes;
        if (retained) await sweep();
        else {
          try { await abortUpload(principal.account_id,resource.object_key,uploadId); }
          catch { /* OSS lifecycle fallback after a completed tombstone */ }
        }
        return result(409,{ error:'Upload was canceled' });
      }
    }
    const initialized = own(id,principal.user_id);
    return result(201,{ video_id:id,upload_id:initialized.upload_id,media_type:media.kind,
      ...(hasThumbnail ? {thumbnail:{upload_id:initialized.thumbnail_upload_id,size_bytes:thumbnailBytes,
        part_size:PART_BYTES,parts_total:1}} : {}),
      ...(mode === 'session' ? { attachment_id:id,room_key:binding } : {}),
      ...(isTemporary ? temporaryMetadata(own(id,principal.user_id)) : {}),
      part_size:partSize(bytes),
      parts_total:Math.ceil(bytes/partSize(bytes)),upload_expires_at:expiresISO(expires),
      quota:quota(principal.user_id) });
  }

  const resourceFor = (row,associated) => row && row.status !== 'deleted'
    ? associated ? thumbnailResource(row) : row : null;

  function uploadRow(id,principal,associated = false) {
    if (!validID(id)) return result(404,{ error:'Video not found' });
    const row = resourceFor(own(id,principal.user_id),associated);
    if (!row || row.status === 'deleted')
      return result(404,{ error:'Video not found' });
    if (row.status === 'ready') return result(409,{ error:'Upload already completed' });
    if (row.upload_expires_at <= now())
      return result(410,{ error:'Upload expired' });
    if (!row.upload_id)
      return result(409,{ error:'Upload is starting' });
    return row;
  }

  async function signOne(id,number,body,principal,headers,associated = false) {
    const row = uploadRow(id,principal,associated);
    if (row.statusCode) return row;
    if (signingExpired(row)) return imageExpired();
    if (row.status !== 'uploading')
      return result(409,{ error:'Upload is completing' });
    const authorization = await authorizeImageUpload(row,principal,headers);
    if (authorization) return authorization;
    const partNumber = Number(number);
    if (!/^(?:[1-9][0-9]{0,3}|10000)$/.test(number) ||
        !Number.isInteger(partNumber) || partNumber > partsTotal(row) ||
        !validMD5(body.content_md5_base64))
      return result(400,{ error:'Invalid upload part' });
    if (!storageReady(signPart))
      return result(503,{ error:'Part signing is unavailable' });
    const expected = partBytes(row,partNumber);
    let signed;
    try { signed = await signPart(principal.account_id,row.object_key,row.upload_id,
      partNumber,expected,body.content_md5_base64,temporary(row) ? row.object_expires_at : undefined); }
    catch { return signingExpired(row) ? imageExpired() : result(502,{ error:'Could not sign upload part' }); }
    if (signingExpired(row)) return imageExpired();
    const currentAuthorization = await authorizeImageUpload(row,principal,headers);
    if (currentAuthorization) return currentAuthorization;
    if (typeof signed?.upload_url !== 'string' ||
        !signed.upload_url.startsWith('https://') ||
        signed.upload_headers?.['Content-Length'] !== String(expected) ||
        signed.upload_headers?.['Content-MD5'] !== body.content_md5_base64)
      return result(502,{ error:'Invalid signed upload part' });
    const current = resourceFor(own(id,principal.user_id),associated);
    if (expired(current)) return imageExpired();
    if (current?.status !== 'uploading' || current.upload_id !== row.upload_id)
      return result(409,{ error:'Upload changed while signing' });
    prepare('UPDATE cloud_drive_videos SET last_part_signed_at=? WHERE id=?')
      .run(now(),id);
    return result(200,{ part_number:partNumber,part_size_bytes:expected,
      upload_url:signed.upload_url,upload_headers:signed.upload_headers,
      expires_in:temporary(row) ? Math.min(300,Math.floor((row.object_expires_at-now())/1000)) : 300 });
  }

  async function uploadedParts(id,principal,headers,associated = false) {
    const readyParts = row => result(200,{ video_id:id,status:'ready',part_size:partSize(row.size_bytes),
      parts_total:partsTotal(row),parts:[],
      upload_expires_at:expiresISO(row.upload_expires_at),...temporaryMetadata(row) });
    if (validID(id)) {
      const completed = resourceFor(own(id,principal.user_id),associated);
      if (expired(completed)) return imageExpired();
      if (completed?.status === 'ready')
        return readyParts(completed);
    }
    let row = uploadRow(id,principal,associated);
    if (row.statusCode) return row;
    const authorization = await authorizeImageUpload(row,principal,headers);
    if (authorization) return authorization;
    if (row.status === 'completing') {
      // OSS consumes the upload ID at completion. Resume must settle a lost
      // completion reply from HEAD instead of requiring ListParts to survive.
      const settled = await complete(id,principal,headers,associated);
      if (settled.statusCode === 200) {
        const completed = resourceFor(own(id,principal.user_id),associated);
        return completed?.status === 'ready' ? readyParts(completed) :
          result(404,{error:'Video not found'});
      }
      if (settled.statusCode !== 409) return settled;
      row = uploadRow(id,principal,associated);
      if (row.statusCode) return row;
    }
    if (!storageReady(listParts))
      return result(503,{ error:'Upload resume is unavailable' });
    let parts;
    try { parts = await listParts(principal.account_id,row.object_key,row.upload_id); }
    catch { return result(502,{ error:'Could not list uploaded parts' }); }
    const currentAuthorization = await authorizeImageUpload(row,principal,headers);
    if (currentAuthorization) return currentAuthorization;
    if (!Array.isArray(parts) || parts.some(part =>
        !Number.isInteger(part.part_number) || part.part_number < 1 ||
        !Number.isSafeInteger(part.size_bytes) || part.size_bytes < 1 ||
        typeof part.etag !== 'string' || part.etag.length < 1))
      return result(502,{ error:'Invalid uploaded part list' });
    const valid = parts.filter(part => part.part_number <= partsTotal(row) &&
      part.size_bytes === partBytes(row,part.part_number));
    return result(200,{ video_id:id,status:row.status,part_size:partSize(row.size_bytes),
      parts_total:partsTotal(row),parts:valid,
      upload_expires_at:expiresISO(row.upload_expires_at),...temporaryMetadata(row) });
  }

  async function complete(id,principal,headers,associated = false) {
    if (!validID(id)) return result(404,{ error:'Video not found' });
    const original = own(id,principal.user_id);
    const row = resourceFor(original,associated);
    if (expired(row)) return imageExpired();
    if (!row || row.status === 'deleted')
      return result(404,{ error:'Video not found' });
    if (row.status === 'ready') return result(200,publicReady(row));
    if (!associated && thumbnailResource(row)) {
      if (row.thumbnail_status !== 'ready')
        return result(409,{ error:'Associated thumbnail is not complete' });
      let thumbnailHead;
      try { thumbnailHead = await verifyObject(principal.account_id,row.thumbnail_object_key,
        row.thumbnail_size_bytes,'image/jpeg'); } catch { /* retain resumable state */ }
      if (thumbnailHead?.exists !== true || thumbnailHead.size_bytes !== row.thumbnail_size_bytes ||
          thumbnailHead.content_type !== 'image/jpeg')
        return result(502,{ error:'Could not verify associated thumbnail' });
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
    }
    // Both resources use the same multipart state machine. SQL identifiers are
    // fixed by this internal resource flag, never supplied by a client.
    const statusColumn = associated ? 'thumbnail_status' : 'status';
    const completionColumn = associated ? 'thumbnail_completion_started_at' : 'completion_started_at';
    const parentGuard = associated ? " AND status='uploading'" : '';
    const readySet = associated ? "thumbnail_status='ready',thumbnail_completion_started_at=NULL"
      : "status='ready',ready_at=?";
    const readyValues = () => associated ? [id,principal.user_id] : [now(),id,principal.user_id];
    const authorization = await authorizeImageUpload(row,principal,headers);
    if (authorization) return authorization;
    if (row.upload_expires_at <= now())
      return result(410,{ error:'Upload expired' });
    if (!row.upload_id || !storageReady(listParts,completeUpload,verifyObject))
      return result(503,{ error:'Video completion is unavailable' });
    const claimed = prepare(`UPDATE cloud_drive_videos SET ${statusColumn}='completing',
      ${completionColumn}=?
      WHERE id=? AND owner_user_id=? AND ${statusColumn}='uploading'${parentGuard}`)
      .run(now(),id,principal.user_id).changes;
    if (!claimed) {
      const currentBase = own(id,principal.user_id);
      const currentRow = resourceFor(currentBase,associated);
      if (currentRow?.status === 'ready') return result(200,publicReady(currentRow));
      if (currentBase?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      if (currentRow?.status !== 'completing')
        return result(404,{ error:'Video not found' });
      // A previous completion can have succeeded even if its HTTP reply was lost.
      let head;
      try { head = await verifyObject(principal.account_id,row.object_key,
        row.size_bytes,row.content_type); } catch { /* retry later */ }
      if (expired(row)) { await remove(id,principal); return imageExpired(); }
      if (head?.exists === true && head.size_bytes === row.size_bytes &&
          head.content_type === row.content_type) {
        const currentAuthorization = await authorizeImageUpload(row,principal,headers);
        if (currentAuthorization) return currentAuthorization;
        const changed = prepare(`UPDATE cloud_drive_videos SET ${readySet}
          WHERE id=? AND owner_user_id=? AND ${statusColumn}='completing'${parentGuard}`)
          .run(...readyValues()).changes;
        return changed ? result(200,publicReady(row)) :
          settleDeletedCompletion(original,principal,associated);
      }
      if (now()-(currentBase[completionColumn] || 0) > 150_000) {
        try {
          await listParts(principal.account_id,row.object_key,row.upload_id);
          prepare(`UPDATE cloud_drive_videos SET ${statusColumn}='uploading',
            ${completionColumn}=NULL WHERE id=? AND owner_user_id=?
            AND ${statusColumn}='completing' AND ${completionColumn}=?${parentGuard}`)
            .run(id,principal.user_id,currentBase[completionColumn]);
        } catch { /* an OSS completion may still be settling */ }
      }
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      return result(409,{ error:'Upload completion is in progress' });
    }
    let parts;
    try { parts = await listParts(principal.account_id,row.object_key,row.upload_id); }
    catch {
      prepare(`UPDATE cloud_drive_videos SET ${statusColumn}='uploading'
        ,${completionColumn}=NULL WHERE id=? AND ${statusColumn}='completing'${parentGuard}`).run(id);
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      return result(502,{ error:'Could not verify uploaded parts' });
    }
    const expected = partsTotal(row);
    if (!Array.isArray(parts) || parts.length !== expected ||
        parts.some((part,index) => part.part_number !== index+1 ||
          part.size_bytes !== partBytes(row,index+1) ||
          typeof part.etag !== 'string' || !part.etag)) {
      prepare(`UPDATE cloud_drive_videos SET ${statusColumn}='uploading'
        ,${completionColumn}=NULL WHERE id=? AND ${statusColumn}='completing'${parentGuard}`).run(id);
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      return result(409,{ error:'Video parts are incomplete' });
    }
    if (expired(row)) { await remove(id,principal); return imageExpired(); }
    const currentAuthorization = await authorizeImageUpload(row,principal,headers);
    if (currentAuthorization) return currentAuthorization;
    try {
      await completeUpload(principal.account_id,row.object_key,row.upload_id,parts);
    } catch {
      // Keep "completing": HEAD on the next call settles an uncertain OSS outcome.
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      return result(502,{ error:'Could not finish the video upload; retry completion' });
    }
    let head;
    try { head = await verifyObject(principal.account_id,row.object_key,
      row.size_bytes,row.content_type); }
    catch {
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      return result(502,{ error:'Could not verify completed video; retry completion' });
    }
    if (expired(row)) { await remove(id,principal); return imageExpired(); }
    if (head?.exists !== true || head.size_bytes !== row.size_bytes ||
        head.content_type !== row.content_type) {
      if (own(id,principal.user_id)?.status === 'deleted')
        return settleDeletedCompletion(original,principal,associated);
      prepare(`UPDATE cloud_drive_videos SET status='deleted',deleted_at=?,
        cleanup_pending=1,cleanup_after=?,cleanup_hold_until=?,
        cleanup_revision=cleanup_revision+1 WHERE id=? AND ${statusColumn}='completing'${parentGuard}`)
        .run(now(),now(),now()+COMPLETION_HOLD_MS,id);
      await sweep();
      return result(502,{ error:'Completed video size or type mismatch' });
    }
    const readyAuthorization = await authorizeImageUpload(row,principal,headers);
    if (readyAuthorization) return readyAuthorization;
    const changed = prepare(`UPDATE cloud_drive_videos SET ${readySet}
      WHERE id=? AND owner_user_id=? AND ${statusColumn}='completing'${parentGuard}`)
      .run(...readyValues()).changes;
    if (!changed) {
      return settleDeletedCompletion(original,principal,associated);
    }
    return result(200,publicReady(row));
  }

  function list(principal,before,folderFilter) {
    const cursor = decodeCursor(before);
    if (cursor === false) return result(400,{ error:'Invalid video cursor' });
    const filter = folderFilter === undefined ? undefined : folderID(folderFilter);
    if (filter === false || (mode === 'session' && filter !== undefined))
      return result(400,{ error:'Invalid folder filter' });
    if (filter !== undefined && !folderExists(filter,principal))
      return result(404,{ error:'Folder not found' });
    const rows = prepare(`SELECT id,name,size_bytes,content_type,created_at${mode === 'session' ? ',room_key' : ',folder_id'}
      FROM cloud_drive_videos WHERE owner_user_id=? AND status='ready'
      ${mode === 'session' ? `AND CASE WHEN retention='temporary' THEN object_expires_at
        ELSE COALESCE(ready_at,created_at)+${SESSION_FILE_TTL_MS} END > ?` : ''}
      ${filter !== undefined ? 'AND folder_id IS ?' : ''}
      AND (? IS NULL OR created_at<? OR (created_at=? AND id<?))
      ORDER BY created_at DESC,id DESC LIMIT ?`)
      .all(principal.user_id,...(mode === 'session' ? [now()] : []),...(filter !== undefined ? [filter] : []),
        cursor?.[0] ?? null,cursor?.[0] ?? null,
        cursor?.[0] ?? null,cursor?.[1] ?? null,PAGE_SIZE+1);
    const page = rows.slice(0,PAGE_SIZE).map(row => ({ ...row,
      media_type:row.content_type.startsWith('image/') ? 'image' :
        row.content_type.startsWith('audio/') ? 'audio' :
        row.content_type.startsWith('video/') ? 'video' : 'file' }));
    return result(200,{ videos:page,
      next_cursor:rows.length > PAGE_SIZE ? encodeCursor(page.at(-1)) : null,
      quota:quota(principal.user_id) });
  }

  async function play(id,principal,query,headers) {
    if (!validID(id)) return result(404,{ error:'Video not found' });
    const row = own(id,principal.user_id);
    if (!row && mode === 'session') {
      const receipt = db.prepare(`SELECT expires_at FROM session_image_publications
        WHERE owner_user_id=? AND attachment_id=? UNION ALL
        SELECT expires_at FROM ${renewalTable} WHERE owner_user_id=? AND attachment_id=? LIMIT 1`)
        .get(principal.user_id,id,principal.user_id,id);
      if (receipt?.expires_at <= now()) return imageExpired();
    }
    if (expired(row)) return imageExpired();
    if (!row || row.status !== 'ready')
      return result(404,{ error:'Video not found' });
    if (temporary(row)) {
      if (Object.entries(imageBinding(row)).some(([key,value]) => query?.get(key) !== value))
        return result(404,{ error:'Session image not found' });
      if (signingExpired(row)) return imageExpired();
      const rejected = await authorizeImage('read',row,headers);
      if (rejected) return rejected;
    }
    const deadline = readDeadline(row);
    if (readSeconds(deadline)<1) return temporary(row) ? imageExpired() : attachmentExpired();
    if (!storageReady(signRead))
      return result(503,{ error:'Video playback is unavailable' });
    let url;
    try { url = await signRead(principal.account_id,row.object_key,deadline); }
    catch { /* storage detail is private */ }
    if (readSeconds(deadline)<1) return temporary(row) ? imageExpired() : attachmentExpired();
    if (typeof url !== 'string' || !url.startsWith('https://'))
      return result(502,{ error:'Could not open the video' });
    const current = own(id,principal.user_id);
    if (expired(current) || (temporary(row) && row.object_expires_at <= now())) return imageExpired();
    if (current?.status !== 'ready')
      return result(404,{ error:'Video not found' });
    return result(200,{ read_url:url,read_expires_in:readSeconds(deadline),
      size_bytes:row.size_bytes,content_type:row.content_type,
      media_type:row.content_type.startsWith('image/') ? 'image' :
        row.content_type.startsWith('audio/') ? 'audio' :
        row.content_type.startsWith('video/') ? 'video' : 'file',
      ...(mode === 'session' ? { attachment_id:row.id,name:row.name,
        room_key:row.room_key } : { folder_id:row.folder_id ?? null }),...temporaryMetadata(row) });
  }

  async function thumbnail(id,principal) {
    if (!validID(id)) return result(404,{ error:'Media not found' });
    const row = own(id,principal.user_id);
    // Temporary images use their exact original through play-link. Do not
    // create an unbound second signing path through OSS transformations.
    if (temporary(row)) return result(404,{ error:'Thumbnail is unavailable' });
    if (!row || row.status !== 'ready')
      return result(404,{ error:'Media not found' });
    const associated = thumbnailResource(row);
    if (associated && associated.status !== 'ready')
      return result(503,{ error:'Thumbnail is unavailable' });
    const deadline = readDeadline(row);
    if (readSeconds(deadline)<1) return attachmentExpired();
    if (!storageReady(associated ? signRead : signThumbnail))
      return result(503,{ error:'Thumbnail is unavailable' });
    let url;
    try { url = associated ? await signRead(principal.account_id,associated.object_key) :
      await signThumbnail(principal.account_id,row.object_key,deadline); }
    catch { /* OSS processing errors are handled by the client placeholder. */ }
    if (readSeconds(deadline)<1) return attachmentExpired();
    if (typeof url !== 'string' || !url.startsWith('https://'))
      return result(502,{ error:'Could not open thumbnail' });
    if (own(id,principal.user_id)?.status !== 'ready')
      return result(404,{ error:'Media not found' });
    return result(200,{ thumbnail_url:url,thumbnail_expires_in:readSeconds(deadline),
      content_type:'image/jpeg' });
  }

  async function remove(id,principal) {
    if (!validID(id)) return result(404,{ error:'Video not found' });
    const row = own(id,principal.user_id);
    if (!row) return result(404,{ error:'Video not found' });
    if (row.status !== 'deleted')
      prepare(`UPDATE cloud_drive_videos SET status='deleted',deleted_at=?,
        cleanup_pending=1,cleanup_after=?,
        cleanup_hold_until=CASE WHEN ${completionMayBeInFlight} THEN ? ELSE NULL END,
        cleanup_revision=cleanup_revision+1
        WHERE id=? AND owner_user_id=?`)
        .run(now(),now(),now()+COMPLETION_HOLD_MS,id,principal.user_id);
    await sweep();
    const after = own(id,principal.user_id);
    return result(after?.cleanup_pending ? 202 : 200,
      { video_id:id,status:'deleted',cleanup_pending:Boolean(after?.cleanup_pending),
        quota:quota(principal.user_id) });
  }

  async function sweep() {
    const current = now();
    if (mode === 'session') {
      prepare(`UPDATE cloud_drive_videos SET status='deleted',deleted_at=?,
        cleanup_pending=1,cleanup_after=?,
        cleanup_hold_until=CASE WHEN ${completionMayBeInFlight} THEN ? ELSE NULL END,
        cleanup_revision=cleanup_revision+1 WHERE status<>'deleted' AND (
          (retention='temporary' AND object_expires_at<=?) OR
          (retention='persistent' AND status='ready' AND COALESCE(ready_at,created_at)<=?))`)
        .run(current,current,current+COMPLETION_HOLD_MS,current,current-SESSION_FILE_TTL_MS);
    }
    prepare(`UPDATE cloud_drive_videos SET status='deleted',deleted_at=?,
      cleanup_pending=1,cleanup_after=?,
      cleanup_hold_until=CASE WHEN ${completionMayBeInFlight} THEN ? ELSE NULL END,
      cleanup_revision=cleanup_revision+1
      WHERE status IN ('uploading','completing') AND upload_expires_at<=?`)
      .run(current,current,current+COMPLETION_HOLD_MS,current);
    // Old tombstones can predate the initialization-race hold. Do not discard
    // one while an OSS init response may still be returning an upload ID.
    prepare(`UPDATE cloud_drive_videos SET cleanup_hold_until=?,
      cleanup_revision=cleanup_revision+1
      WHERE status='deleted' AND cleanup_pending=1 AND (upload_id IS NULL
        ${mode === 'drive' ? 'OR (thumbnail_object_key IS NOT NULL AND thumbnail_upload_id IS NULL)' : ''})
      AND cleanup_hold_until IS NULL`)
      .run(current+COMPLETION_HOLD_MS);
    const fields = `id,owner_user_id,object_key,upload_id,size_bytes,
      content_type,deleted_at,cleanup_pending,cleanup_hold_until,
      cleanup_revision${thumbnailFields}`;
    // Reserve work for both queues so repeatedly failing pending rows cannot
    // starve pre-upgrade cleanup-complete tombstones forever.
    const rows = [
      ...prepare(`SELECT ${fields} FROM cloud_drive_videos
        WHERE status='deleted' AND cleanup_pending=1
        AND COALESCE(cleanup_after,0)<=?
        ORDER BY COALESCE(cleanup_after,0),id LIMIT 50`).all(current),
      ...prepare(`SELECT ${fields} FROM cloud_drive_videos
        WHERE status='deleted' AND cleanup_pending=0
        ORDER BY COALESCE(deleted_at,0),id LIMIT 50`).all()
    ];
    let cleaned = 0;
    for (const row of rows) {
      const legacy = row.cleanup_pending === 0;
      const holdUntil = Math.max(row.cleanup_hold_until || 0,
        legacy ? (row.deleted_at || current)+COMPLETION_HOLD_MS : 0);
      const requeueLegacy = nextAt => prepare(`UPDATE cloud_drive_videos
        SET cleanup_pending=1,cleanup_after=?,cleanup_hold_until=?,
        cleanup_revision=cleanup_revision+1 WHERE id=? AND status='deleted'
        AND cleanup_pending=0 AND cleanup_revision=?`)
        .run(nextAt,holdUntil,row.id,row.cleanup_revision).changes;
      try {
        const owner = prepare('SELECT account_id FROM users WHERE id=?')
          .get(row.owner_user_id)?.account_id;
        if (!owner || !storageReady(listUploads,abortUpload,deleteObject,
            verifyObject)) throw new Error('Cloud cleanup is unavailable');
        for (const resource of physicalResources(row)) {
          if (resource.upload_id) await abortUpload(owner,resource.object_key,resource.upload_id);
          const active = await listUploads(owner,resource.object_key);
          if (!Array.isArray(active) || active.some(id => !validUploadID(id)) ||
              new Set(active).size !== active.length)
            throw new Error('Invalid active upload list');
          for (const uploadId of active)
            await abortUpload(owner,resource.object_key,uploadId);
          const remaining = await listUploads(owner,resource.object_key);
          if (!Array.isArray(remaining) || remaining.length !== 0)
            throw new Error('Multipart upload is still active');
          await deleteObject(owner,resource.object_key);
          const head = await verifyObject(owner,resource.object_key,
            resource.size_bytes,resource.content_type);
          if (head?.exists !== false) throw new Error('Deleted video is still present');
        }
        if (holdUntil && current < holdUntil) {
          const nextAt = Math.min(current+CLEANUP_RETRY_MS,holdUntil);
          if (legacy) requeueLegacy(nextAt);
          else prepare(`UPDATE cloud_drive_videos SET cleanup_after=?
            WHERE id=? AND status='deleted' AND cleanup_pending=1
            AND cleanup_revision=?`)
            .run(nextAt,row.id,row.cleanup_revision);
          continue;
        }
        // Every active exact-key upload was aborted and a second list found
        // none. DELETE succeeded and HEAD confirmed the object is absent.
        // The revision guard protects a tombstone refreshed by a late init or
        // Complete while these network requests were in flight.
        const done = prepare(`DELETE FROM cloud_drive_videos
          WHERE id=? AND status='deleted' AND cleanup_pending=?
          AND cleanup_revision=? AND
          (cleanup_hold_until IS NULL OR cleanup_hold_until<=?)`)
          .run(row.id,row.cleanup_pending,row.cleanup_revision,current).changes;
        cleaned += done;
      } catch {
        // Old cleanup-complete rows did not reserve quota. Reclaim it only if
        // OSS absence could not be proved; successful reconciliation removes
        // metadata without a transient quota charge.
        if (legacy) requeueLegacy(current);
      }
    }
    if (mode === 'session') {
      // Explicit room removal ends the deduplication scope, after every
      // corresponding object row has passed the existing absence/race gates.
      // Ordinary expiry retains its receipt and can never recreate the image.
      for (const receipts of ['session_image_publications',renewalTable])
        db.prepare(`DELETE FROM ${receipts} WHERE room_deleted_at IS NOT NULL
          AND NOT EXISTS(SELECT 1 FROM session_attachments
            WHERE session_attachments.id=${receipts}.attachment_id)`).run();
    }
    return { cleaned,pending:rows.length-cleaned };
  }

  async function cleanupAccount(userId) {
    prepare(`UPDATE cloud_drive_videos SET status='deleted',deleted_at=?,
      cleanup_pending=1,cleanup_after=?,
      cleanup_hold_until=CASE WHEN ${completionMayBeInFlight} THEN ? ELSE NULL END,
      cleanup_revision=cleanup_revision+1
      WHERE owner_user_id=? AND status<>'deleted'`)
      .run(now(),now(),now()+COMPLETION_HOLD_MS,userId);
    await sweep();
    return { pending:prepare(`SELECT COUNT(*) AS count FROM cloud_drive_videos
      WHERE owner_user_id=?`).get(userId).count };
  }

  async function cleanupRoom(body,principal,headers) {
    if (mode !== 'session') return result(404,{ error:'Not found' });
    const binding = roomKey(body);
    if (!binding) return result(400,{ error:'Invalid Session binding' });
    const publications = db.prepare(`SELECT 1 FROM session_image_publications
      WHERE owner_user_id=? AND owner_slot=? AND session_id=? UNION ALL
      SELECT 1 FROM ${renewalTable} WHERE owner_user_id=? AND owner_slot=? AND session_id=? LIMIT 1`)
      .get(principal.user_id,body.owner_slot,body.session_id,
        principal.user_id,body.owner_slot,body.session_id);
    if (publications) {
      if (typeof authorizeAttachment !== 'function')
        return result(503,{error:'Session ownership verification is unavailable'});
      try {
        const removed = await authorizeAttachment({operation:'cleanup-room',owner_slot:body.owner_slot,
          owner_login_session_id:body.owner_login_session_id,session_id:body.session_id},headers);
        if (removed !== true) return result(409,{error:'Session room removal is not confirmed'});
      } catch { return result(503,{error:'Session ownership verification is unavailable'}); }
    }
    const current = now();
    for (const receipts of ['session_image_publications',renewalTable])
      db.prepare(`UPDATE ${receipts} SET room_deleted_at=?
        WHERE owner_user_id=? AND owner_slot=? AND session_id=?`)
        .run(current,principal.user_id,body.owner_slot,body.session_id);
    const changed = prepare(`UPDATE cloud_drive_videos SET status='deleted',
      deleted_at=?,cleanup_pending=1,cleanup_after=?,
      cleanup_hold_until=CASE WHEN ${completionMayBeInFlight} THEN ? ELSE NULL END,
      cleanup_revision=cleanup_revision+1
      WHERE owner_user_id=? AND room_key=? AND status<>'deleted'`)
      .run(current,current,current+COMPLETION_HOLD_MS,
        principal.user_id,binding).changes;
    return result(202,{ room_key:binding,deleted:changed });
  }

  async function handle(method,path,body,principal,query,headers = {}) {
    if (!principal) return result(401,{ error:'Authentication required' });
    // SQL ownership uses the internal user ID while storage signing uses the
    // public account ID. Admit the pair from one active login or neither.
    // Session attachments have their own room authorization and lifecycle.
    if (mode === 'drive') {
      const { user_id,account_id } = principal;
      if (typeof user_id !== 'string' || !user_id || typeof account_id !== 'string' || !account_id ||
          !db.prepare('SELECT 1 FROM users WHERE id=? AND account_id=? AND disabled_at IS NULL')
            .get(user_id,account_id)) return result(401,{ error:'Authentication required' });
      // Snapshot identity before any multipart or signing callback awaits.
      principal = { ...principal,user_id,account_id };
    }
    if (allowedAccountIds && !allowedAccountIds.has(principal.account_id))
      return result(404,{ error:'Not found' });
    if (mode === 'drive' && path === '/v1/cloud-drive/folders') {
      if (method === 'GET') return listFolders(principal);
      if (method === 'POST') return createFolder(body,principal);
    }
    const folder = mode === 'drive' && path.match(/^\/v1\/cloud-drive\/folders\/([^/]+)$/);
    if (folder && method === 'PATCH') return updateFolder(folder[1],body,principal);
    if (folder && method === 'DELETE') return deleteFolder(folder[1],principal);
    if (method === 'POST' && path === `${root}/uploads`)
      return begin(body,principal,headers);
    if (method === 'POST' && path === `${root}/cleanup-room`)
      return cleanupRoom(body,principal,headers);
    if (method === 'GET' && path === root)
      return list(principal,query?.get('before'),
        query?.has('folder_id') ? query.get('folder_id') : undefined);
    if (mode === 'drive') {
      const thumbnailPart = path.match(new RegExp(`^${root}/uploads/([^/]+)/thumbnail/parts/([^/]+)/sign$`));
      if (thumbnailPart && method === 'POST')
        return signOne(thumbnailPart[1],thumbnailPart[2],body,principal,headers,true);
      const thumbnailUpload = path.match(new RegExp(`^${root}/uploads/([^/]+)/thumbnail/(parts|complete)$`));
      if (thumbnailUpload?.[2] === 'parts' && method === 'GET')
        return uploadedParts(thumbnailUpload[1],principal,headers,true);
      if (thumbnailUpload?.[2] === 'complete' && method === 'POST')
        return complete(thumbnailUpload[1],principal,headers,true);
    }
    const part = path.match(new RegExp(`^${root}/uploads/([^/]+)/parts/([^/]+)/sign$`));
    if (part && method === 'POST') return signOne(part[1],part[2],body,principal,headers);
    const upload = path.match(new RegExp(`^${root}/uploads/([^/]+)(/parts|/complete)?$`));
    if (upload && upload[2] === '/parts' && method === 'GET')
      return uploadedParts(upload[1],principal,headers);
    if (upload && upload[2] === '/complete' && method === 'POST')
      return complete(upload[1],principal,headers);
    if (upload && !upload[2] && method === 'DELETE')
      return remove(upload[1],principal);
    const item = path.match(new RegExp(`^${root}/([^/]+)(/play-link|/thumbnail-link)?$`));
    if (item && item[2] === '/play-link' && method === 'GET')
      return play(item[1],principal,query,headers);
    if (item && item[2] === '/thumbnail-link' && method === 'GET')
      return thumbnail(item[1],principal);
    if (item && !item[2] && method === 'DELETE')
      return remove(item[1],principal);
    if (mode === 'drive' && item && !item[2] && method === 'PATCH')
      return updateMedia(item[1],body,principal);
    return result(404,{ error:'Not found' });
  }

  return { handle,sweep,cleanupAccount };
}

module.exports = { createCloudDriveService };
