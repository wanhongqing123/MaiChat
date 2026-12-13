// Thin Android ownership/loading entry. The shared mobile C API owns tool
// execution, original invocation tickets and account revocation.
package com.kongshang.maichat;

import java.nio.charset.StandardCharsets;

public final class MaiAccountToolBridge {
    public interface ToolHandler { byte[] call(byte[] name, byte[] arguments, byte[] invocation); }
    private static volatile boolean loaded;
    private MaiAccountToolBridge() { }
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
    private static native long nativeCreateToolHost(ToolHandler owner);
    private static native void nativeRevokeToolHost(long id);
    private static native void nativeDestroyToolHost(long id);
    private static native boolean nativeAttachMaiAgent(long agent, long host);
    private static native boolean nativeInvocationCurrent(byte[] id);
}
