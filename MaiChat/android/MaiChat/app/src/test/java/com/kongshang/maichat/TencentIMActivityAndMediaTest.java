// Only explicit IM typing signals may use the activity transport.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import com.tencent.imsdk.v2.*;
import java.lang.reflect.Field;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class TencentIMActivityAndMediaTest {
    private static final String OWNER = "owner", PEER = "peer";
    private static final class Profile implements TencentIMClient.SelfProfileSdk {
        @Override public String loginUser() { return OWNER; }
        @Override public int loginStatus() { return V2TIMManager.V2TIM_STATUS_LOGINED; }
        @Override public void get(List<String> users, V2TIMValueCallback<List<V2TIMUserFullInfo>> callback) { fail("No profile read"); }
        @Override public void set(V2TIMUserFullInfo profile, V2TIMCallback callback) { fail("No profile write"); }
    }
    private static final class Transport implements TencentIMClient.ActivitySdk {
        final AtomicInteger sends = new AtomicInteger();
        final CountDownLatch sent = new CountDownLatch(1);
        volatile byte[] activity;
        @Override public V2TIMMessage createActivity(byte[] signal) {
            activity = signal.clone(); return new V2TIMMessage();
        }
        @Override public void sendActivity(V2TIMMessage message, String peer) {
            assertEquals(PEER, peer); sends.incrementAndGet(); sent.countDown();
        }
    }
    private static class Listener implements TencentIMClient.Listener {
        int incoming, updates;
        @Override public void onConnectionStateChanged(TencentIMClient.ConnectionState state, String detail) { }
        @Override public void onIncomingMessage(RemoteIMMessage message) { incoming++; }
        @Override public void onProfilesUpdated(List<RemoteIMContact> contacts) { }
        @Override public void onPresenceUpdated(Map<String, TencentIMClient.PresenceStatus> statuses) { }
        @Override public void onVideoMediaUpdated(String sender, String recipient, String id, RemoteIMVideoAttachment video) { updates++; }
    }
    private static TencentIMClient client(Transport sdk, Listener listener) throws Exception {
        Context context = ApplicationProvider.getApplicationContext();
        TencentIMClient client = new TencentIMClient(context, listener,
            (url, target, maximum, scope, complete) -> { throw new AssertionError("No download"); }, new Profile(), sdk);
        set(client, "currentUserId", OWNER); set(client, "loginAcknowledged", true);
        return client;
    }
    private static void set(Object owner, String name, Object value) throws Exception {
        Field field = owner.getClass().getDeclaredField(name); field.setAccessible(true); field.set(owner, value);
    }
    @Test public void recallCallbackKeepsIdAndExpiresWithTheLogin() throws Exception {
        java.util.List<java.util.function.BooleanSupplier> guards = new java.util.ArrayList<>();
        Listener listener = new Listener() {
            @Override public void onOrdinaryRecall(String owner, String id, java.util.function.BooleanSupplier current) {
                assertEquals(OWNER, owner);
                assertEquals("confirmed", id);
                guards.add(current);
            }
        };
        TencentIMClient client = client(new Transport(), listener);
        try {
            Field field = TencentIMClient.class.getDeclaredField("messageListener");
            field.setAccessible(true);
            V2TIMAdvancedMsgListener sdk = (V2TIMAdvancedMsgListener) field.get(client);
            sdk.onRecvMessageRevoked("confirmed");
            sdk.onRecvMessageRevoked("confirmed", null, "");
            sdk.onRecvMessageRevoked("");
            assertEquals(2, guards.size());
            assertTrue(guards.get(0).getAsBoolean());
            set(client, "currentUserId", "other");
            assertFalse(guards.get(0).getAsBoolean());
            assertFalse(guards.get(1).getAsBoolean());
        } finally { client.destroy(); }
    }

    @Test public void explicitTypingUsesTheExistingActivityWire() throws Exception {
        Transport sdk = new Transport();
        TencentIMClient client = client(sdk, new Listener());
        try {
            RemoteIMActivitySignal typing = new RemoteIMActivitySignal("owned", 7,
                RemoteIMActivitySignal.Kind.HUMAN_TYPING, true, 5000);
            client.sendActivity(PEER, typing);
            assertTrue(sdk.sent.await(3, TimeUnit.SECONDS));
            assertArrayEquals(typing.encode(), sdk.activity);
            assertEquals(1, sdk.sends.get());
        } finally { client.destroy(); }
    }

    @Test public void videoCoverAndCompletedMediaStayOnOneMessage() throws Exception {
        Transport sdk = new Transport(); Listener listener = new Listener(); TencentIMClient client = client(sdk, listener);
        try {
            java.lang.reflect.Method emit = TencentIMClient.class.getDeclaredMethod("emitVideoMessage", String.class,
                String.class, String.class, long.class, RemoteIMOrigin.class, String.class, String.class,
                int.class, int.class, int.class, long.class, String.class, boolean.class, RemoteIMQuote.class,
                boolean.class, TencentIMClient.IncomingTicket.class);
            emit.setAccessible(true);
            emit.invoke(client, "sdk-video", PEER, OWNER, 100L, RemoteIMOrigin.HUMAN, "/fixture/video.mp4", "/fixture/cover.jpg",
                2, 160, 90, 100L, "caption", false, null, true, null);
            assertEquals(1, listener.incoming); assertEquals(0, listener.updates);
            emit.invoke(client, "sdk-video", PEER, OWNER, 100L, RemoteIMOrigin.HUMAN, "/fixture/video.mp4", "/fixture/cover.jpg",
                2, 160, 90, 100L, "caption", false, null, false, null);
            assertEquals(1, listener.incoming); assertEquals(1, listener.updates);
        } finally { client.destroy(); }
    }
}
