// 文件作用：冷启动只恢复经过凭据验证的非敏感显示 scope；不据此恢复 SDK 身份、令牌或发送权限。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.lang.reflect.*;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Comparator;
import java.util.UUID;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class AndroidRemoteToolScopeCacheTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";

    @Test public void coldHistoryRestoreKeepsCardsWithoutRestoringSdkCredentials() throws Exception {
        try (Fixture fixture = new Fixture()) {
            fixture.remember("owner", SCOPE); fixture.store.upsertToolCard("owner", SCOPE, "peer", "", card());
            fixture.reopen();
            RemoteIMSessionController session = fixture.session("owner");
            ChatState restored = fixture.restore(session, "owner");
            assertEquals(SCOPE, session.toolCardScopeKey());
            assertEquals(0, session.currentSdkAppId());
            assertEquals(1, restored.messagesWith("peer").size());
            assertEquals(SCOPE, restored.messagesWith("peer").get(0).toolCardScope());
        }
    }

    @Test public void cachedScopesStayInsideOwnerAndLatestVerifiedSdk() throws Exception {
        try (Fixture fixture = new Fixture()) {
            fixture.remember("owner", SCOPE); fixture.store.upsertToolCard("owner", SCOPE, "peer", "", card());
            assertEquals("", fixture.cached("other-owner"));
            try { fixture.remember("other-owner", SCOPE); fail("A cached scope cannot name another owner"); }
            catch (InvocationTargetException rejected) { assertTrue(rejected.getCause() instanceof IllegalArgumentException); }
            RemoteIMSessionController other = fixture.session("other-owner");
            assertTrue(fixture.restore(other, "other-owner").messages().isEmpty());
            assertEquals("", other.toolCardScopeKey()); assertEquals(0, other.currentSdkAppId());
            String nextScope = "[\"456\",\"owner\"]";
            RemoteIMSessionController current = fixture.session("owner");
            ChatState old = fixture.restore(current, "owner");
            old.upsertContact(new RemoteIMContact("peer", "Peer"));
            old.setContactGroups(java.util.Collections.singletonList("friends")); old.selectPeer("peer");
            old.addRestoredMessage(new RemoteIMMessage("ordinary", "sdk-ordinary", "peer", "owner", "keep ordinary",
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 200, null, null, null, null, RemoteIMOrigin.HUMAN));
            Method verified = RemoteIMSessionController.class.getDeclaredMethod("acceptVerifiedToolCredential", MaiChatAuthClient.Credential.class);
            verified.setAccessible(true); verified.invoke(current, new MaiChatAuthClient.Credential(456, "owner", "fixture", Long.MAX_VALUE));
            assertEquals(nextScope, current.toolCardScopeKey());
            assertEquals(1, current.chatState().messages().size()); assertEquals("ordinary", current.chatState().messages().get(0).id());
            assertEquals("peer", current.chatState().selectedPeerId()); assertEquals("friends", current.chatState().contactGroups().get(0));
            fixture.remember("owner", nextScope);
            RemoteIMSessionController cold = fixture.session("owner");
            assertTrue(fixture.restore(cold, "owner").messages().isEmpty());
            assertEquals(nextScope, cold.toolCardScopeKey()); assertEquals(0, cold.currentSdkAppId());
        }
    }

    private RemoteIMMessage card() throws Exception {
        String key = "tool-card:" + new JSONArray().put(SCOPE).put("peer").put("source").put("thread").put("turn").put("call");
        JSONObject json = new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1).put("scopeKey", SCOPE)
            .put("peerId", "peer").put("sourceSessionId", "source").put("threadId", "thread").put("turnId", "turn")
            .put("itemId", "call").put("cardKey", key).put("sequence", 0).put("completed", true).put("title", "fixture");
        RemoteIMMessage card = new RemoteIMMessage(key, "", "peer", "owner", "tool", RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED, 100, null, null, null, null, RemoteIMOrigin.MACHINE);
        card.setToolCard(SCOPE, json.toString()); return card;
    }

    private static final class Fixture implements AutoCloseable {
        final Context context = ApplicationProvider.getApplicationContext();
        final String name = "t-" + UUID.randomUUID().toString().substring(0, 8) + ".db";
        final Path files = Files.createTempDirectory("scope-");
        AndroidChatHistoryStore store = new AndroidChatHistoryStore(context, name);
        Fixture() throws Exception { }
        void reopen() { store.close(); store = new AndroidChatHistoryStore(context, name); }
        void remember(String owner, String scope) throws Exception {
            method("rememberToolScope", String.class, String.class).invoke(store, owner, scope);
        }
        String cached(String owner) throws Exception { return (String) method("loadToolScope", String.class).invoke(store, owner); }
        Method method(String name, Class<?>... arguments) {
            try { return AndroidChatHistoryStore.class.getMethod(name, arguments); }
            catch (NoSuchMethodException missing) { throw new AssertionError("Verified display scope cache API is missing: " + name); }
        }
        RemoteIMSessionController session(String owner) throws Exception {
            Path root = Files.createTempDirectory(files, "session-");
            RemoteIMSessionController session = new RemoteIMSessionController(new LocalSettingsStore(root.resolve("settings").toFile()),
                new LocalChatHistoryStore(root.resolve("history").toFile()));
            session.login(owner);
            Field history = RemoteIMSessionController.class.getDeclaredField("historyStore"); history.setAccessible(true); history.set(session, store);
            return session;
        }
        ChatState restore(RemoteIMSessionController session, String owner) throws Exception {
            Method restore = RemoteIMSessionController.class.getDeclaredMethod("readProductionChatState", RemoteIMSettings.class);
            restore.setAccessible(true); ChatState restored = (ChatState) restore.invoke(session, new RemoteIMSettings(owner));
            Field state = RemoteIMSessionController.class.getDeclaredField("chatState"); state.setAccessible(true); state.set(session, restored);
            return restored;
        }
        @Override public void close() throws Exception {
            store.close(); context.deleteDatabase(name);
            try (java.util.stream.Stream<Path> paths = Files.walk(files)) {
                for (Path path : (Iterable<Path>) paths.sorted(Comparator.reverseOrder())::iterator) Files.deleteIfExists(path);
            }
        }
    }
}
