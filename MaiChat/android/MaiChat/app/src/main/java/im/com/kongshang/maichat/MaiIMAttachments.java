package com.kongshang.maichat;

import android.graphics.BitmapFactory;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;

// Ordinary IM uses the shared SDK for ticket validation and the existing
// credential-free object transfer. Never derive a filesystem path from a peer.
final class MaiIMAttachments {
    private final RemoteIMMediaPaths paths;
    private final MaiIMAdapter.Objects objects;
    private final BooleanSupplier current;

    MaiIMAttachments(RemoteIMMediaPaths paths, MaiIMAdapter.Objects objects, BooleanSupplier current) {
        this.paths = paths;
        this.objects = objects;
        this.current = current;
    }

    private static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder(64);
        for (byte b : bytes) text.append(String.format(Locale.ROOT, "%02x", b & 255));
        return text.toString();
    }

    private String digest(File file) throws Exception {
        if (!file.isFile() || Files.isSymbolicLink(file.toPath()) || file.length() <= 0
                || file.length() > StudioFrame.MAX_FILE) throw new IOException("不支持的附件大小");
        MessageDigest hash = MessageDigest.getInstance("SHA-256");
        try (FileInputStream stream = new FileInputStream(file)) {
            byte[] buffer = new byte[65536];
            long total = 0;
            int n;
            while ((n = stream.read(buffer)) != -1) {
                total += n;
                if (!current.getAsBoolean() || total > StudioFrame.MAX_FILE) throw new IOException();
                hash.update(buffer, 0, n);
            }
        }
        return hex(hash.digest());
    }

    static String kind(RemoteIMMessage m) {
        if (m.imageAttachment() != null) return "image";
        if (m.videoAttachment() != null) return "video";
        if (m.voiceAttachment() != null) return "voice";
        if (m.fileAttachment() != null) return "file";
        return "text";
    }

    File attach(JSONObject message, RemoteIMMessage m) throws Exception {
        String kind = kind(m);
        File file;
        int seconds = -1;
        switch (kind) {
            case "image": file = new File(m.imageAttachment().localPath()); break;
            case "file": file = new File(m.fileAttachment().localPath()); break;
            case "voice":
                file = new File(m.voiceAttachment().localPath());
                seconds = m.voiceAttachment().durationSeconds();
                break;
            case "video":
                file = new File(m.videoAttachment().localPath());
                seconds = m.videoAttachment().durationSeconds();
                break;
            default: throw new IOException();
        }
        if (!file.getCanonicalFile().toPath().startsWith(paths.root().getCanonicalFile().toPath()))
            throw new IOException("附件不在聊天目录中");
        String name = m.fileAttachment() == null ? file.getName() : m.fileAttachment().fileName();
        if (file.length() > StudioFrame.limit(kind, name)) throw new IOException("超过此类型的附件大小上限");
        JSONObject descriptor = new JSONObject().put("kind", kind).put("name", name)
            .put("size", file.length()).put("sha256", digest(file));
        if (seconds >= 0) descriptor.put("duration", seconds);
        message.put("attachment", descriptor).put("caption_above", m.captionAbove());
        return file;
    }

    private void transfer(JSONObject step, File file, boolean upload) throws Exception {
        String method = upload ? "PUT" : "GET";
        long size = step.getLong("size");
        String hash = step.getString("sha256");
        if (!method.equals(step.getString("action")) || size <= 0 || size > StudioFrame.MAX_FILE
                || !hash.matches("[a-f0-9]{64}") || !current.getAsBoolean()) throw new IOException();
        JSONObject headers = new JSONObject();
        if (upload) {
            if (file.length() != size || !hash.equals(digest(file))) throw new IOException();
            headers.put("Content-Type", "application/octet-stream").put("Content-Length", Long.toString(size))
                .put("x-oss-forbid-overwrite", "true");
        }
        JSONObject request = new JSONObject().put("method", method).put("url", step.getString("url"))
            .put("size", size).put("headers", headers);
        int status = objects.transfer(request, file, current);
        if (!current.getAsBoolean() || status < 200 || status >= 300 || file.length() != size
                || !hash.equals(digest(file))) throw new IOException("附件未完整传输");
    }

    void upload(JSONObject step, File file) throws Exception { transfer(step, file, true); }

    RemoteIMMessage incoming(JSONObject item, JSONObject step, String owner, String sender) throws Exception {
        JSONObject info = item.getJSONObject("attachment");
        String kind = item.getString("kind"), id = item.getString("id"), name = info.getString("name");
        if (!kind.equals(info.getString("kind")) || !"GET".equals(step.getString("action"))
                || !info.getString("sha256").equals(step.getString("sha256"))
                || info.getLong("size") != step.getLong("size") || !current.getAsBoolean()) throw new IOException();
        String folder;
        switch (kind) {
            case "image": folder = RemoteIMMediaPaths.IMAGES; break;
            case "file": folder = RemoteIMMediaPaths.FILES; break;
            case "voice": folder = RemoteIMMediaPaths.VOICES; break;
            case "video": folder = RemoteIMMediaPaths.VIDEOS; break;
            default: throw new IOException();
        }
        String suffix = name.substring(name.lastIndexOf('.') + 1).toLowerCase(Locale.ROOT);
        if (name.lastIndexOf('.') < 0 || !suffix.matches("[a-z0-9]{1,10}")) suffix = "bin";
        String identity = new JSONArray().put(owner).put(sender).put(id).put(info.getString("sha256")).toString();
        String stem = "maiim-" + hex(MessageDigest.getInstance("SHA-256").digest(identity.getBytes(StandardCharsets.UTF_8)));
        File directory = paths.directory(RemoteIMMediaPaths.INCOMING, folder);
        File target = new File(directory, stem + "." + suffix);
        // Replayed deliveries can reuse only a verified original. Partial files
        // stay private until the bytes, digest and login are all confirmed.
        if (!target.isFile() || target.length() != info.getLong("size")
                || !info.getString("sha256").equals(digest(target))) {
            File temp = File.createTempFile("receive-", ".part", directory);
            try {
                transfer(step, temp, false);
                if (!current.getAsBoolean()) throw new IOException();
                Files.move(temp.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } finally { Files.deleteIfExists(temp.toPath()); }
        }
        String path = target.getAbsolutePath();
        RemoteIMImageAttachment image = null;
        RemoteIMFileAttachment file = null;
        RemoteIMVoiceAttachment voice = null;
        RemoteIMVideoAttachment video = null;
        String preview;
        switch (kind) {
            case "image":
                BitmapFactory.Options options = new BitmapFactory.Options();
                options.inJustDecodeBounds = true;
                BitmapFactory.decodeFile(path, options);
                if (options.outWidth <= 0 || options.outHeight <= 0) throw new IOException();
                image = new RemoteIMImageAttachment(path, options.outWidth, options.outHeight, target.length());
                preview = "[图片消息] " + name;
                break;
            case "file":
                String mime = java.net.URLConnection.guessContentTypeFromName(name);
                file = new RemoteIMFileAttachment(path, name, mime == null ? "application/octet-stream" : mime, target.length());
                preview = "[文件消息] " + name;
                break;
            case "voice":
                voice = new RemoteIMVoiceAttachment(path, info.getInt("duration"));
                preview = "[语音消息]";
                break;
            default:
                video = new RemoteIMMediaStore(paths).prepareIncomingVideo(target, stem);
                preview = "[视频消息]";
        }
        String caption = item.getString("content");
        RemoteIMMessage result = new RemoteIMMessage(null, id, sender, owner,
            caption.isEmpty() ? preview : caption, RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
            item.getLong("created"), image, voice, file, video, RemoteIMOrigin.HUMAN);
        result.setCaptionAbove(!caption.isEmpty() && item.optBoolean("caption_above"));
        return result;
    }
}
