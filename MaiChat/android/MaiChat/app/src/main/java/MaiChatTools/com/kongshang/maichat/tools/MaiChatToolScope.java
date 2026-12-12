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

    default boolean identityMatches(String owner, long generation) {
        return isCurrent() && !userId().isEmpty() && userId().equals(owner) && authGeneration() == generation;
    }
    default boolean matches(String owner, long generation, String root, String session) {
        if (!identityMatches(owner, generation) || !sessionId().equals(session)) return false;
        try { return workspace().getCanonicalFile().equals(new File(root).getCanonicalFile()); }
        catch (Exception unavailable) { return false; }
    }
}
