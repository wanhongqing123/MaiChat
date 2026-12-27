package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.io.File;
import java.util.List;
import java.util.UUID;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34)
public class RoomPersistenceTest {
    @org.junit.Rule public final org.junit.rules.TemporaryFolder journal = new org.junit.rules.TemporaryFolder();
    private final Context ctx = ApplicationProvider.getApplicationContext();

    @Test public void directAndGroupRecallReplaceTheOriginalAndDoNotReviveOnReplay() throws Exception {
        String name = "history-" + UUID.randomUUID() + ".db";
        File media = new File(RemoteIMMediaPaths.forApp(ctx).directory("Incoming","Voices"), "sample.aac");
        String original = media.getAbsolutePath();
        RemoteIMMessage direct = new RemoteIMMessage("local","remote","peer","owner","voice",
            RemoteIMMessage.Direction.INCOMING,RemoteIMMessage.Status.RECEIVED,19,null,
            new RemoteIMVoiceAttachment(original,7),null,null,RemoteIMOrigin.HUMAN);
        RemoteIMGroupMessage group = new RemoteIMGroupMessage("group-local","remote","g","peer",
            "voice",19,RemoteIMGroupMessage.Status.RECEIVED).withMedia(direct);
        try (AndroidChatHistoryStore db = new AndroidChatHistoryStore(ctx,name)) {
            db.insertInitialMetadata("owner",direct);
            assertTrue(db.insertIncomingGroup("owner", group));
            assertEquals(7,db.loadGroupPage("owner","g",null,null,20).get(0).media().voiceAttachment().durationSeconds());
            assertFalse(db.insertIncomingGroup("owner",group));
            assertThrows(IllegalArgumentException.class, () -> db.recallGroup("owner","g","remote","stranger",30));
            assertEquals("local",db.recallDirect("owner","peer","remote","peer",30).id());
            assertEquals("group-local",db.recallGroup("owner","g","remote","peer",30).id());
            assertFalse(db.insertInitialMetadata("owner",direct).inserted);
            assertFalse(db.insertIncomingGroup("owner",group));
        }
        try (AndroidChatHistoryStore db = new AndroidChatHistoryStore(ctx,name)) {
            List<RemoteIMGroupMessage> messages = db.loadGroupPage("owner","g",null,null,20);
            assertEquals(1,messages.size());
            assertTrue(messages.get(0).recalled());
            assertNull(messages.get(0).media());
            assertEquals(19,messages.get(0).createdAtMillis());
            RemoteIMMessage changed = db.messageWithRemoteId("owner","peer","remote");
            assertEquals("消息已撤回",changed.text());
            assertNull(changed.voiceAttachment());
            assertNull(db.messageWithRemoteId("other","peer","remote"));
        } finally { ctx.deleteDatabase(name); }
    }

    private JSONObject progress(String id, String reply, String item, int part, String body) throws Exception {
        return StudioInboxTest.frame("pc","room",id,"progress",reply,new JSONObject().put("state","commentary")
            .put("itemId",item).put("seq",1).put("part",part).put("parts",2).put("text",body).toString());
    }
    @Test public void progressJournalSurvivesRestartAndDeduplicatesWithinRequestOnly() throws Exception {
        // Robolectric includes the full method name in cacheDir. Use an owned
        // short path so the Windows SQLite implementation can open the journal.
        File base = journal.getRoot();
        String scope = "owner-pc-grant";
        JSONObject p2 = progress("second","q","step",2,"two");
        StudioFrame two = StudioFrame.decode(p2,null,false);
        try (StudioStore store = new StudioStore(base,"owner")) {
            store.open();
            assertFalse(store.committed(scope,two,false));
            store.save(scope,System.currentTimeMillis()+60000,p2,new StudioStore.Entry(two,false,null,""));
        }
        try (StudioStore store = new StudioStore(base,"owner")) {
            store.open();
            assertTrue(store.committed(scope,two,false));
            assertFalse(store.committed("new-grant",two,false));
            assertTrue(store.committed(scope,StudioFrame.decode(progress("dup","q","step",2,"two"),null,false),false));
            assertFalse(store.committed(scope,StudioFrame.decode(progress("dup","other","step",2,"two"),null,false),false));
            assertThrows(IllegalStateException.class, () -> store.committed(scope,
                StudioFrame.decode(progress("bad","q","step",2,"other body"),null,false),false));
            JSONObject p1 = progress("first","q","step",1,"one");
            store.save(scope,System.currentTimeMillis()+60000,p1,new StudioStore.Entry(StudioFrame.decode(p1,null,false),false,null,""));
            StudioCommentary collected = new StudioCommentary();
            for (StudioStore.Entry e : store.history(scope)) assertTrue(collected.add(e.frame.commentary));
            assertEquals("onetwo",collected.complete().get(0).body);
        }
    }
}
