// 文件作用：真实状态发布入口的暂停/清空/恢复回归；旧 restore completion 不能把清空前的任一 peer 重新加回。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.os.Handler;
import android.os.Looper;
import java.lang.reflect.*;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.*;
import java.util.concurrent.*;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;
import org.robolectric.shadows.ShadowLooper;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
@LooperMode(LooperMode.Mode.PAUSED)
public class AndroidRemoteToolRestoreGuardTest {
    @Test public void incomingPeerCannotPublishRecoveredCardsForAnotherClearedPeer() throws Exception {
        Path root = Files.createTempDirectory("tool-ingest-restore-");
        ExecutorService worker = Executors.newSingleThreadExecutor();
        try {
            RemoteIMSessionController session = new RemoteIMSessionController(new LocalSettingsStore(root.resolve("settings").toFile()),
                new LocalChatHistoryStore(root.resolve("history").toFile()));
            session.login("owner"); session.addContact("incoming"); session.addContact("cleared"); session.addContact("kept");
            Field epochs = RemoteIMSessionController.class.getDeclaredField("peerEpochs"); epochs.setAccessible(true);
            @SuppressWarnings("unchecked") Map<String,Integer> current = (Map<String,Integer>) epochs.get(session);
            Map<String,Integer> captured = new HashMap<>(current);
            List<AndroidRemoteToolEvents.Publication> publications = Arrays.asList(
                new AndroidRemoteToolEvents.Publication(message("cleared"), false, false),
                new AndroidRemoteToolEvents.Publication(message("kept"), false, false),
                new AndroidRemoteToolEvents.Publication(message("incoming"), true, true));
            CountDownLatch loaded = new CountDownLatch(1), resume = new CountDownLatch(1), posted = new CountDownLatch(1);
            worker.execute(() -> {
                loaded.countDown();
                try { resume.await(3, TimeUnit.SECONDS); }
                catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); return; }
                new Handler(Looper.getMainLooper()).post(() -> {
                    try {
                        Method publish;
                        try {
                            publish = RemoteIMSessionController.class.getDeclaredMethod("publishToolPublications", List.class, Map.class);
                            publish.setAccessible(true); publish.invoke(session, publications, captured);
                        } catch (NoSuchMethodException oldSinglePeerPath) {
                            // RED 直接执行原 receiveToolFrame 对全量 restore 结果的逐项发布路径。
                            publish = RemoteIMSessionController.class.getDeclaredMethod("publishToolCard", AndroidRemoteToolEvents.Publication.class);
                            publish.setAccessible(true);
                            for (AndroidRemoteToolEvents.Publication publication : publications) publish.invoke(session, publication);
                        }
                    } catch (Exception failure) { throw new AssertionError(failure); }
                }); posted.countDown();
            });
            assertTrue(loaded.await(3, TimeUnit.SECONDS));
            session.clearHistory("cleared");
            resume.countDown(); assertTrue(posted.await(3, TimeUnit.SECONDS));
            ShadowLooper.idleMainLooper();
            assertTrue("Incoming peer's guard cannot authorize an old recovered peer", session.chatState().messagesWith("cleared").isEmpty());
            assertEquals(1, session.chatState().messagesWith("incoming").size());
            assertEquals(1, session.chatState().messagesWith("kept").size());
        } finally {
            worker.shutdownNow(); worker.awaitTermination(3, TimeUnit.SECONDS);
            try (java.util.stream.Stream<Path> paths = Files.walk(root)) {
                for (Path path : (Iterable<Path>) paths.sorted(Comparator.reverseOrder())::iterator) Files.deleteIfExists(path);
            }
        }
    }

    @Test public void pausedRestoreCannotReinsertClearedPeerButKeepsOtherPeer() throws Exception {
        Path root = Files.createTempDirectory("tool-restore-");
        ExecutorService worker = Executors.newSingleThreadExecutor();
        try {
            RemoteIMSessionController session = new RemoteIMSessionController(new LocalSettingsStore(root.resolve("settings").toFile()),
                new LocalChatHistoryStore(root.resolve("history").toFile()));
            session.login("owner"); session.addContact("peer"); session.addContact("other");
            Method publish;
            try { publish = RemoteIMSessionController.class.getDeclaredMethod("publishRestoredToolMessages", List.class, Map.class); }
            catch (NoSuchMethodException missing) { throw new AssertionError("Restore publication needs a captured peer-epoch boundary"); }
            publish.setAccessible(true);
            Field epochs = RemoteIMSessionController.class.getDeclaredField("peerEpochs"); epochs.setAccessible(true);
            @SuppressWarnings("unchecked") Map<String,Integer> current = (Map<String,Integer>) epochs.get(session);
            Map<String,Integer> captured = new HashMap<>(current);
            CountDownLatch loaded = new CountDownLatch(1), resume = new CountDownLatch(1), posted = new CountDownLatch(1);
            List<RemoteIMMessage> rows = Arrays.asList(message("peer"), message("other"));
            worker.execute(() -> {
                loaded.countDown();
                try { resume.await(3, TimeUnit.SECONDS); }
                catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); return; }
                new Handler(Looper.getMainLooper()).post(() -> {
                    try { publish.invoke(session, rows, captured); }
                    catch (Exception failure) { throw new AssertionError(failure); }
                }); posted.countDown();
            });
            assertTrue(loaded.await(3, TimeUnit.SECONDS));
            session.clearHistory("peer");
            resume.countDown(); assertTrue(posted.await(3, TimeUnit.SECONDS));
            ShadowLooper.idleMainLooper();
            assertTrue("Cleared peer must remain empty", session.chatState().messagesWith("peer").isEmpty());
            assertEquals(1, session.chatState().messagesWith("other").size());
        } finally {
            worker.shutdownNow(); worker.awaitTermination(3, TimeUnit.SECONDS);
            try (java.util.stream.Stream<Path> paths = Files.walk(root)) {
                for (Path path : (Iterable<Path>) paths.sorted(Comparator.reverseOrder())::iterator) Files.deleteIfExists(path);
            }
        }
    }
    private RemoteIMMessage message(String peer) {
        RemoteIMMessage message = new RemoteIMMessage("card-" + peer, "", peer, "owner", "tool",
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 100, null, null, null, null, RemoteIMOrigin.MACHINE);
        message.setToolCard("scope", "{}"); return message;
    }
}
