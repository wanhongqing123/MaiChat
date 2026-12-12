package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.IOException;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.Test;

public final class MaiAccountModelKeyCacheTest {
    private static MaiChatAuthClient.AccountModelKeys keys(String suffix) {
        return new MaiChatAuthClient.AccountModelKeys("owned-glm-" + suffix, "owned-deepseek-" + suffix,
            "owned-minimax-" + suffix, "owned-openrouter-" + suffix, "owned-openai-" + suffix);
    }
    @Test public void bothBackendsShareOneAcquisitionAndNeverSubstituteProviders() throws Exception {
        MaiAccountModelKeyCache cache = new MaiAccountModelKeyCache();
        AtomicInteger loads = new AtomicInteger();
        cache.acquire("owned-account", 7, false, () -> true, () -> { loads.incrementAndGet(); return keys("first"); });
        cache.acquire("owned-account", 7, false, () -> true, () -> { loads.incrementAndGet(); return keys("second"); });
        assertEquals(1, loads.get());
        assertEquals("owned-glm-first", cache.peek("owned-account", 7, "glm", () -> true));
        assertEquals("owned-openai-first", cache.peek("owned-account", 7, "openai", () -> true));
        assertEquals("", cache.peek("owned-account", 7, "unknown", () -> true));
    }
    @Test public void failedForcedRefreshCannotFallbackToPreviouslyAcquiredKey() throws Exception {
        MaiAccountModelKeyCache cache = new MaiAccountModelKeyCache();
        cache.acquire("owned-account", 7, false, () -> true, () -> keys("first"));
        assertThrows(IOException.class, () -> cache.acquire("owned-account", 7, true, () -> true,
            () -> { throw new IOException("owned refresh rejected"); }));
        assertEquals("", cache.peek("owned-account", 7, "glm", () -> true));
    }
    @Test public void accountRevokedDuringAcquisitionPublishesNoCredential() throws Exception {
        MaiAccountModelKeyCache cache = new MaiAccountModelKeyCache();
        AtomicBoolean live = new AtomicBoolean(true);
        assertThrows(IOException.class, () -> cache.acquire("owned-account", 7, false, live::get,
            () -> { live.set(false); return keys("stale"); }));
        assertEquals("", cache.peek("owned-account", 7, "glm", () -> true));
    }
    @Test public void sameAccountReloginDoesNotAdoptTheOldGeneration() throws Exception {
        MaiAccountModelKeyCache cache = new MaiAccountModelKeyCache();
        cache.acquire("owned-account", 7, false, () -> true, () -> keys("old"));
        assertEquals("", cache.peek("owned-account", 8, "glm", () -> true));
        cache.acquire("owned-account", 8, false, () -> true, () -> keys("new"));
        assertEquals("owned-glm-new", cache.peek("owned-account", 8, "glm", () -> true));
        assertEquals("", cache.peek("owned-account", 7, "glm", () -> false));
    }
    @Test public void explicitClearDuringAcquisitionCannotBeUndoneByItsLateResult() throws Exception {
        MaiAccountModelKeyCache cache = new MaiAccountModelKeyCache();
        assertThrows(IOException.class, () -> cache.acquire("owned-account", 7, false, () -> true,
            () -> { cache.clear(); return keys("late"); }));
        assertEquals("", cache.peek("owned-account", 7, "glm", () -> true));
    }
}
