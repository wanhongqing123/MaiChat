// Thin Android ownership/loading entry. The shared mobile C API owns backend
// execution, bounded delivery, original invocation tickets and native shutdown.
package com.kongshang.maichat;

import android.content.Context;
import java.io.File;
import java.nio.charset.StandardCharsets;

public final class MaiMobileCodexBridge {
    public interface ToolHandler { byte[] call(byte[] name, byte[] arguments, byte[] invocation); }
    public interface Credentials {
        boolean isCurrent(long generation, byte[] binding);
        byte[] resolve(long generation, byte[] binding, boolean refresh) throws Exception;
    }
    private static volatile boolean loaded;
    private MaiMobileCodexBridge() { }
    private static synchronized void load() {
        if (!loaded) { System.loadLibrary("maichat_agent"); loaded = true; }
    }
    /** Account worker only. The native host retains and finally releases the handler. */
    public static long createToolHost(ToolHandler owner) {
        if (owner == null) throw new IllegalArgumentException("Missing account tool handler");
        load(); return nativeCreateToolHost(owner);
    }
    public static void revokeToolHost(long host) { if (loaded) nativeRevokeToolHost(host); }
    public static void destroyToolHost(long host) { if (loaded) nativeDestroyToolHost(host); }
    public static boolean attachMaiAgent(long agent, long host) {
        return loaded && agent != 0 && host != 0 && nativeAttachMaiAgent(agent, host);
    }
    /** Safe on the actual UI thread immediately before an operation; never loads a library. */
    public static boolean invocationCurrent(String id) {
        return loaded && id != null && !id.isEmpty()
            && nativeInvocationCurrent(id.getBytes(StandardCharsets.UTF_8));
    }
    /** Only the installed APK's extracted library is loadable through this platform entry. */
    public static long create(Context context, long host, Credentials credentials) throws Exception {
        if (host == 0 || credentials == null) throw new IllegalArgumentException("Missing Codex account owner");
        load();
        File library = new File(context.getApplicationInfo().nativeLibraryDir, "libcodex_maichat_agent.so").getCanonicalFile();
        if (!library.isFile() || !library.canRead()) throw new IllegalStateException("请安装包含 Codex 组件的完整更新");
        return nativeCreate(host, library.getPath().getBytes(StandardCharsets.UTF_8), credentials);
    }
    public static byte[] modelCatalog() { load(); return nativeModelCatalog(); }
    public static byte[] request(long engine, byte[] command) { return nativeRequest(engine, command); }
    public static byte[] poll(long engine) { return nativePoll(engine); }
    public static void revoke(long engine) { if (loaded) nativeRevoke(engine); }
    /** Worker-only retirement. Busy requires another poll while all callback owners stay alive. */
    public static int destroy(long engine, int waitMs) { return loaded ? nativeDestroy(engine, waitMs) : 0; }

    private static native long nativeCreateToolHost(ToolHandler owner);
    private static native void nativeRevokeToolHost(long id);
    private static native void nativeDestroyToolHost(long id);
    private static native boolean nativeAttachMaiAgent(long agent, long host);
    private static native boolean nativeInvocationCurrent(byte[] id);
    private static native long nativeCreate(long host, byte[] library, Credentials owner);
    private static native byte[] nativeModelCatalog();
    private static native byte[] nativeRequest(long id, byte[] command);
    private static native byte[] nativePoll(long id);
    private static native void nativeRevoke(long id);
    private static native int nativeDestroy(long id, int waitMs);
}
