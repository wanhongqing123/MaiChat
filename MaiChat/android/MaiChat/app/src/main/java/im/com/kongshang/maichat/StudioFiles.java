package com.kongshang.maichat;

import android.content.ContentResolver;
import android.database.Cursor;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Locale;
import java.util.UUID;

// The filename is display metadata only. Each original is copied into its own cache directory.
final class StudioFiles {
    final StudioFrame.Attachment info;
    final File original;

    StudioFiles(File directory, StudioFrame.Attachment info) throws IOException {
        this.info = info;
        File folder = new File(directory, UUID.randomUUID().toString());
        if (!folder.mkdirs()) throw new IOException("无法准备附件");
        original = new File(folder, info.name);
    }

    private StudioFiles(StudioFrame.Attachment info, File original) {
        this.info = info;
        this.original = original;
    }

    static StudioFiles stored(File folder, StudioFrame.Attachment info) throws IOException {
        StudioFiles local = new StudioFiles(info, new File(folder, info.name));
        local.verify();
        return local;
    }

    static StudioFiles pick(File folder, ContentResolver resolver, Uri uri, boolean photo) throws IOException {
        if (!"content".equals(uri.getScheme())) throw new IOException("请从系统文件选择器选择附件");
        String name = null;
        try (Cursor c = resolver.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(0);
        }
        String kind = photo ? "image" : "file";
        // Providers may report an unknown or stale size. Count the actual bytes while
        // copying, then assign the verified name to our own random directory.
        File temporary = new File(folder, UUID.randomUUID().toString());
        if (!temporary.mkdirs()) throw new IOException("无法准备附件");
        File pending = new File(temporary, "original");
        try {
            try (InputStream input = resolver.openInputStream(uri);
                 OutputStream output = new FileOutputStream(pending)) {
                copy(input, output);
            }
            StudioFrame.Attachment info = new StudioFrame.Attachment(name, kind, pending.length());
            StudioFiles selected = new StudioFiles(folder, info);
            try {
                java.nio.file.Files.move(pending.toPath(), selected.original.toPath());
                selected.verify();
                return selected;
            } catch (IOException | RuntimeException error) {
                selected.remove();
                throw error;
            }
        } finally {
            pending.delete();
            temporary.delete();
        }
    }

    static void copy(InputStream input, OutputStream output) throws IOException {
        if (input == null || output == null) throw new IOException("无法打开文件");
        byte[] buffer = new byte[65536];
        long size = 0;
        for (int n; (n = input.read(buffer)) != -1;) {
            size += n;
            if (size > StudioFrame.MAX_FILE) throw new IOException("附件超过 20 MiB");
            output.write(buffer, 0, n);
        }
        if (size == 0) throw new IOException("不能发送空文件");
    }

    void verify() throws IOException {
        if (!original.isFile() || original.length() != info.size
            || java.nio.file.Files.isSymbolicLink(original.toPath())) throw new IOException("附件大小或路径无效");
        if ("image".equals(info.kind)) {
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(original.getPath(), options);
            String ext = info.name.substring(info.name.lastIndexOf('.') + 1).toLowerCase(Locale.ROOT);
            if ("jpg".equals(ext)) ext = "jpeg";
            if (options.outWidth <= 0 || options.outHeight <= 0 || !("image/" + ext).equals(options.outMimeType))
                throw new IOException("图片类型与原件不符");
        }
    }

    void export(ContentResolver resolver, Uri target) throws IOException {
        verify();
        try (InputStream in = new FileInputStream(original); OutputStream out = resolver.openOutputStream(target)) {
            copy(in, out);
        }
    }

    void remove() {
        original.delete();
        original.getParentFile().delete();
    }
}
