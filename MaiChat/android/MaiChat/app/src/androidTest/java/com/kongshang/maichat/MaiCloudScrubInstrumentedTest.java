// Owned localhost TLS/Range playback through the ordinary Cloud player; no account login.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.os.SystemClock;
import android.util.Log;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.kongshang.maichat.tools.MaiVideoScrubInstrumentedTest;
import java.io.ByteArrayInputStream;
import java.io.File;
import java.lang.reflect.Field;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.security.cert.CertificateFactory;
import java.util.Base64;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicBoolean;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class MaiCloudScrubInstrumentedTest {
    private final Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();

    @Test public void pausedCloudDragAndReverseShowDecodedFramesBeforeRelease() throws Exception {
        exercise(true);
    }

    @Test public void playingCloudDragAndReverseShowDecodedFramesBeforeRelease() throws Exception {
        exercise(false);
    }

    private void exercise(boolean paused) throws Exception {
        assertTrue("Cloud fixture requires an isolated Debug application",
            BuildConfig.DEBUG && BuildConfig.APPLICATION_ID.endsWith(".isolated"));
        Context context = instrumentation.getTargetContext();
        assertEquals(BuildConfig.APPLICATION_ID, context.getPackageName());
        Bundle arguments = InstrumentationRegistry.getArguments();
        String base = argument(arguments, "ownedcloud_base");
        URI endpoint = new URI(base);
        assertTrue("Only an explicit https://localhost:<port>/auth fixture is permitted",
            "https".equals(endpoint.getScheme()) && "localhost".equals(endpoint.getHost())
                && endpoint.getPort() > 0 && endpoint.getPort() <= 65535
                && ("localhost:" + endpoint.getPort()).equals(endpoint.getRawAuthority())
                && "/auth".equals(endpoint.getRawPath()) && endpoint.getRawQuery() == null
                && endpoint.getRawFragment() == null && endpoint.getRawUserInfo() == null);
        String videoId = argument(arguments, "video_id");
        assertEquals("Fixture video ID must be a UUID", videoId,
            UUID.fromString(videoId).toString());
        byte[] certificate = Base64.getDecoder().decode(argument(arguments, "ca_b64"));
        assertTrue(certificate.length >= 512 && certificate.length <= 65536);
        assertTrue(new String(certificate, StandardCharsets.US_ASCII)
            .startsWith("-----BEGIN CERTIFICATE-----"));
        CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(certificate));

        SharedPreferences preferences = context.getSharedPreferences("maichat-phone-auth", Context.MODE_PRIVATE);
        MaiChatAuthClient auth = MaiChatAuthClient.shared(context);
        // Refuse pre-existing identity/credentials rather than clearing or adopting them.
        assertEquals("Use a fresh isolated app with no account", "", auth.accountId());
        assertFalse("A real or fixture refresh session must not be present", auth.hasSession());
        assertFalse(preferences.contains("refresh"));
        String owner = "owned-cloud-scrub-" + UUID.randomUUID();
        Activity activity = null;
        MaiCloudVod.Opening opening = null;
        MaiCloudVod.Session source = null;
        boolean seeded = false;
        try {
            activity = instrumentation.startActivitySync(new Intent(context, MainActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            final MainActivity host = (MainActivity) activity;
            awaitUnauthenticatedRestore(host);
            assertEquals("", auth.accountId());
            assertFalse(auth.hasSession());
            // Only the Cloud dialog's ownership guard needs this local field. Do not
            // log in, install any token, render a signed-in UI or reconnect IM.
            assertTrue(preferences.edit().putString("account_id", owner).commit());
            seeded = true;
            opening = new MaiCloudVod.Opening();
            source = MaiCloudVod.openBlocking(base, "local-token", certificate, "localhost",
                videoId, "mp4", opening);
            final MaiCloudVod.Session ownedSource = source;
            assertTrue(source.handle() != 0);
            assertFalse("Cloud Range playback must not create a local media copy",
                new File(source.displayPath).exists());
            instrumentation.runOnMainSync(() -> assertTrue(host.openCloudDriveVideo(ownedSource)));
            new MaiVideoScrubInstrumentedTest().assertOpenedPlayerScrub(host,
                source.displayPath, paused, true, "cloud-");
            assertFalse("The ownership field must not establish an auth session", auth.hasSession());
            instrumentation.runOnMainSync(() -> {
                try { assertTrue(field(host, "session", RemoteIMSessionController.class).requiresLogin()); }
                catch (Exception error) { throw new AssertionError(error); }
            });
            Log.i("MAICHAT_SCRUB_TEST", "ownedCloudRangeScrub=true paused=" + paused
                + " nativeVodSource=" + (source.handle() != 0) + " authSession=false");
        } finally {
            try {
                final Activity ownedActivity = activity;
                if (ownedActivity != null) {
                    instrumentation.runOnMainSync(() -> {
                        ((MainActivity) ownedActivity).commandAgentVideo("close", 0, 0, 0);
                        ownedActivity.finish();
                    });
                    instrumentation.waitForIdleSync();
                    long deadline = SystemClock.uptimeMillis() + 5000;
                    while (!ownedActivity.isDestroyed() && SystemClock.uptimeMillis() < deadline)
                        SystemClock.sleep(20);
                }
            } finally {
                try {
                    if (source != null) source.close();
                    else if (opening != null) { opening.cancel(); opening.release(); }
                } finally {
                    // Never clear other preferences or another task's identity.
                    if (seeded && owner.equals(preferences.getString("account_id", "")))
                        assertTrue(preferences.edit().remove("account_id").commit());
                }
            }
        }
    }

    private void awaitUnauthenticatedRestore(MainActivity activity) throws Exception {
        RemoteIMSessionController session = field(activity, "session", RemoteIMSessionController.class);
        AtomicBoolean restored = new AtomicBoolean();
        long deadline = SystemClock.uptimeMillis() + 10000;
        do {
            instrumentation.runOnMainSync(() -> restored.set(!session.isRestoringAccount()));
            if (restored.get()) break;
            SystemClock.sleep(20);
        } while (SystemClock.uptimeMillis() < deadline);
        assertTrue("Fresh isolated host must finish local restoration", restored.get());
        instrumentation.runOnMainSync(() -> assertTrue("Host must remain on the login state",
            session.requiresLogin()));
    }

    private static String argument(Bundle arguments, String key) {
        String value = arguments.getString(key);
        assertNotNull("Explicit owned fixture argument is required: " + key, value);
        assertFalse("Empty fixture argument: " + key, value.isEmpty());
        return value;
    }

    private static <T> T field(Object object, String name, Class<T> type) throws Exception {
        Field field = object.getClass().getDeclaredField(name);
        field.setAccessible(true);
        return type.cast(field.get(object));
    }
}
