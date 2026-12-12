package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.AtomicBoolean;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = MaiAndroidCodexCredentialsTest.OwnedAuth.class)
public final class MaiAndroidCodexCredentialsTest {
    private MaiChatAuthClient auth;
    private final AtomicBoolean active = new AtomicBoolean(true);
    private MaiAndroidCodexCredentials provider;
    private static byte[] bytes(String text) { return text.getBytes(StandardCharsets.UTF_8); }
    @Before public void setUp() {
        Context context = ApplicationProvider.getApplicationContext();
        auth = new MaiChatAuthClient(context);
        ReflectionHelpers.setField(auth, "accountSessionGeneration", 7L);
        OwnedAuth.requests = 0; OwnedAuth.reject = false; OwnedAuth.duringAcquire = null;
        provider = new MaiAndroidCodexCredentials(auth, "owned-account", 7, 91, active::get);
    }
    @Test public void routesUseOnlyTheMatchingHostKeyAndSameAcquisition() throws Exception {
        assertArrayEquals(bytes("owned-glm-key"), provider.resolve(91, bytes("glm"), false));
        assertArrayEquals(bytes("owned-deepseek-key"), provider.resolve(91, bytes("deepseek"), false));
        assertEquals(1, OwnedAuth.requests);
        assertNull(AIAssistantController.initializedAccountToolOwner());
    }
    @Test public void revokedOwnerCannotStartAcquisitionOrReturnAnAlreadyCachedKey() throws Exception {
        provider.resolve(91, bytes("glm"), false);
        active.set(false);
        assertThrows(IOException.class, () -> provider.resolve(91, bytes("glm"), false));
        assertEquals(1, OwnedAuth.requests);
    }
    @Test public void sameAccountReloginAndUnknownBindingsCannotAcquire() {
        ReflectionHelpers.setField(auth, "accountSessionGeneration", 8L);
        assertThrows(IOException.class, () -> provider.resolve(91, bytes("glm"), false));
        assertThrows(IOException.class, () -> provider.resolve(91, bytes("OPENAI_API_KEY"), false));
        assertEquals(0, OwnedAuth.requests);
    }
    @Test public void logoutDuringHostAcquisitionCannotPublishToNative() {
        OwnedAuth.duringAcquire = () -> {
            ReflectionHelpers.setField(auth, "accountSessionGeneration", 8L);
        };
        assertThrows(IOException.class, () -> provider.resolve(91, bytes("glm"), false));
        assertEquals("", auth.cachedAccountModelKey("owned-account", 7, "glm"));
    }
    @Test public void failedRefreshDoesNotReturnThePreviousKey() throws Exception {
        provider.resolve(91, bytes("glm"), false);
        OwnedAuth.reject = true;
        assertThrows(IOException.class, () -> provider.resolve(91, bytes("glm"), true));
        assertEquals("", auth.cachedAccountModelKey("owned-account", 7, "glm"));
        assertEquals(2, OwnedAuth.requests);
    }
    @Implements(value = MaiChatAuthClient.class, isInAndroidSdk = false)
    public static final class OwnedAuth {
        static int requests; static boolean reject; static Runnable duringAcquire;
        @Implementation protected String accountId() { return "owned-account"; }
        @Implementation protected MaiChatAuthClient.AccountModelKeys accountModelKeys() throws Exception {
            requests++;
            if (reject) throw new IOException("owned host rejected refresh");
            if (duringAcquire != null) duringAcquire.run();
            return new MaiChatAuthClient.AccountModelKeys("owned-glm-key", "owned-deepseek-key",
                "owned-minimax-key", "owned-openrouter-key", "owned-openai-key");
        }
    }
}
