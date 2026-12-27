package com.kongshang.maichat;

import android.graphics.BitmapFactory;
import android.media.MediaMetadataRetriever;
import java.io.File;
import java.io.IOException;

// Classify imported group originals once and reuse ordinary upload and decoding.
final class GroupMedia {
    static RemoteIMMessage fromFile(RemoteIMMediaStore store, String owner, String group,
                                    File input, String name, String type) throws IOException {
        String path = input.getAbsolutePath();
        RemoteIMImageAttachment image = null;
        RemoteIMVoiceAttachment voice = null;
        RemoteIMFileAttachment file = null;
        RemoteIMVideoAttachment video = null;
        String preview;
        if (type.startsWith("image/")) {
            BitmapFactory.Options info = new BitmapFactory.Options();
            info.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(path, info);
            if (info.outWidth <= 0 || info.outHeight <= 0) throw new IOException("无效图片");
            image = new RemoteIMImageAttachment(path, info.outWidth, info.outHeight, input.length());
            preview = "[图片消息]";
        } else if (type.startsWith("video/")) {
            video = store.prepareVideo(input);
            preview = "[视频消息]";
        } else if (type.equals("audio/mp4") || type.equals("audio/aac") || type.equals("audio/x-m4a")) {
            MediaMetadataRetriever metadata = new MediaMetadataRetriever();
            try {
                metadata.setDataSource(path);
                String duration = metadata.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION);
                int millis = Integer.parseInt(duration);
                if (millis < 1) throw new IOException("无效录音");
                voice = new RemoteIMVoiceAttachment(path, Math.max(1, Math.round(millis / 1000f)));
            } finally { metadata.release(); }
            preview = "[语音消息]";
        } else {
            file = new RemoteIMFileAttachment(path, name, type, input.length());
            preview = "[文件消息] " + name;
        }
        return new RemoteIMMessage(null, "", owner, group, preview, RemoteIMMessage.Direction.OUTGOING,
            RemoteIMMessage.Status.PENDING, System.currentTimeMillis(), image, voice, file, video, RemoteIMOrigin.HUMAN);
    }
    private GroupMedia() {}
}
