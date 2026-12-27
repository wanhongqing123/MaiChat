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
        final StudioInbox.Device device = new StudioInbox.Device("desktop", "owned");
        Runnable refresh;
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
        String key = "item-" + seq;
        JSONObject part = new JSONObject().put("id", key).put("created", 0);
        if (state == null) part.put("kind","text").put("text",text);
        else part.put("kind","tool").put("tool","commandExecution").put("state",state).put("durationMs",seq * 100);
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
                    TextView group = find(root,"工具调用 2 次");
                    assertTrue(top(find(root,"正在检查工作区")) < top(group));
                    assertTrue(top(group) < top(find(root,"开始下一步检查")));
                    assertTrue(top(find(root,"开始下一步检查")) < top(find(root,"已拒绝 Shell")));
                    assertTrue(top(find(root,"已拒绝 Shell")) < top(find(root,"检查已结束")));
                    assertNull(find(root,"已完成 Shell"));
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
                    assertTrue(find(root,"工具调用 2 次").performClick());
                    assertNull(find(root,"步骤 2"));
                    assertNotNull(find(root,"开始下一步检查"));
                });
            } finally { host.onActivity(activity -> dialog[0].dismiss()); }
        }
    }
}
