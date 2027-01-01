package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import com.tencent.imsdk.v2.V2TIMMessage;
import java.util.List;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

// No live account. Exercise SDK identity checks and the same durable rows used after a restart.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public final class TencentRecallTest {
    private static final class Row extends V2TIMMessage {
        String group = "";
        int status = V2TIM_MSG_STATUS_SEND_SUCC;
        @Override public String getMsgID() { return "remote"; }
        @Override public String getUserID() { return "peer"; }
        @Override public String getSender() { return "me"; }
        @Override public boolean isSelf() { return true; }
        @Override public String getGroupID() { return group; }
        @Override public int getStatus() { return status; }
    }

    @Test public void onlyOwnConfirmedMessageInTheOriginalConversation() {
        Row row = new Row();
        assertTrue(TencentIMClient.matchesRecall(row,"me","peer","","remote"));
        assertFalse(TencentIMClient.matchesRecall(row,"other","peer","","remote"));
        assertFalse(TencentIMClient.matchesRecall(row,"me","another","","remote"));
        assertFalse(TencentIMClient.matchesRecall(row,"me","peer","","local"));
        row.group = "room";
        assertFalse(TencentIMClient.matchesRecall(row,"me","peer","","remote"));
        assertTrue(TencentIMClient.matchesRecall(row,"me","","room","remote"));
        row.status = V2TIMMessage.V2TIM_MSG_STATUS_SEND_FAIL;
        assertFalse(TencentIMClient.matchesRecall(row,"me","","room","remote"));
    }

    @Test public void ordinaryMessageMenuDispatchesRecallForTheBoundServerId() {
        android.app.Activity activity = org.robolectric.Robolectric.buildActivity(android.app.Activity.class).setup().get();
        android.view.View anchor = new android.view.View(activity);
        activity.setContentView(anchor);
        MessagePresentation.Scope scope = new MessagePresentation.Scope("me", 1,
            MessagePresentation.Channel.GROUP_IM, "room", "", "");
        RemoteIMGroupMessage sent = new RemoteIMGroupMessage("local", "server", "room", "me", "hello",
            System.currentTimeMillis(), RemoteIMGroupMessage.Status.SENT);
        MessagePresentation value = RemoteIMMessagePresentation.projectGroup(scope, sent, "me", "Sender");
        MessagePresentation.Binding binding = new MessagePresentation.Binding(scope, value.displayRowId, value.source, 1);
        java.util.List<String> requests = new java.util.ArrayList<>();
        MessageRowActions actions = new MessageRowActions() {
            @Override public boolean current(MessagePresentation.Binding key) { return key == binding; }
            @Override public boolean ownerCurrentForWorker(MessagePresentation.Binding key) { return current(key); }
            @Override public void lifetime(MessagePresentation.Binding key, java.util.function.BooleanSupplier live) {}
            @Override public void disclosure(MessagePresentation.Binding key, String block, boolean expanded,
                                             java.util.function.Consumer<MessagePresentation> changed) {}
            @Override public void perform(MessagePresentation.Action action, MessagePresentation row,
                                          MessagePresentation.Binding key, String block) {
                assertEquals(MessagePresentation.Action.RECALL, action);
                requests.add(row.source.transportMessageId);
            }
        };
        try (MessageActionMenu menu = new MessageActionMenu(activity)) {
            MessagePresentation selected = RemoteIMMessagePresentation.withRecall(value);
            menu.show(anchor, selected, binding, "", actions);
            android.app.Dialog dialog = org.robolectric.shadows.ShadowDialog.getLatestDialog();
            android.view.ViewGroup content = dialog.findViewById(android.R.id.content);
            android.view.ViewGroup card = (android.view.ViewGroup) content.getChildAt(0);
            for (int i = 0; i < card.getChildCount(); i++) {
                android.widget.TextView option = (android.widget.TextView) card.getChildAt(i);
                if ("撤回".contentEquals(option.getText())) option.performClick();
            }
        }
        assertEquals(java.util.Collections.singletonList("server"), requests);
        assertFalse(RemoteIMMessagePresentation.withRecall(RemoteIMMessagePresentation.projectGroup(
            scope, sent.recalledCopy(), "me", "Sender")).enabled(MessagePresentation.Action.RECALL));
        assertFalse(RemoteIMMessagePresentation.withRecall(RemoteIMMessagePresentation.projectGroup(
            scope, sent, "someone-else", "Sender")).enabled(MessagePresentation.Action.RECALL));
        RemoteIMGroupMessage stale = new RemoteIMGroupMessage("a", "b", "room", "me", "hello",
            System.currentTimeMillis()-121000, RemoteIMGroupMessage.Status.SENT);
        assertFalse(RemoteIMMessagePresentation.withRecall(RemoteIMMessagePresentation.projectGroup(
            scope, stale, "me", "Sender")).enabled(MessagePresentation.Action.RECALL));
    }

    @Test public void repeatCallbackReplacesOnlyTheOriginalRowsAcrossReopen() {
        Context context = ApplicationProvider.getApplicationContext();
        String name = "recall-" + java.util.UUID.randomUUID();
        RemoteIMMessage direct = new RemoteIMMessage("peer","me","secret",RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED, 1234L, null, null);
        direct.setRemoteId("one");
        try {
            try (AndroidChatHistoryStore db = new AndroidChatHistoryStore(context,name)) {
                db.upsertMessage("me",direct);
                db.upsertGroupMessage("me", new RemoteIMGroupMessage("local","two","room","me","hello",
                    2000L,RemoteIMGroupMessage.Status.SENT));
                db.resolveRecall("other","one",(peer,group,sender,time) -> fail());
                db.resolveRecall("me","missing",(peer,group,sender,time) -> fail());
                for (int pass=0;pass<2;pass++) {
                    db.resolveRecall("me","one",(peer,group,sender,time) ->
                        db.recallDirect("me",peer,"one",sender,time));
                    db.resolveRecall("me","two",(peer,group,sender,time) ->
                        db.recallGroup("me",group,"two",sender,time));
                }
            }
            try (AndroidChatHistoryStore db = new AndroidChatHistoryStore(context,name)) {
                List<RemoteIMMessage> page = db.loadConversationPage("me","peer",null,null,10).messages();
                assertEquals(1,page.size());
                assertEquals("消息已撤回",page.get(0).text());
                assertEquals(direct.id(),page.get(0).id());
                assertEquals(1234L,page.get(0).createdAtMillis());
                List<RemoteIMGroupMessage> group = db.loadGroupPage("me","room",null,null,10);
                assertEquals(1,group.size());
                assertEquals("local",group.get(0).id());
                assertTrue(group.get(0).recalled());
            }
        } finally { context.deleteDatabase(name); }
    }
}
