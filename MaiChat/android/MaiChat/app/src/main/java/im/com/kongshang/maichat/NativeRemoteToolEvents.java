package com.kongshang.maichat;

import java.nio.charset.StandardCharsets;
import org.json.JSONObject;

/**
 * Synchronous Android adapter for the shared read-only remote tool event reducer.
 * Each instance owns independent aggregation state. Calls and close are serialized;
 * closing is idempotent and later calls return Invalid without invoking native code.
 * No Agent, IM SDK, model, tool execution, or background thread is involved here.
 */
public final class NativeRemoteToolEvents implements AutoCloseable {
    /** Only Updated carries the shared core's canonical card JSON. */
    public static final class Result {
        public final String status;
        public final String cardKey;
        public final String cardJson;
        public final boolean isNewCard;

        /** Public so a host coordinator can inject a fake reducer in JVM tests. */
        public Result(String status, String cardKey, String cardJson, boolean isNewCard) {
            this.status = status;
            this.cardKey = cardKey;
            this.cardJson = cardJson;
            this.isNewCard = isNewCard;
        }

        public boolean updated() { return "Updated".equals(status); }
    }

    // Loading only when an engine is constructed keeps Result usable in pure JVM tests.
    private static final class Library {
        static { System.loadLibrary("maichat_agent"); }
        static void load() {}
    }

    private long handle;

    public NativeRemoteToolEvents() {
        Library.load();
        handle = nativeCreate();
        if (handle == 0) throw new IllegalStateException("Cannot create remote tool event reducer");
    }

    /** raw is the original custom-message UTF-8 payload, never a rendered message body. */
    public synchronized Result processFrame(String scope, String peer, byte[] raw, long nowMs) {
        if (handle == 0 || scope == null || peer == null || raw == null) return invalid();
        return decode(nativeProcessFrame(handle, utf8(scope), utf8(peer), raw, nowMs));
    }

    /** Restores a canonical card for the same account scope and peer only. */
    public synchronized Result restoreCard(String scope, String peer, String json) {
        if (handle == 0 || scope == null || peer == null || json == null) return invalid();
        return decode(nativeRestoreCard(handle, utf8(scope), utf8(peer), utf8(json)));
    }

    public synchronized void clear() {
        if (handle != 0) nativeClear(handle);
    }

    @Override public synchronized void close() {
        long previous = handle;
        handle = 0;
        if (previous != 0) nativeDestroy(previous);
    }

    private static byte[] utf8(String value) { return value.getBytes(StandardCharsets.UTF_8); }

    private static Result invalid() { return new Result("Invalid", "", null, false); }

    private static Result decode(byte[] bytes) {
        if (bytes == null) return invalid();
        try {
            JSONObject result = new JSONObject(new String(bytes, StandardCharsets.UTF_8));
            String status = result.getString("status");
            boolean updated = "Updated".equals(status);
            return new Result(status, result.optString("cardKey", ""),
                    updated ? result.getString("cardJson") : null,
                    updated && result.optBoolean("isNewCard", false));
        } catch (Exception ignored) {
            return invalid();
        }
    }

    static JSONObject commandPage(String database,String key,String field,JSONObject page) {
        try {
            Library.load();
            byte[] result = nativeCommandPage(utf8(database),utf8(key),utf8(field),
                page == null ? null : utf8(page.toString()));
            return result == null ? null : new JSONObject(new String(result, StandardCharsets.UTF_8));
        } catch (Exception | LinkageError unavailable) { return null; }
    }
    private static native byte[] nativeCommandPage(byte[] database,byte[] key,byte[] field,byte[] page);
    private static native long nativeCreate();
    private static native byte[] nativeProcessFrame(long handle, byte[] scope, byte[] peer,
            byte[] raw, long nowMs);
    private static native byte[] nativeRestoreCard(long handle, byte[] scope, byte[] peer, byte[] json);
    private static native void nativeClear(long handle);
    private static native void nativeDestroy(long handle);
}
