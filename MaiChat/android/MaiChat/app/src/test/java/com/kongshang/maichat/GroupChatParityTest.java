package com.kongshang.maichat;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import android.content.Context;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import androidx.test.core.app.ApplicationProvider;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.List;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class GroupChatParityTest {
    @Test public void activationPayloadMatchesIosGoldenBytesAndRejectsOtherCustomMessages() {
        byte[] iosPayload = "{\"type\":\"maichat_group_activation\",\"v\":1}"
            .getBytes(StandardCharsets.UTF_8);
        assertEquals(41,iosPayload.length);
        assertTrue(Arrays.equals(iosPayload,TencentIMClient.GROUP_ACTIVATION));
        assertTrue(TencentIMClient.isGroupActivation(iosPayload));
        assertFalse(TencentIMClient.isGroupActivation(
            "{\"v\":1,\"type\":\"maichat_group_activation\"}"
                .getBytes(StandardCharsets.UTF_8)));
        assertFalse(TencentIMClient.isGroupActivation(new byte[]{1,2,3}));
    }

    @Test public void groupCacheSeparatesAccountsAndPagesWithoutTouchingDirectChats() {
        Context context = ApplicationProvider.getApplicationContext();
        String database = "maichat-groups-robolectric.db";
        context.deleteDatabase(database);
        AndroidChatHistoryStore store = new AndroidChatHistoryStore(context,database);
        RemoteIMGroup first = new RemoteIMGroup("group-a","测试群",3,true);
        store.upsertGroup("owner-a",first);
        store.upsertGroup("owner-b",new RemoteIMGroup("group-b","另一个账号",2));
        for (int index = 1; index <= 25; index++)
            store.upsertGroupMessage("owner-a",new RemoteIMGroupMessage(
                "local-" + index,"sdk-" + index,"group-a",
                index % 2 == 0 ? "owner-a" : "friend-a", "正文 " + index,
                1000L + index,RemoteIMGroupMessage.Status.RECEIVED));
        store.upsertGroupMessage("owner-b",new RemoteIMGroupMessage(
            "foreign","sdk-foreign","group-b","friend-b","私有",9000L,
            RemoteIMGroupMessage.Status.RECEIVED));

        List<RemoteIMGroup> groups = store.loadGroups("owner-a");
        assertEquals(1,groups.size());
        assertEquals("group-a",groups.get(0).groupId());
        assertTrue(groups.get(0).pendingActivation());
        List<RemoteIMGroupMessage> recent = store.loadGroupPage("owner-a","group-a",null,null,20);
        assertEquals(20,recent.size());
        assertEquals("正文 6",recent.get(0).text());
        assertEquals("正文 25",recent.get(19).text());
        List<RemoteIMGroupMessage> earlier = store.loadGroupPage("owner-a","group-a",
            recent.get(0).createdAtMillis(),recent.get(0).id(),20);
        assertEquals(5,earlier.size());
        assertEquals("正文 1",earlier.get(0).text());
        assertEquals(1,store.loadGroupSummaries("owner-a").size());
        assertEquals("正文 25",store.loadGroupSummaries("owner-a").get(0).text());
        assertTrue(store.loadGroupPage("owner-a","group-b",null,null,20).isEmpty());

        store.replaceGroups("owner-a",List.of(first.withPendingActivation(false)));
        assertFalse(store.loadGroups("owner-a").get(0).pendingActivation());
        store.deleteGroupMessage("owner-a","local-25");
        assertEquals("正文 24",store.loadGroupSummaries("owner-a").get(0).text());
        RemoteIMGroupMessage repeated = new RemoteIMGroupMessage(null,"sdk-24","group-a",
            "owner-a","正文 24",1024L,RemoteIMGroupMessage.Status.SENT);
        assertEquals(repeated.id(),new RemoteIMGroupMessage(null,"sdk-24","group-a",
            "owner-a","正文 24",1024L,RemoteIMGroupMessage.Status.SENT).id());
        store.upsertGroupMessage("owner-a",repeated);
        store.close();
        store = new AndroidChatHistoryStore(context,database);
        store.upsertGroupMessage("owner-a",new RemoteIMGroupMessage(null,"sdk-24","group-a",
            "owner-a","正文 24",1024L,RemoteIMGroupMessage.Status.SENT));
        try (Cursor cursor = store.getReadableDatabase().rawQuery(
            "SELECT COUNT(*) FROM group_messages WHERE owner_id=? AND group_id=? AND remote_id=?",
            new String[]{"owner-a","group-a","sdk-24"})) {
            assertTrue(cursor.moveToFirst());
            assertEquals(1,cursor.getInt(0));
        }
        store.close();
        context.deleteDatabase(database);
    }

    @Test public void upgradesVersionSevenByRemovingOnlyDuplicateRemoteMessages() {
        Context context = ApplicationProvider.getApplicationContext();
        String databaseName = "maichat-groups-v7-upgrade.db";
        context.deleteDatabase(databaseName);
        SQLiteDatabase old = context.openOrCreateDatabase(databaseName,Context.MODE_PRIVATE,null);
        createVersionSevenSchema(old);
        old.execSQL("INSERT INTO contacts(owner_id,user_id,display_name,group_name) VALUES('owner','friend','Retained contact','Retained group')");
        old.execSQL("INSERT INTO contact_groups VALUES('owner','Retained group',0)");
        old.execSQL("INSERT INTO im_groups VALUES('owner','group','Retained IM group',2,0)");
        old.execSQL("INSERT INTO messages(owner_id,id,peer_id,from_id,to_id,body,direction,status,created_at,caption_above,quote_msg_id) "
            + "VALUES('owner','direct','friend','friend','owner','Retained direct message','INCOMING','RECEIVED',99,1,'quoted-source')");
        old.execSQL("INSERT INTO group_messages VALUES"
            + "('owner','old','sdk-1','group','friend','older','RECEIVED',100),"
            + "('owner','new','sdk-1','group','friend','newer','RECEIVED',100),"
            + "('owner','pending','','group','owner','pending','PENDING',101),"
            + "('owner','other-group','sdk-1','another-group','friend','Other group retained','RECEIVED',100),"
            + "('another-owner','other-owner','sdk-1','group','friend','Other owner retained','RECEIVED',100)");
        old.setVersion(7);
        old.close();
        AndroidChatHistoryStore upgraded = new AndroidChatHistoryStore(context,databaseName);
        List<RemoteIMGroupMessage> messages = upgraded.loadGroupPage("owner","group",null,null,20);
        assertEquals(2,messages.size());
        assertEquals("newer",messages.get(0).text());
        assertEquals("pending",messages.get(1).text());
        assertEquals("Other group retained",upgraded.loadGroupPage("owner","another-group",null,null,20).get(0).text());
        assertEquals("Other owner retained",upgraded.loadGroupPage("another-owner","group",null,null,20).get(0).text());
        assertEquals("Retained contact",upgraded.loadContacts("owner").get(0).displayName());
        assertEquals(List.of("Retained group"),upgraded.loadContactGroups("owner"));
        assertEquals("Retained IM group",upgraded.loadGroups("owner").get(0).name());
        try (Cursor direct = upgraded.getReadableDatabase().rawQuery(
            "SELECT body,caption_above,quote_msg_id,tool_card_json FROM messages WHERE owner_id='owner' AND id='direct'",null)) {
            assertTrue(direct.moveToFirst());
            assertEquals("Retained direct message",direct.getString(0));
            assertEquals(1,direct.getInt(1)); assertEquals("quoted-source",direct.getString(2));
            assertEquals("",direct.getString(3));
        }
        upgraded.upsertGroupMessage("owner",new RemoteIMGroupMessage(
            "third","sdk-1","group","friend","latest",100,
            RemoteIMGroupMessage.Status.RECEIVED));
        assertEquals(2,upgraded.loadGroupPage("owner","group",null,null,20).size());
        upgraded.close();
        context.deleteDatabase(databaseName);
    }

    private static void createVersionSevenSchema(SQLiteDatabase old) {
        // A real v7 store already contained direct chats and both contact/group
        // directories. Spell out that historical schema; current onCreate would
        // preinstall v8-v10 indexes/columns and stop testing the real migration.
        old.execSQL("CREATE TABLE contacts (owner_id TEXT NOT NULL,user_id TEXT NOT NULL,"
            + "display_name TEXT NOT NULL,avatar_url TEXT NOT NULL DEFAULT '',group_name TEXT NOT NULL DEFAULT '',"
            + "PRIMARY KEY(owner_id,user_id))");
        old.execSQL("CREATE TABLE contact_groups (owner_id TEXT NOT NULL,name TEXT NOT NULL,sort_order INTEGER NOT NULL,PRIMARY KEY(owner_id,name))");
        old.execSQL("CREATE TABLE messages (owner_id TEXT NOT NULL,id TEXT NOT NULL,remote_id TEXT NOT NULL DEFAULT '',"
            + "peer_id TEXT NOT NULL,from_id TEXT NOT NULL,to_id TEXT NOT NULL,body TEXT NOT NULL,"
            + "direction TEXT NOT NULL,status TEXT NOT NULL,created_at INTEGER NOT NULL,"
            + "image_path TEXT NOT NULL DEFAULT '',image_width INTEGER NOT NULL DEFAULT 0,"
            + "image_height INTEGER NOT NULL DEFAULT 0,image_size INTEGER NOT NULL DEFAULT 0,"
            + "voice_path TEXT NOT NULL DEFAULT '',voice_duration INTEGER NOT NULL DEFAULT 0,"
            + "file_path TEXT NOT NULL DEFAULT '',file_name TEXT NOT NULL DEFAULT '',file_mime TEXT NOT NULL DEFAULT '',file_size INTEGER NOT NULL DEFAULT 0,"
            + "origin TEXT NOT NULL DEFAULT 'human',video_path TEXT NOT NULL DEFAULT '',video_cover_path TEXT NOT NULL DEFAULT '',"
            + "video_duration INTEGER NOT NULL DEFAULT 0,video_width INTEGER NOT NULL DEFAULT 0,video_height INTEGER NOT NULL DEFAULT 0,video_size INTEGER NOT NULL DEFAULT 0,"
            + "approval_request_token TEXT NOT NULL DEFAULT '',approval_request_actions TEXT NOT NULL DEFAULT '',"
            + "approval_decision_token TEXT NOT NULL DEFAULT '',approval_decision_action TEXT NOT NULL DEFAULT '',caption_above INTEGER NOT NULL DEFAULT 0,"
            + "quote_msg_id TEXT NOT NULL DEFAULT '',quote_sender TEXT NOT NULL DEFAULT '',quote_digest TEXT NOT NULL DEFAULT '',quote_kind TEXT NOT NULL DEFAULT '',"
            + "PRIMARY KEY(owner_id,id))");
        old.execSQL("CREATE INDEX messages_conversation_idx ON messages(owner_id,peer_id,created_at DESC,id DESC)");
        old.execSQL("CREATE INDEX messages_remote_idx ON messages(owner_id,remote_id)");
        old.execSQL("CREATE TABLE im_groups (owner_id TEXT NOT NULL,group_id TEXT NOT NULL,name TEXT NOT NULL,"
            + "member_count INTEGER NOT NULL,pending_activation INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(owner_id,group_id))");
        old.execSQL("CREATE TABLE group_messages (owner_id TEXT NOT NULL,id TEXT NOT NULL,"
            + "remote_id TEXT NOT NULL DEFAULT '',group_id TEXT NOT NULL,sender_id TEXT NOT NULL,"
            + "body TEXT NOT NULL,status TEXT NOT NULL,created_at INTEGER NOT NULL,"
            + "PRIMARY KEY(owner_id,id))");
        old.execSQL("CREATE INDEX group_messages_order_idx ON group_messages(owner_id,group_id,created_at DESC,id DESC)");
        old.execSQL("CREATE INDEX group_messages_remote_idx ON group_messages(owner_id,group_id,remote_id)");
    }
}
