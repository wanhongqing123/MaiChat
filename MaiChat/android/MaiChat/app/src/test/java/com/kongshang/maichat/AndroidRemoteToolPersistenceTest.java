// 文件作用：工具卡保存、账号隔离和分片恢复属于宿主 SQLite 契约；这里不替代共享归并器测试。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import androidx.test.core.app.ApplicationProvider;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.UUID;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class AndroidRemoteToolPersistenceTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";

    @Test public void groupMediaUpgradeRetainsOldTextAndRejectsUnknownTargets() throws Exception {
        try (Fixture fixture = new Fixture()) {
            SQLiteDatabase db = fixture.store.getWritableDatabase();
            db.execSQL("DROP TABLE group_messages");
            db.execSQL("CREATE TABLE group_messages(owner_id TEXT,id TEXT,body TEXT)");
            db.execSQL("INSERT INTO group_messages VALUES('owner','old','keep')");
            fixture.store.onUpgrade(db, 10, 11);
            assertThrows(IllegalStateException.class, () -> fixture.store.onUpgrade(db, 11, 999));
            try (Cursor rows = db.rawQuery("SELECT body, media_json, recalled FROM group_messages WHERE id='old'", null)) {
                assertTrue(rows.moveToFirst());
                assertEquals("keep", rows.getString(0));
                assertEquals("", rows.getString(1));
                assertEquals(0, rows.getInt(2));
            }
        }
    }

    @Test public void migrationAddsToolColumnsWithoutReplacingExistingMessages() throws Exception {
        try (Fixture fixture = new Fixture()) {
            SQLiteDatabase db = fixture.store.getWritableDatabase();
            db.execSQL("DROP TABLE messages");
            db.execSQL("CREATE TABLE messages(owner_id TEXT,id TEXT,body TEXT,created_at INTEGER)");
            db.execSQL("INSERT INTO messages VALUES('owner','existing','keep',100)");
            fixture.store.onUpgrade(db, 9, 10);
            try (Cursor rows = db.rawQuery("SELECT body FROM messages WHERE id='existing'", null)) {
                assertTrue("Migration must preserve the existing row", rows.moveToFirst());
                assertEquals("keep", rows.getString(0));
            }
            boolean card = false, scope = false;
            try (Cursor columns = db.rawQuery("PRAGMA table_info(messages)", null)) {
                while (columns.moveToNext()) {
                    card |= "tool_card_json".equals(columns.getString(1));
                    scope |= "tool_card_scope".equals(columns.getString(1));
                }
            }
            assertTrue("Tool card JSON column is required", card);
            assertTrue("Stable account scope column is required", scope);
        }
    }

    @Test public void updatesKeepOneRowOriginalTimeAndCompletionBarrierAcrossReloads() throws Exception {
        try (Fixture fixture = new Fixture()) {
            scope(fixture.store, SCOPE);
            assertTrue(flag(save(fixture.store, card(SCOPE, 0, false, 100)), "inserted"));
            assertTrue(flag(save(fixture.store, card(SCOPE, 2, true, 900)), "applied"));
            assertFalse(flag(save(fixture.store, card(SCOPE, 1, false, 700)), "applied"));
            List<RemoteIMMessage> rows = fixture.store.loadConversationPage("owner", "peer", null, null, 20).messages();
            assertEquals(1, rows.size()); assertEquals(100, rows.get(0).createdAtMillis());
            assertEquals(2, new JSONObject(rows.get(0).toolCardJson()).getInt("sequence"));
            assertEquals(SCOPE, rows.get(0).snapshot().toolCardScope());
        }
    }

    @Test public void accountScopeFiltersHistoryAndPartialFramesNeverBecomeMessages() throws Exception {
        try (Fixture fixture = new Fixture()) {
            scope(fixture.store, SCOPE);
            save(fixture.store, card(SCOPE, 0, false, 100));
            Method frames = method("persistToolFrame", String.class, String.class, String.class, byte[].class,
                String.class, long.class, long.class);
            byte[] raw = frame().getBytes(StandardCharsets.UTF_8);
            frames.invoke(fixture.store, "owner", SCOPE, "peer", raw, "sdk-part", 123L, 1000L);
            frames.invoke(fixture.store, "owner", SCOPE, "peer", raw, "sdk-part", 123L, 1001L);
            Method load = method("loadToolFrames", String.class, String.class, long.class);
            assertEquals(1, ((List<?>) load.invoke(fixture.store, "owner", SCOPE, 1001L)).size());
            assertEquals(0, ((List<?>) load.invoke(fixture.store, "owner", "other", 1001L)).size());
            assertEquals(0, ((List<?>) load.invoke(fixture.store, "owner", SCOPE, 121001L)).size());
            assertEquals(1, fixture.store.loadConversationPage("owner", "peer", null, null, 20).messages().size());
            scope(fixture.store, "[\"456\",\"owner\"]");
            assertTrue(fixture.store.loadConversationSummaries("owner").isEmpty());
            assertTrue(fixture.store.loadConversationPage("owner", "peer", null, null, 20).messages().isEmpty());
            assertTrue(fixture.store.searchMessages("owner", "tool", 20).isEmpty());
            fixture.store.deleteConversation("owner", "peer");
            assertEquals(0, ((List<?>) load.invoke(fixture.store, "owner", SCOPE, 1001L)).size());
        }
    }

    @Test public void canonicalQuoteLookupRequiresOwnerPeerAndStableScope() throws Exception {
        try (Fixture fixture = new Fixture()) {
            scope(fixture.store, SCOPE);
            RemoteIMMessage canonical = card(SCOPE, 0, false, 100);
            save(fixture.store, canonical);
            Method lookup = method("findQuotedMessage", String.class, String.class, String.class, String.class);
            assertEquals(canonical.id(), ((RemoteIMMessage) lookup.invoke(fixture.store, "owner", "peer", canonical.id(), SCOPE)).id());
            assertNull(lookup.invoke(fixture.store, "owner", "other-peer", canonical.id(), SCOPE));
            assertNull(lookup.invoke(fixture.store, "other-owner", "peer", canonical.id(), SCOPE));
            assertNull(lookup.invoke(fixture.store, "owner", "peer", canonical.id(), "other-scope"));
            RemoteIMMessage plain = new RemoteIMMessage("tool-card:ordinary-local-id", "sdk-plain", "peer", "owner", "ordinary",
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 200, null, null, null, null, RemoteIMOrigin.HUMAN);
            fixture.store.upsertMessage("owner", plain);
            assertNull(lookup.invoke(fixture.store, "owner", "peer", plain.id(), SCOPE));
            assertEquals(plain.id(), ((RemoteIMMessage) lookup.invoke(fixture.store, "owner", "peer", "sdk-plain", SCOPE)).id());
        }
    }

    private Object save(AndroidChatHistoryStore store, RemoteIMMessage card) throws Exception {
        return method("upsertToolCard", String.class, String.class, String.class, String.class, RemoteIMMessage.class)
            .invoke(store, "owner", card.toolCardScope(), "peer", "transfer", card);
    }
    private void scope(AndroidChatHistoryStore store, String scope) throws Exception {
        method("setToolScope", String.class).invoke(store, scope);
    }
    private boolean flag(Object receipt, String name) throws Exception {
        return receipt.getClass().getField(name).getBoolean(receipt);
    }
    private Method method(String name, Class<?>... arguments) {
        try { return AndroidChatHistoryStore.class.getMethod(name, arguments); }
        catch (NoSuchMethodException missing) { fail("Tool persistence API is missing: " + name); return null; }
    }
    private RemoteIMMessage card(String scope, int sequence, boolean completed, long created) throws Exception {
        String key = "tool-card:" + new org.json.JSONArray().put(scope).put("peer").put("source").put("thread").put("turn").put("item");
        JSONObject json = new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1)
            .put("scopeKey", scope).put("peerId", "peer").put("sourceSessionId", "source").put("threadId", "thread")
            .put("turnId", "turn").put("itemId", "item").put("cardKey", key).put("sequence", sequence)
            .put("completed", completed).put("title", "tool").put("output", "output " + sequence);
        RemoteIMMessage message = new RemoteIMMessage(key, "", "peer", "owner", "[tool] tool",
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, created, null, null, null, null, RemoteIMOrigin.MACHINE);
        message.setToolCard(scope, json.toString()); return message;
    }
    private String frame() throws Exception {
        return new JSONObject().put("namespace", "multi-ai-code-tool").put("version", 1).put("transferId", "partial")
            .put("sourceSessionId", "source").put("partIndex", 0).put("partCount", 2).put("data", "e30=").toString();
    }
    private static final class Fixture implements AutoCloseable {
        final Context context = ApplicationProvider.getApplicationContext();
        // Windows sqlite4java 还会追加 -journal/-wal；短文件名避免测试方法临时目录突破 MAX_PATH。
        final String name = "t-" + UUID.randomUUID().toString().substring(0, 8) + ".db";
        final AndroidChatHistoryStore store = new AndroidChatHistoryStore(context, name);
        @Override public void close() { store.close(); context.deleteDatabase(name); }
    }
}
