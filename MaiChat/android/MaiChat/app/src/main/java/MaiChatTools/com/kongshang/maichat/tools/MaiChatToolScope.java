// Ordinary account/workspace authority captured for one native invocation.
// The concrete host checks the original live ticket; JSON/history is not a grant.
package com.kongshang.maichat.tools;

import java.io.File;

public interface MaiChatToolScope {
    String userId();
    long authGeneration();
    String sessionId();
    File workspace();
    boolean isCurrent();
    File workspaceFile(String path) throws Exception;

    // The host schedules mutations on the original UI owner and checks this
    // lease there. A plain caller already on Main can use the ordinary method.
    default <T> T effect(java.util.concurrent.Callable<T> operation) throws Exception {
        if (!isCurrent() || android.os.Looper.myLooper() != android.os.Looper.getMainLooper())
            throw new java.io.IOException("Original UI invocation is unavailable");
        return operation.call();
    }

    default boolean identityMatches(String owner, long generation) {
        return isCurrent() && !userId().isEmpty() && userId().equals(owner) && authGeneration() == generation;
    }
    default boolean matches(String owner, long generation, String root, String session) {
        if (!identityMatches(owner, generation) || !sessionId().equals(session)) return false;
        try { return workspace().getCanonicalFile().equals(new File(root).getCanonicalFile()); }
        catch (Exception unavailable) { return false; }
    }
}
