// Exercise the normal workstation dialog with deterministic incoming steps.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.app.Activity;
import android.app.Instrumentation;
import android.content.ContentResolver;
import android.content.Intent;
import android.net.Uri;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import androidx.test.core.app.ActivityScenario;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.util.Collection;
import java.util.Collections;
import java.util.function.BiConsumer;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class StudioStepRowsInstrumentedTest {
    private static final class Channel implements WorkstationChannel {
        StudioInbox.Device device = new StudioInbox.Device("desktop", "owned");
        Runnable refresh;
        final java.util.List<StudioToolDetail> requests = new java.util.ArrayList<>();
        final java.util.List<Consumer<StudioToolDetail.Result>> readers = new java.util.ArrayList<>();
        @Override public void detail(StudioToolDetail request, Consumer<StudioToolDetail.Result> done) {
            assertTrue("Legacy entries cannot request details", device.journaled());
            requests.add(request);
            readers.add(done);
        }
        void answer(int index, boolean truncated) {
            StudioToolDetail request = requests.get(index);
            try {
                JSONObject data = request.request().put("ok", true).put("command","echo owned-" + index)
                    .put("output","result-" + index).put("truncated",truncated);
                readers.get(index).accept(request.parse(new StudioPhone.Reply(200, data)));
            } catch (Exception e) { throw new AssertionError(e); }
        }
        @Override public Runnable subscribe(Runnable action) { refresh = action; return () -> refresh = null; }
        @Override public boolean current() { return true; }
        @Override public boolean current(StudioInbox.Device candidate) { return device == candidate; }
        @Override public Collection<StudioInbox.Device> devices() { return Collections.singleton(device); }
        @Override public boolean rosterRequested() { return true; }
        @Override public boolean loading() { return false; }
        @Override public String error() { return null; }
        @Override public void refresh() { refresh.run(); }
        @Override public void reading(StudioInbox.Room room) { }
        @Override public void listSessions(StudioInbox.Device device) { }
        @Override public void send(StudioInbox.Device device, StudioInbox.Room room, String body, StudioFiles file) { fail(); }
        @Override public void download(StudioInbox.Device device, StudioInbox.Shared entry) { fail(); }
        @Override public void prepareVoice(StudioInbox.Device device, File file, int seconds, Consumer<StudioFiles> done) { fail(); }
        @Override public void transfer(StudioInbox.Device device, ContentResolver resolver, Uri uri, StudioFiles file,
                boolean photo, BiConsumer<Boolean, StudioFiles> done) { fail(); }
    }

    private static void step(StudioInbox.Turn turn, int seq, String text, String state) throws Exception {
        String key = String.format(java.util.Locale.ROOT, "%064x", seq);
        JSONObject part = new JSONObject().put("id", key).put("created", 0);
        if (state == null) part.put("kind","text").put("text",text);
        else part.put("kind","tool").put("tool","commandExecution").put("state",state).put("durationMs",53);
        JSONObject row = new JSONObject().put("messageVersion",1).put("id",key).put("active",false)
            .put("seq",seq).put("created",0).put("completed",0).put("role","assistant")
            .put("sessionId",turn.input.session).put("turnId",turn.input.id).put("parts",new JSONArray().put(part));
        assertTrue(turn.commentary.add(StudioCommentary.Piece.parse(row.toString(),turn.input.session,turn.input.id)));
    }

    private static TextView find(View root, String phrase) {
        if (!root.isShown()) return null;
        if (root instanceof TextView && (((TextView)root).getText().toString().contains(phrase)
                || String.valueOf(root.getContentDescription()).contains(phrase))) return (TextView)root;
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup)root;
            for (int i = 0; i < group.getChildCount(); ++i) {
                TextView found = find(group.getChildAt(i),phrase);
                if (found != null) return found;
            }
        }
        return null;
    }

    private static int top(View view) {
        assertNotNull(view);
        int[] point = new int[2];
        view.getLocationOnScreen(point);
        return point[1];
    }

    @Test public void openRoomReplacesPlaceholderWithoutReopeningOrChangingDraft() throws Exception {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Channel channel = new Channel();
        channel.device = new StudioInbox.Device("desktop","owned","maiim","grant-a",false);
        channel.device.name = "办公室电脑";
        channel.device.listing = "pending";
        channel.device.expires = System.currentTimeMillis() + 60000;
        String id = "94368205-0b12-49f9-90e8-149f1c971904";
        StudioInbox.Room room = channel.device.room(id);
        room.draft = "保留草稿";
        room.turns.add(new StudioInbox.Turn(StudioFrame.input("desktop",id,"先收到的消息",null)));
        JSONObject entry = new JSONObject().put("deviceId","desktop").put("imUserId","owned").put("revision",2)
            .put("titles",new JSONObject().put(id,"项目周报"));
        Intent intent = new Intent(instrumentation.getTargetContext(),MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture","Owned session title").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try (ActivityScenario<MarkdownPresentationTestActivity> host = ActivityScenario.launch(intent)) {
            StudioDialog[] dialog = new StudioDialog[1];
            host.onActivity(activity -> {
                dialog[0] = new StudioDialog(activity,channel);
                dialog[0].showRoom(channel.device,room);
            });
            instrumentation.waitForIdleSync();
            try {
                host.onActivity(activity -> {
                    View root = dialog[0].getWindow().getDecorView();
                    assertNotNull(find(root,"工作站会话 · 办公室电脑"));
                    assertNull(find(root,id));
                    assertNotNull(find(root,"先收到的消息"));
                    assertNotNull(find(root,"正在加载会话…"));
                    assertNull(find(root,"请返回刷新"));
                    assertTrue(channel.device.acceptTitles(entry));
                    channel.refresh();
                });
                instrumentation.waitForIdleSync();
                host.onActivity(activity -> {
                    View root = dialog[0].getWindow().getDecorView();
                    assertNull(find(root,id));
                    assertNotNull(find(root,"项目周报 · 办公室电脑"));
                    assertNotNull(find(root,"先收到的消息"));
                    assertNotNull(find(root,"保留草稿"));
                    assertSame(room,StudioRecent.list(channel,"项目周报").get(0).room);
                    assertFalse(channel.device.sessions.containsKey(id));
                    channel.device.listing = null;
                    channel.device.sessions.put(id,"项目周报");
                    channel.refresh();
                    assertNull(find(root,"正在加载会话…"));
                    assertEquals(1,room.turns.size());
                });
            } finally { host.onActivity(activity -> dialog[0].dismiss()); }
        }
    }

    @Test public void detailRequiresOneExplicitCurrentCommandAndNeverReplays() throws Exception {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Channel channel = new Channel();
        channel.device = new StudioInbox.Device("desktop","owned","maiim","grant-a",false);
        channel.device.expires = System.currentTimeMillis() + 60000;
        channel.device.sessions.put("s","测试会话");
        StudioInbox.Room room = channel.device.room("s");
        StudioInbox.Turn turn = new StudioInbox.Turn(StudioFrame.input("desktop","s","检查工作区",null));
        room.turns.add(turn);
        step(turn,1,null,"completed");
        step(turn,2,null,"declined");
        Intent intent = new Intent(instrumentation.getTargetContext(), MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture","Owned disclosure").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try (ActivityScenario<MarkdownPresentationTestActivity> host = ActivityScenario.launch(intent)) {
            StudioDialog[] dialog = new StudioDialog[1];
            host.onActivity(activity -> {
                dialog[0] = new StudioDialog(activity,channel);
                dialog[0].showRoom(channel.device,room);
            });
            instrumentation.waitForIdleSync();
            try {
                host.onActivity(activity -> {
                    View root = dialog[0].getWindow().getDecorView();
                    assertTrue(find(root,"Shell 执行 2 次").performClick());
                    assertEquals(0,channel.requests.size());
                    assertTrue(find(root,"已完成 Shell").performClick());
                    assertEquals(String.format(java.util.Locale.ROOT, "%064x", 1),channel.requests.get(0).step.key);
                    assertTrue(find(root,"已拒绝 Shell").performClick());
                    assertEquals(String.format(java.util.Locale.ROOT, "%064x", 2),channel.requests.get(1).step.key);
                    channel.answer(0,false);
                    assertNull(find(root,"echo owned-0"));
                    channel.readers.get(1).accept(StudioToolDetail.Result.retry());
                    channel.refresh();
                    assertEquals(2,channel.requests.size());
                    assertTrue(find(root,"点击重试").performClick());
                    channel.answer(2,true);
                    TextView command = find(root,"echo owned-2");
                    assertNotNull(command);
                    assertFalse(command.isTextSelectable());
                    assertFalse(command.isLongClickable());
                    assertNotNull(find(root,"result-2"));
                    assertNotNull(find(root,"详情已截断"));
                    channel.refresh();
                    assertNotNull(find(root,"result-2"));
                    assertEquals(3,channel.requests.size());
                    assertTrue(find(root,"已拒绝 Shell").performClick());
                    assertNull(find(root,"result-2"));
                    assertTrue(find(root,"已拒绝 Shell").performClick());
                    channel.answer(3,false);
                    assertTrue(find(root,"echo owned-3").isTextSelectable());
                    assertTrue(find(root,"Shell 执行 2 次").performClick());
                    assertNull(find(root,"echo owned-3"));
                    assertTrue(find(root,"Shell 执行 2 次").performClick());
                    assertEquals(4,channel.requests.size());
                    assertNull(find(root,"echo owned-3"));
                    assertTrue(find(root,"已完成 Shell").performClick());
                    assertTrue(find(root,"已完成 Shell").performClick());
                    assertEquals(5,channel.requests.size());
                    StudioInbox.Room second = channel.device.room("other");
                    channel.device.sessions.put("other","另一个会话");
                    dialog[0].showRoom(channel.device,second);
                    channel.answer(4,false);
                    assertNull(find(root,"echo owned-4"));
                    dialog[0].showRoom(channel.device,room);
                    assertTrue(find(root,"已完成 Shell").performClick());
                    assertTrue(find(root,"已完成 Shell").performClick());
                    assertEquals(6,channel.requests.size());
                    channel.device = new StudioInbox.Device("desktop","owned","maiim","grant-b",false);
                    channel.answer(5,false);
                    assertNull(find(root,"echo owned-5"));
                });
            } finally { host.onActivity(activity -> dialog[0].dismiss()); }
        }
    }

    private static ActivityBubbleView tail(View root) {
        if (root instanceof ActivityBubbleView) return (ActivityBubbleView)root;
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup)root;
            for (int i=0; i<group.getChildCount(); i++) {
                ActivityBubbleView found = tail(group.getChildAt(i));
                if (found != null) return found;
            }
        }
        return null;
    }

    @Test public void lateReplyAndLiveTailFollowTheSecondQuestion() throws Exception {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Channel channel = new Channel();
        channel.device.expires = System.currentTimeMillis() + 60000;
        channel.device.sessions.put("s", "工作站追问");
        StudioInbox.Room room = channel.device.room("s");
        StudioInbox.Turn first = new StudioInbox.Turn(StudioFrame.input("desktop","s","第一条问题",null));
        StudioInbox.Turn second = new StudioInbox.Turn(StudioFrame.input("desktop","s","第二条追问",null));
        first.created -= 120000;
        second.created -= 60000;
        room.turns.add(first);
        room.turns.add(second);
        first.response = "第一轮答复";
        first.responseId = "late";
        first.answered = System.currentTimeMillis();
        second.phase(MessageActivityPresentation.Kind.TOOL,first.answered);
        Intent intent = new Intent(instrumentation.getTargetContext(), MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture","Owned follow-up").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try (ActivityScenario<MarkdownPresentationTestActivity> host = ActivityScenario.launch(intent)) {
            StudioDialog[] dialog = new StudioDialog[1];
            host.onActivity(activity -> {
                dialog[0] = new StudioDialog(activity, channel);
                dialog[0].showRoom(channel.device, room);
            });
            instrumentation.waitForIdleSync();
            try {
                host.onActivity(activity -> {
                    View root = dialog[0].getWindow().getDecorView();
                    assertTrue(top(find(root,"第一条问题")) < top(find(root,"第二条追问")));
                    assertTrue(top(find(root,"第二条追问")) < top(find(root,"第一轮答复")));
                    assertTrue(top(find(root,"第一轮答复")) < top(tail(root)));
                    assertTrue(tail(root).getContentDescription().toString().startsWith("正在使用工具"));
                    second.response = "完成";
                    second.responseId = "done";
                    second.answered = first.answered + 1000;
                    channel.refresh();
                    assertNull(tail(root));
                });
            } finally { host.onActivity(activity -> dialog[0].dismiss()); }
        }
    }

    @Test public void toolRowsKeepOrderAndDisclosureDuringRefresh() throws Exception {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Channel channel = new Channel();
        channel.device.expires = System.currentTimeMillis() + 60000;
        channel.device.sessions.put("s", "工作站步骤测试");
        StudioInbox.Room room = channel.device.room("s");
        StudioInbox.Turn turn = new StudioInbox.Turn(StudioFrame.input("desktop","s","检查工作区",null));
        room.turns.add(turn);
        step(turn,5,null,"declined");
        step(turn,4,"开始下一步检查",null);
        step(turn,2,null,"completed");
        step(turn,3,null,"completed");
        step(turn,1,"正在检查工作区",null);
        turn.responseId = "end";
        turn.response = "检查已结束";
        turn.answered = turn.created + 1000;
        Intent intent = new Intent(instrumentation.getTargetContext(), MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture","Owned workstation rows").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try (ActivityScenario<MarkdownPresentationTestActivity> host = ActivityScenario.launch(intent)) {
            StudioDialog[] dialog = new StudioDialog[1];
            host.onActivity(activity -> {
                dialog[0] = new StudioDialog(activity, channel);
                dialog[0].showRoom(channel.device, room);
            });
            instrumentation.waitForIdleSync();
            try {
                host.onActivity(activity -> {
                    View root = dialog[0].getWindow().getDecorView();
                    TextView group = find(root,"Shell 执行 2 次");
                    assertTrue(top(find(root,"正在检查工作区")) < top(group));
                    assertTrue(top(group) < top(find(root,"开始下一步检查")));
                    assertTrue(top(find(root,"开始下一步检查")) < top(find(root,"Shell 执行 1 次 · 已拒绝")));
                    assertTrue(top(find(root,"Shell 执行 1 次 · 已拒绝")) < top(find(root,"检查已结束")));
                    assertNull(find(root,"已完成 Shell"));
                    assertNull(find(root,"已拒绝 Shell"));
                    assertTrue(find(root,"Shell 执行 1 次 · 已拒绝").performClick());
                    assertTrue(find(root,"已拒绝 Shell").performClick());
                    assertNotNull(find(root,"步骤 5 · 53 毫秒"));
                    assertNull(find(root,"参数"));
                    assertTrue(find(root,"Shell 执行 1 次 · 已拒绝").performClick());
                    assertTrue(group.performClick());
                    assertTrue(find(root,"已完成 Shell").performClick());
                    assertNotNull(find(root,"步骤 2"));
                    channel.refresh();
                });
                instrumentation.waitForIdleSync();
                host.onActivity(activity -> {
                    View root = dialog[0].getWindow().getDecorView();
                    assertNotNull(find(root,"步骤 2"));
                    assertNull(find(root,"步骤 3"));
                    assertTrue(find(root,"Shell 执行 2 次").performClick());
                    assertNull(find(root,"步骤 2"));
                    assertNotNull(find(root,"开始下一步检查"));
                });
            } finally { host.onActivity(activity -> dialog[0].dismiss()); }
        }
    }
}
