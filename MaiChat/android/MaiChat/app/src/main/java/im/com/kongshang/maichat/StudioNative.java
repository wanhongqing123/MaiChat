package com.kongshang.maichat;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import org.json.JSONObject;

// One native client per authenticated roster. Only poll results are consumed;
// no second native listener can deliver the same transaction to Android.
final class StudioNative implements AutoCloseable {
    static final int UNSUPPORTED = 0, TENCENT = 1, MAIIM = 2;
    private long handle;

    static int startupRoute(String preference) {
        try {
            System.loadLibrary("maichat_maiim");
            return nativeStartupRoute(preference.getBytes(StandardCharsets.UTF_8));
        } catch (LinkageError unavailable) {
            return UNSUPPORTED;
        }
    }
    private static native int nativeStartupRoute(byte[] preference);

    static JSONObject chatStep(JSONObject step) throws Exception {
        byte[] result = nativeChatStep(step.toString().getBytes(StandardCharsets.UTF_8));
        if (result == null) throw new IOException("不支持的普通消息操作");
        return new JSONObject(new String(result, StandardCharsets.UTF_8));
    }
    private static native byte[] nativeChatStep(byte[] step);

    static int route(String scope, String transport, String kind, boolean legacy) {
        try {
            System.loadLibrary("maichat_maiim");
            return nativeRoute(scope.getBytes(StandardCharsets.UTF_8), transport.getBytes(StandardCharsets.UTF_8),
                kind.getBytes(StandardCharsets.UTF_8), legacy);
        } catch (LinkageError unavailable) {
            return UNSUPPORTED;
        }
    }
    private static native int nativeRoute(byte[] scope, byte[] transport, byte[] kind, boolean legacy);

    StudioNative(JSONObject config) throws IOException {
        try {
            System.loadLibrary("maichat_maiim");
            handle = nativeCreate(config.toString().getBytes(StandardCharsets.UTF_8));
        } catch (LinkageError unavailable) {
            throw new IOException("此版本不支持 MaiIM，请升级应用");
        }
        if (handle == 0) throw new IOException("MaiIM 设备授权不可用");
    }

    synchronized JSONObject call(JSONObject request) throws Exception {
        if (handle == 0) throw new IOException("会话已失效");
        byte[] response = nativeCall(handle, request.toString().getBytes(StandardCharsets.UTF_8));
        if (response == null) throw new IOException("MaiIM 请求失败");
        return new JSONObject(new String(response, StandardCharsets.UTF_8));
    }

    @Override public synchronized void close() {
        if (handle != 0) nativeDestroy(handle);
        handle = 0;
    }

    private static native long nativeCreate(byte[] config);
    private static native byte[] nativeCall(long handle, byte[] request);
    private static native void nativeDestroy(long handle);
}
