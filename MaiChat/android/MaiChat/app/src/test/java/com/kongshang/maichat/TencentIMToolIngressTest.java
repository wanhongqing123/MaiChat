// 文件作用：SDK custom 字节只送只读工具入口，不能触发普通消息、元数据写入或 Agent admission。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import com.tencent.imsdk.v2.*;
import java.lang.reflect.*;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.*;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class TencentIMToolIngressTest {
    @Test public void customToolDataKeepsRawBytesAndCapturedSdkLoginIdentity() throws Exception {
        AtomicInteger ordinary = new AtomicInteger(), persistence = new AtomicInteger();
        AtomicReference<Object[]> received = new AtomicReference<>();
        TencentIMClient.Listener listener = (TencentIMClient.Listener) Proxy.newProxyInstance(
            TencentIMClient.Listener.class.getClassLoader(), new Class<?>[]{TencentIMClient.Listener.class}, (p,m,args) -> {
                // Java proxies do not inherit the default ordinary-routing predicate.
                if (m.getName().equals("acceptsOrdinary")) return true;
                if (m.getName().equals("onIncomingToolFrame")) received.set(args);
                if (m.getName().equals("onIncomingMessage")) ordinary.incrementAndGet();
                if (m.getName().equals("persistRawMetadata")) persistence.incrementAndGet();
                if (m.getName().equals("captureToolFrameGuard")) return (java.util.function.BooleanSupplier) () -> true;
                return null;
            });
        Context context = ApplicationProvider.getApplicationContext();
        TencentIMClient client = new TencentIMClient(context, listener);
        try {
            field(client, "currentUserId", "owner"); field(client, "initializedSdkAppId", Integer.valueOf(123));
            byte[] raw = "{\"namespace\":\"multi-ai-code-tool\"}".getBytes(StandardCharsets.UTF_8);
            client.handleIncomingMessage(new CustomMessage(raw));
            assertNotNull("Custom tool frames require the dedicated callback", received.get());
            RemoteIMIngress.Scope scope = (RemoteIMIngress.Scope) received.get()[0];
            assertEquals(123, scope.sdkAppId); assertEquals("owner", scope.ownerId);
            assertEquals("peer", received.get()[1]); assertArrayEquals(raw, (byte[]) received.get()[2]);
            assertEquals("sdk-tool", received.get()[3]); assertEquals(0, ordinary.get());
            assertEquals(0, persistence.get());
        } finally { client.destroy(); }
    }

    @Test public void clearedPeerGuardDropsCustomAlreadyWaitingInSdkQueue() throws Exception {
        AtomicBoolean current = new AtomicBoolean(true);
        AtomicInteger captured = new AtomicInteger(), delivered = new AtomicInteger();
        TencentIMClient.Listener listener = (TencentIMClient.Listener) Proxy.newProxyInstance(
            TencentIMClient.Listener.class.getClassLoader(), new Class<?>[]{TencentIMClient.Listener.class}, (p,m,args) -> {
                // Java proxies do not inherit the default ordinary-routing predicate.
                if (m.getName().equals("acceptsOrdinary")) return true;
                if (m.getName().equals("captureToolFrameGuard")) { captured.incrementAndGet(); return (java.util.function.BooleanSupplier) current::get; }
                if (m.getName().equals("onIncomingToolFrame")) delivered.incrementAndGet();
                return null;
            });
        TencentIMClient client = new TencentIMClient(ApplicationProvider.getApplicationContext(), listener);
        java.util.concurrent.CountDownLatch blocked = new java.util.concurrent.CountDownLatch(1),
            resume = new java.util.concurrent.CountDownLatch(1), drained = new java.util.concurrent.CountDownLatch(1);
        try {
            field(client, "currentUserId", "owner"); field(client, "initializedSdkAppId", Integer.valueOf(123));
            Field queueField = TencentIMClient.class.getDeclaredField("sdkHandler"); queueField.setAccessible(true);
            android.os.Handler queue = (android.os.Handler) queueField.get(client);
            queue.post(() -> { blocked.countDown(); try { resume.await(3, java.util.concurrent.TimeUnit.SECONDS); }
                catch (InterruptedException failure) { Thread.currentThread().interrupt(); } });
            assertTrue(blocked.await(3, java.util.concurrent.TimeUnit.SECONDS));
            Field callback = TencentIMClient.class.getDeclaredField("messageListener"); callback.setAccessible(true);
            ((V2TIMAdvancedMsgListener) callback.get(client)).onRecvNewMessage(new CustomMessage("{}".getBytes(StandardCharsets.UTF_8)));
            assertEquals("The raw SDK callback must capture the host revocation boundary before posting", 1, captured.get());
            current.set(false); resume.countDown(); queue.post(drained::countDown);
            assertTrue(drained.await(3, java.util.concurrent.TimeUnit.SECONDS));
            assertEquals(0, delivered.get());
        } finally { resume.countDown(); client.destroy(); }
    }

    @Test public void earliestGuardSurvivesClearDuringCustomDataDecode() throws Exception {
        AtomicInteger epoch = new AtomicInteger(), delivered = new AtomicInteger();
        TencentIMClient.Listener listener = (TencentIMClient.Listener) Proxy.newProxyInstance(
            TencentIMClient.Listener.class.getClassLoader(), new Class<?>[]{TencentIMClient.Listener.class}, (p,m,args) -> {
                // Java proxies do not inherit the default ordinary-routing predicate.
                if (m.getName().equals("acceptsOrdinary")) return true;
                if (m.getName().equals("captureToolFrameGuard")) {
                    int captured = epoch.get(); return (java.util.function.BooleanSupplier) () -> epoch.get() == captured;
                }
                if (m.getName().equals("onIncomingToolFrame")) {
                    // 模拟控制器在回调线程再次捕获当前代际；它不能替代 SDK 最初捕获的旧边界。
                    int fresh = epoch.get();
                    java.util.function.BooleanSupplier earliest = args.length == 6
                        ? (java.util.function.BooleanSupplier) args[5] : () -> true;
                    if (earliest.getAsBoolean() && epoch.get() == fresh) delivered.incrementAndGet();
                }
                return null;
            });
        TencentIMClient client = new TencentIMClient(ApplicationProvider.getApplicationContext(), listener);
        java.util.concurrent.CountDownLatch decoding = new java.util.concurrent.CountDownLatch(1),
            resume = new java.util.concurrent.CountDownLatch(1), drained = new java.util.concurrent.CountDownLatch(1);
        try {
            field(client, "currentUserId", "owner"); field(client, "initializedSdkAppId", Integer.valueOf(123));
            CustomMessage message = new CustomMessage("{}".getBytes(StandardCharsets.UTF_8), () -> {
                decoding.countDown(); try { resume.await(3, java.util.concurrent.TimeUnit.SECONDS); }
                catch (InterruptedException failure) { Thread.currentThread().interrupt(); }
            });
            Field callback = TencentIMClient.class.getDeclaredField("messageListener"); callback.setAccessible(true);
            ((V2TIMAdvancedMsgListener) callback.get(client)).onRecvNewMessage(message);
            assertTrue(decoding.await(3, java.util.concurrent.TimeUnit.SECONDS));
            epoch.incrementAndGet(); resume.countDown();
            Field queueField = TencentIMClient.class.getDeclaredField("sdkHandler"); queueField.setAccessible(true);
            ((android.os.Handler) queueField.get(client)).post(drained::countDown);
            assertTrue(drained.await(3, java.util.concurrent.TimeUnit.SECONDS));
            assertEquals("The earliest boundary must remain attached after raw decoding", 0, delivered.get());
        } finally { resume.countDown(); client.destroy(); }
    }
    private void field(Object target, String name, Object value) throws Exception {
        Field field = target.getClass().getDeclaredField(name); field.setAccessible(true); field.set(target, value);
    }
    private static final class CustomMessage extends V2TIMMessage {
        final byte[] raw;
        final Runnable beforeData;
        CustomMessage(byte[] raw) { this(raw, () -> {}); }
        CustomMessage(byte[] raw, Runnable beforeData) { this.raw = raw; this.beforeData = beforeData; }
        @Override public int getElemType() { return V2TIM_ELEM_TYPE_CUSTOM; }
        @Override public V2TIMCustomElem getCustomElem() { return new V2TIMCustomElem() { @Override public byte[] getData() { beforeData.run(); return raw; } }; }
        @Override public String getSender() { return "peer"; }
        @Override public String getUserID() { return "peer"; }
        @Override public String getGroupID() { return ""; }
        @Override public String getMsgID() { return "sdk-tool"; }
        @Override public long getTimestamp() { return 123; }
        @Override public boolean isSelf() { return false; }
    }
}
