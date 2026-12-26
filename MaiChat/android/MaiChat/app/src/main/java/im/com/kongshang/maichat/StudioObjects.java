package com.kongshang.maichat;

import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.IOException;
import java.net.URL;
import java.util.function.BooleanSupplier;
import org.json.JSONObject;

// Only consume steps already validated by the shared SDK. Account credentials
// and redirects are never used on the private object-storage connection.
final class StudioObjects {
    static int transfer(JSONObject step, File original, BooleanSupplier current) throws Exception {
        boolean put = "PUT".equals(step.getString("method"));
        int bytes = step.getInt("size");
        URL url = new URL(step.getString("url"));
        JSONObject headers = step.getJSONObject("headers");
        if (!"https".equals(url.getProtocol()) || bytes <= 0 || bytes > StudioFrame.MAX_FILE
            || (!put && (!"GET".equals(step.getString("method")) || headers.length() != 0))
            || (put && (original.length() != bytes || headers.length() != 3
                || !"true".equals(headers.getString("x-oss-forbid-overwrite"))
                || !"application/octet-stream".equals(headers.getString("Content-Type"))
                || !Integer.toString(bytes).equals(headers.getString("Content-Length")))))
            throw new IOException("附件传输参数无效");
        if (!current.getAsBoolean()) throw new IOException("设备授权失效");
        MaiChatAuthTransport.ProxyRoute proxy = MaiChatAuthTransport.selectedProxy(url);
        int mode = put ? ParcelFileDescriptor.MODE_READ_ONLY : ParcelFileDescriptor.MODE_WRITE_ONLY
            | ParcelFileDescriptor.MODE_CREATE | ParcelFileDescriptor.MODE_TRUNCATE;
        try (ParcelFileDescriptor descriptor = ParcelFileDescriptor.open(original, mode)) {
            System.loadLibrary("maichat_agent");
            int status = nativeTransfer(url.toExternalForm(), put, descriptor.getFd(), bytes,
                SystemCertificateBundle.currentPem(), proxy.type, proxy.host, proxy.port, current);
            if (!put) descriptor.getFileDescriptor().sync();
            return status;
        }
    }

    private static native int nativeTransfer(String url, boolean put, int fd, int size,
        byte[] pem, int proxyType, String proxyHost, int proxyPort, BooleanSupplier current);
}
