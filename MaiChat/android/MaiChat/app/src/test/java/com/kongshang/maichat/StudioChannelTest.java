package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.app.Activity;
import android.graphics.Bitmap;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.TextView;
import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk=34, qualifiers="w400dp-h800dp-mdpi")
public class StudioChannelTest {
    private final List<StudioFrame> sent = new ArrayList<>();
    private final List<Consumer<Boolean>> receipts = new ArrayList<>();
    private final AtomicBoolean live = new AtomicBoolean(true);
    private byte[] uploaded;
    Activity activity;
    StudioChannel channel;
    StudioDialog dialog;
    JSONObject roster;
    private int detailReads, directoryReads;
    private JSONObject directory;
    StudioInbox.Device device;

    @Before public void open() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        MaiChatTheme.configure(activity);
        MaiChatTypography.configure(activity);
        MarkdownRenderer.initialize(activity);
        roster = new JSONObject().put("app_id","maistudio").put("owner_id","account").put("human","phone")
            .put("devices",new JSONArray().put(new JSONObject().put("device_id","a").put("im_user_id","im-a")
                .put("platform","windows").put("device_name","测试电脑")
                .put("expires",System.currentTimeMillis()+60000)));
        StudioPhone phone = new StudioPhone((path,method,body)-> {
            assertEquals("auth/studio/devices",path);
            assertEquals("GET",method);
            return roster;
        }, (operation,body) -> {
            if ("directory".equals(operation)) {
                directoryReads++;
                assertEquals(0,body.length());
                return new StudioPhone.Reply(200,directory);
            }
            if ("detail".equals(operation)) {
                detailReads++;
                if ("f".repeat(64).equals(body.opt("item")))
                    return new StudioPhone.Reply(200,body.put("ok",true)
                        .put("content","@@ -3 +3 @@\n context\n-old\n+new\n+second\n").put("truncated",true));
                return new StudioPhone.Reply(200,body.put("ok",true).put("command","echo local")
                    .put("output","local").put("truncated",false));
            }
            assertEquals("roster", operation);
            return new StudioPhone.Reply(404, new JSONObject());
        });
        channel = new StudioChannel(phone,"account","phone",live::get,(login,peer,data,file,frame,allowed,done)->{
            assertTrue(allowed.getAsBoolean());
            assertEquals("phone",login);
            assertEquals("im-a",peer);
            assertFalse(channel.inbox.mock);
            if (file != null) {
                try {
                    assertTrue(data.length <= 1000);
                    JSONObject cloud = new JSONObject(new String(data, StandardCharsets.UTF_8));
                    assertEquals("multi-ai-code",cloud.getString("namespace"));
                    assertEquals(frame.id,cloud.getJSONObject("studio").getString("id"));
                    assertEquals(frame.file.name,cloud.getJSONObject("attachment").getString("name"));
                    uploaded = Files.readAllBytes(file.toPath());
                } catch (Exception failure) { throw new AssertionError(failure); }
            }
            sent.add(frame);
            receipts.add(done);
        },activity.getCacheDir(),activity.getCacheDir(),Runnable::run,(scope,provider,kind,legacy) -> {
            assertTrue(legacy);
            assertEquals("",provider);
            return StudioNative.TENCENT;
        });
    }

    @Test public void typingSurvivesRenewalAndOtherRoomTraffic() throws Exception {
        channel.refresh(); idle();
        StudioInbox.Device pc = channel.inbox.devices.get("a");
        pc.sessions.put("one", "编辑");
        pc.sessions.put("two", "其他");
        StudioInbox.Room room = pc.room("one");
        for (int i = 0; i < 40; i++) {
            StudioInbox.Turn turn = new StudioInbox.Turn(StudioFrame.input("a", "one", "已发 " + i, null));
            turn.status = "已完成";
            room.turns.add(turn);
        }
        StudioFrame other = StudioFrame.input("a", "two", "后台", null);
        pc.room("two").turns.add(new StudioInbox.Turn(other));
        dialog = new StudioDialog(activity, channel);
        dialog.showRoom(pc, room);
        idle();
        EditText editor = org.robolectric.util.ReflectionHelpers.getField(dialog, "editor");
        ViewGroup rows = org.robolectric.util.ReflectionHelpers.getField(dialog, "rows");
        assertTrue(rows.getChildCount() >= 40);
        View first = rows.getChildAt(0);
        int[] removed = {0};
        rows.setOnHierarchyChangeListener(new ViewGroup.OnHierarchyChangeListener() {
            @Override public void onChildViewAdded(View parent, View child) {}
            @Override public void onChildViewRemoved(View parent, View child) { removed[0]++; }
        });
        editor.requestFocus();
        android.view.inputmethod.InputConnection ime =
            editor.onCreateInputConnection(new android.view.inputmethod.EditorInfo());
        assertTrue(ime.setComposingText("ni", 1));
        roster.getJSONArray("devices").getJSONObject(0).put("expires", System.currentTimeMillis() + 180000);
        channel.refresh(); idle();
        int renewal = removed[0];
        receive("two", "result", "other-result", other.id, "后台回复");
        assertEquals(1, pc.room("two").unread);
        assertEquals("ni", editor.getText().toString());
        assertEquals(0, android.view.inputmethod.BaseInputConnection.getComposingSpanStart(editor.getText()));
        assertTrue(ime.commitText("你", 1));
        for (int i = 0; i < 24; ++i) assertTrue(ime.commitText("a", 1));
        assertEquals("你" + "a".repeat(24), room.draft);
        assertEquals(room.draft.length(), editor.getSelectionStart());
        assertEquals("Removed on renewal=" + renewal + ", other room=" + (removed[0] - renewal), 0, removed[0]);
        assertSame(first, rows.getChildAt(0));

        // The open room must still update. A replacement device cannot keep the old draft or rows.
        receive("one", "result", "active-result", room.turns.get(0).input.id, "当前回复");
        assertTrue(removed[0] > 0);
        assertEquals("当前回复", room.turns.get(0).response);
        assertEquals("你" + "a".repeat(24), editor.getText().toString());
        roster.getJSONArray("devices").getJSONObject(0).put("im_user_id", "im-replacement");
        channel.refresh(); idle();
        assertFalse(channel.current(pc));
        assertEquals("", editor.getText().toString());
        assertNull(first.getParent());
        assertEquals("", channel.inbox.devices.get("a").room("one").draft);
    }

    @Test public void typingWithUnrelatedHistoryRetainsProjectedTurns() throws Exception {
        JSONObject source = new JSONObject().put("deviceId","mac").put("imUserId","ms_offline")
            .put("grantId","original").put("deviceName","Studio Mac").put("platform","mac");
        JSONArray rows = new JSONArray();
        for (int i = 0; i < 1000; i++) {
            rows.put(new JSONObject(source.toString()).put("session","reading").put("position",i+1)
                .put("turnId","desktop-"+i).put("expires",200).put("created",i)
                .put("itemId","item"+i).put("seq",1).put("text","历史记录"));
        }
        JSONObject page = new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",1000).put("more",false)
            .put("now",100).put("rows",rows);
        StudioHistory history = channel.inbox.history;
        assertTrue(history.accept(page,"account","phone",channel.inbox.devices));
        StudioInbox.Device pc = history.sources.get("mac");
        StudioInbox.Room room = pc.room("reading");
        assertEquals(1000, room.history.size());
        List<StudioInbox.Turn> original = new ArrayList<>(room.history);
        JSONObject another = new JSONObject(rows.getJSONObject(0).toString()).put("session","other");
        assertTrue(history.accept(page.put("next",1001).put("rows",new JSONArray().put(another)),
            "account","phone",channel.inbox.devices));
        assertEquals(1, pc.room("other").history.size());
        int reused = 0;
        for (int i = 0; i < original.size(); ++i) if (original.get(i) == room.history.get(i)) reused++;
        assertEquals(original.size(), reused);

        // Ordered deltas append without decoding prior rows. A late row is sorted only in its room.
        StudioInbox.Turn otherTurn = pc.room("other").history.get(0);
        JSONObject extra = new JSONObject(rows.getJSONObject(0).toString())
                .put("itemId","extra").put("position",1001).put("text","最后一条");
        assertTrue(history.accept(page.put("next",1002).put("rows",new JSONArray().put(extra)),
                "account","phone",channel.inbox.devices));
        assertSame(original.get(0), room.history.get(0));
        assertEquals("最后一条", room.history.get(1000).response);
        JSONObject earlier = new JSONObject(extra.toString()).put("itemId","early").put("position",0).put("text","早到");
        assertTrue(history.accept(page.put("next",1003).put("rows",new JSONArray().put(earlier)),
                "account","phone",channel.inbox.devices));
        assertEquals("早到", room.history.get(0).response);
        assertSame(otherTurn, pc.room("other").history.get(0));
        assertFalse(history.accept(page,"account","phone",channel.inbox.devices));
        assertTrue(history.accept(page.put("now",200).put("rows",new JSONArray()),
                "account","phone",channel.inbox.devices));
        assertTrue(room.history.isEmpty());
        assertTrue(pc.room("other").history.isEmpty());
    }

    @Test public void offlineHistoryOpensFromRecentWithoutSendingOrEnablingComposer() throws Exception {
        channel.refresh();
        idle();
        JSONObject source = new JSONObject().put("deviceId","mac").put("imUserId","ms_offline")
            .put("grantId","original").put("deviceName","Studio Mac").put("platform","mac").put("persistent",true);
        JSONObject row = new JSONObject(source.toString()).put("session","room").put("position",1)
            .put("turnId","desktop-12345678-1234-4abc-8def-123456789abc").put("expires",200)
            .put("created",10).put("itemId","one").put("seq",1).put("text","电脑端公开回复已同步");
        JSONObject page = new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",1).put("more",false).put("now",100)
            .put("rows",new JSONArray().put(row));
        StudioInbox inbox = channel.inbox;
        assertTrue(inbox.history.accept(page,"account","phone",inbox.devices));
        StudioRecent recent = StudioRecent.list(channel,"").get(0);
        assertFalse(channel.current(recent.device));
        assertEquals("电脑端公开回复已同步",recent.preview);
        channel.acceptDirectory("account",new JSONObject(source.toString()).put("revision",1)
            .put("titles",new JSONObject().put("room","Mac 会话")));
        idle();
        assertEquals("Mac 会话",recent.device.displayTitle("room"));
        assertTrue(recent.device.sessions.isEmpty());
        dialog = new StudioDialog(activity,channel);
        dialog.showRoom(recent.device,recent.room);
        idle();
        assertTrue(dialog.isShowing());
        assertNotNull(find(dialog.getWindow().getDecorView(),"MaiStudio 离线，仅显示历史回复。"));
        View composer = org.robolectric.util.ReflectionHelpers.getField(dialog,"composer");
        assertEquals(View.GONE,composer.getVisibility());
        snapshot("studio-public");
        assertThrows(java.io.IOException.class, () -> channel.send(recent.device,recent.room,"blocked",null));
        assertTrue(sent.isEmpty());
        dialog.dismiss();
        dialog = new StudioDialog(activity,channel);
        dialog.showDevice(recent.device);
        idle();
        assertNotNull(find(dialog.getWindow().getDecorView(),"退出这台电脑的 MaiStudio"));
        assertTrue(sent.isEmpty());
    }

    private static void collectFiles(View view, List<StudioFileCard> cards) {
        if (view instanceof StudioFileCard) cards.add((StudioFileCard)view);
        else if (view instanceof ViewGroup) {
            ViewGroup group=(ViewGroup)view;
            for (int i=0;i<group.getChildCount();i++) collectFiles(group.getChildAt(i),cards);
        }
    }

    // Load an external test-account archive without committing identities,
    // source bodies or credentials. Only the live grant is provided by the fixture.
    @Test public void replayFileChangeHistory() throws Exception {
        String path=System.getenv("MAICHAT_FC1_HISTORY");
        org.junit.Assume.assumeTrue(path!=null && !path.isEmpty());
        JSONObject page=new JSONObject(new String(Files.readAllBytes(new java.io.File(path).toPath()),StandardCharsets.UTF_8));
        JSONArray raw=page.getJSONArray("rows");
        JSONObject first=raw.getJSONObject(0);
        StudioInbox.Device owner=new StudioInbox.Device(first.getString("deviceId"),first.getString("imUserId"),
            "maiim",first.getString("grantId"),false);
        owner.expires=System.currentTimeMillis()+60000;
        owner.name="Studio";
        owner.sessions.put(first.getString("session"),"FC1");
        owner.listing="pending";
        channel.inbox.devices.put(owner.id,owner);
        StudioHistory history=channel.inbox.history;
        assertTrue(history.accept(page,page.getString("ownerId"),page.getString("human"),channel.inbox.devices));
        StudioInbox.Room room=owner.room(first.getString("session"));
        List<StudioTimeline.Row> rows=StudioTimeline.rows(room);
        assertEquals(5,rows.size());
        java.util.Set<String> actions=new java.util.HashSet<>();
        for (int i=0;i<raw.length();i++) {
            JSONObject source=raw.getJSONObject(i);
            StudioTimeline.Row row=rows.get(i);
            if ("input".equals(source.opt("kind"))) {
                assertEquals(StudioTimeline.Kind.INPUT,row.kind);
                continue;
            }
            assertEquals(StudioTimeline.Kind.STEP,row.kind);
            assertEquals(1,row.steps.size());
            StudioCommentary.Paragraph step=row.steps.get(0);
            assertTrue(step.key.equals(source.opt("itemId")) && row.turn.turnId().equals(source.opt("turnId")));
            assertNotNull(step.tool.file);
            JSONObject file=new JSONObject(source.getString("text")).getJSONArray("parts").getJSONObject(0).getJSONObject("file");
            assertTrue(step.tool.file.same(new StudioFileChange(file)));
            assertTrue(actions.add(step.tool.file.action));
            assertNotNull(step.received);
            JSONObject detail=source.getJSONObject("detail");
            assertTrue(step.received.content.equals(detail.getString("content")));
            assertEquals(detail.getBoolean("truncated"),step.received.truncated);
        }
        assertEquals(java.util.Set.of("add","update","rename","delete"),actions);
        dialog=new StudioDialog(activity,channel);
        dialog.showRoom(owner,room);
        idle();
        View root=dialog.getWindow().getDecorView();
        assertTrue(room.openFiles.isEmpty());
        for (int i=0;i<4;i++) {
            List<StudioFileCard> cards=new ArrayList<>();
            collectFiles(root,cards);
            assertEquals(4,cards.size());
            assertEquals(1,cards.get(i).getChildCount());
            assertTrue(cards.get(i).getChildAt(0).performClick());
            idle();
            assertEquals(i+1,room.openFiles.size());
        }
        List<StudioFileCard> open=new ArrayList<>();
        collectFiles(root,open);
        assertEquals(4,open.size());
        for (StudioFileCard card:open)
            assertTrue(card.getChildAt(2).findViewWithTag("studio-source") instanceof android.widget.HorizontalScrollView);
        assertEquals(0,detailReads);
        assertTrue(sent.isEmpty());
        View list=(View)open.get(0).getParent();
        list.setBackgroundColor(0xffffffff);
        snapshot(list,"file-history",400,1800,View.MeasureSpec.AT_MOST,System.getenv("MAICHAT_STUDIO_CAPTURE"));
    }

    @Test public void fileReceipt() throws Exception {
        channel.refresh(); idle();
        StudioInbox.Device owner=new StudioInbox.Device("a","im-a","maiim","grant",false);
        owner.expires=System.currentTimeMillis()+60000;
        channel.inbox.devices.put("a",owner);
        String turn="desktop-12345678-1234-4abc-8def-123456789abc", id="f".repeat(64);
        JSONObject packet=StudioInboxTest.fileStep(turn,id,1,"App/Login.swift");
        JSONObject data=StudioInboxTest.frame("a","s","step","progress",turn,packet.toString());
        StudioStore.Entry entry=new StudioStore.Entry(StudioFrame.decode(data,null,false),false,null,"received");
        String scope=StudioStore.scope("account",owner,"test");
        try (StudioStore store=new StudioStore(activity.getCacheDir(),"phone")) {
            store.open();
            store.save(scope,owner.expires,data,entry);
        }
        channel.committed(owner,entry);
        idle();
        assertEquals(0,detailReads);
        StudioInbox.Room active=owner.room("s");
        StudioInbox.Turn published=active.fileTurn(turn);
        active.openFiles.add(turn+"/"+id);
        StudioToolDetail read=new StudioToolDetail(owner,active,published,published.commentary.complete().get(0),turn+"/"+id);
        channel.detail(read,result -> assertTrue(result.available()));
        idle();
        assertEquals(1,detailReads);
        assertTrue(sent.isEmpty());
        owner.rooms.clear();
        try (StudioStore store=new StudioStore(activity.getCacheDir(),"phone")) {
            store.open();
            channel.restore(owner,store.history(scope));
        }
        StudioInbox.Room room=owner.room("s");
        assertEquals(1,StudioTimeline.rows(room).size());
        assertNull(room.find(turn));
        StudioCommentary.Paragraph step=StudioTimeline.rows(room).get(0).steps.get(0);
        assertTrue(step.received.content.contains("+new"));
        assertTrue(step.received.truncated);
        assertEquals(1,detailReads);
        int[] taps={0};
        StudioFileCard closed=new StudioFileCard(activity,step,false,true,()->taps[0]++);
        assertEquals(1,closed.getChildCount());
        assertTrue(closed.getChildAt(0).performClick());
        StudioFileCard card=new StudioFileCard(activity,step,true,true,()->taps[0]++);
        assertTrue(card.getChildAt(0).performClick());
        assertEquals(2,taps[0]);
        assertNotNull(find(card,"App/Login.swift"));
        assertNotNull(find(card,"内容已截断"));
        assertNull(find(card,"修改"));
        assertTrue(card.getChildAt(0).getContentDescription().toString().contains("修改"));
        assertNotNull(card.findViewWithTag("studio-action-update"));
        TextView source=card.findViewWithTag("studio-code");
        assertEquals("context\nold\nnew\nsecond",source.getText().toString());
        snapshot(card,"file-card",360,800,View.MeasureSpec.AT_MOST,System.getenv("MAICHAT_STUDIO_CAPTURE"));

        // Use real protocol fields for a narrow screen and a literal source
        // containing diff markers. Counts must not displace the action icon.
        android.widget.LinearLayout stack=new android.widget.LinearLayout(activity);
        stack.setOrientation(android.widget.LinearLayout.VERTICAL);
        stack.setPadding(10,10,10,10);
        stack.setBackgroundColor(0xffffffff);
        for (String action : new String[]{"add","update","rename","delete"}) {
            String name=action.equals("add") ? "AntigravityPanel.h" : action.equals("update")
                    ? "AntigravityPanel.cpp" : action.equals("rename") ? "NewPanel.h" : "LegacyView.cpp";
            JSONObject example=StudioInboxTest.fileStep(turn,id,1,"MaiChat/desktop/src/connector/"+name);
            JSONObject file=example.getJSONArray("parts").getJSONObject(0).getJSONObject("file");
            file.put("action",action);
            if (action.equals("rename")) file.put("oldPath","OldPanel.h");
            StudioCommentary.Paragraph paragraph=new StudioCommentary.Paragraph(
                StudioCommentary.Piece.parse(example.toString(),"s",turn));
            String text=action.equals("add") ? "#pragma once\n\n#include <QPointer>\n#include <QStackedWidget>"
                : "@@ -17,3 +17,4 @@\n void Panel::open() {\n-    connect();\n+    detect();\n+    render();\n }";
            paragraph.received=read.parse(new StudioPhone.Reply(200,
                read.request().put("ok",true).put("content",text).put("truncated",false)));
            StudioFileCard exampleCard=new StudioFileCard(activity,paragraph,
                action.equals("add") || action.equals("update"),true,()->{});
            assertNotNull(exampleCard.findViewWithTag("studio-action-"+action));
            assertNull(find(exampleCard,paragraph.tool.file.label()));
            android.widget.LinearLayout.LayoutParams row=new android.widget.LinearLayout.LayoutParams(-1,-2);
            row.bottomMargin=10;
            stack.addView(exampleCard,row);
        }
        snapshot(stack,"file-actions",360,1200,View.MeasureSpec.AT_MOST,System.getenv("MAICHAT_STUDIO_CAPTURE"));
        for (int i=0;i<stack.getChildCount();i++)
            assertTrue(stack.getChildAt(i).getMeasuredWidth()<=340);
    }

    @Test public void commandSavedBeforeDisclosureCanBeRestoredOnlyInTheSameGrant() throws Exception {
        channel.refresh();idle();
        StudioInbox.Device device = new StudioInbox.Device("a","im-a","maiim","grant",false);
        device.expires=System.currentTimeMillis()+60000;
        channel.inbox.devices.put("a",device);
        StudioFrame input=StudioFrame.input("a","room","query",null);
        String item="b".repeat(64);
        JSONObject raw=StudioInboxTest.step("room",input.id,item,1,1,1,"unused");
        raw.getJSONArray("parts").put(0,new JSONObject().put("id",item).put("kind","tool")
            .put("tool","commandExecution").put("state","completed"));
        JSONObject data=StudioInboxTest.frame("a","room","progress-1","progress",input.id,raw.toString());
        StudioFrame frame=StudioFrame.decode(data,null,false);
        StudioStore.Entry a=new StudioStore.Entry(input,true,null,"sent");
        StudioStore.Entry b=new StudioStore.Entry(frame,false,null,"received");
        String scope=StudioStore.scope("account",device,"test");
        try (StudioStore store=new StudioStore(activity.getCacheDir(),"phone")) {
            store.open();
            store.save(scope,device.expires,input.outgoing(),a);
            store.save(scope,device.expires,data,b);
        }
        channel.committed(device,a);
        channel.committed(device,b);
        idle();
        assertEquals(1,detailReads);
        assertTrue(sent.isEmpty());
        device.rooms.clear();
        try (StudioStore store=new StudioStore(activity.getCacheDir(),"phone")) {
            store.open();
            channel.restore(device,store.history(scope));
            StudioInbox.Device replacement=new StudioInbox.Device("a","im-a","maiim","next",false);
            assertTrue(store.history(StudioStore.scope("account",replacement,"test")).isEmpty());
        }
        StudioCommentary.Paragraph restored=device.room("room").find(input.id).commentary.complete().get(0);
        assertNotNull(restored.received);
        assertEquals("echo local",restored.received.command);
        assertEquals("local",restored.received.output);
        assertEquals(1,detailReads);
    }

    @Test public void detailIsNotMailAndOldAccountCannotReceiveIt() throws Exception {
        channel.refresh();
        idle();
        StudioInbox.Device owner = new StudioInbox.Device("a","im-a","maiim","grant",false);
        owner.expires = System.currentTimeMillis()+60000;
        channel.inbox.devices.put(owner.id,owner);
        StudioInbox.Room room = owner.room("s");
        StudioFrame input = StudioFrame.input("a","s","hello",null);
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        room.turns.add(turn);
        String item = "a".repeat(64);
        JSONObject raw = StudioInboxTest.step("s",input.id,item,1,1,1,"unused");
        raw.getJSONArray("parts").put(0,new JSONObject().put("id",item).put("kind","tool")
            .put("tool","commandExecution").put("state","completed"));
        turn.commentary.add(StudioCommentary.Piece.parse(raw.toString(),"s",input.id));
        StudioToolDetail request = new StudioToolDetail(owner,room,turn,StudioInboxTest.stepRows(room).get(0).get(0),"tools/" + item);
        List<String> commands = new ArrayList<>();
        channel.detail(request,result -> assertTrue(result.command.isEmpty()));
        assertEquals(0,detailReads);
        turn.openSteps.add("tools/" + item);
        turn.openSteps.add(item);
        channel.detail(request,result -> commands.add(result.command));
        idle();
        assertEquals(java.util.Collections.singletonList("echo local"),commands);
        channel.detail(request,result -> fail("old account"));
        live.set(false);
        idle();
        assertEquals(1,detailReads);
        assertTrue(sent.isEmpty());
    }

    @Test public void contactNumbersAreScopedToEachPlatform() throws Exception {
        JSONArray devices = new JSONArray();
        String[] names = {"MacBook Pro", "Mac mini", "Windows 工作站", "Windows 笔记本"};
        for (int i = 3; i >= 0; i--) devices.put(new JSONObject().put("device_id", "d" + i)
            .put("device_name", names[i]).put("platform", i < 2 ? "mac" : "windows")
            .put("im_user_id", "desktop" + i).put("expires", System.currentTimeMillis() + 60000));
        roster.put("devices", devices);
        StudioContactRows rows = new StudioContactRows(activity, channel, "小麦", device -> {}, () -> {});
        activity.setContentView(rows);
        idle();
        assertEquals(8, rows.getChildCount());
        snapshot(rows, "contacts-studio", 430, 800, View.MeasureSpec.AT_MOST,
            System.getenv("MAICHAT_MODEL_MENU_CAPTURE"));
        for (int i = 0; i < 4; i++) {
            ViewGroup row = (ViewGroup) rows.getChildAt(i * 2);
            assertEquals("小麦 · " + names[i], ((TextView) row.getChildAt(1)).getText().toString());
            assertEquals(String.valueOf(1 + i % 2),
                ((TextView) ((ViewGroup) row.getChildAt(0)).getChildAt(1)).getText().toString());
        }
    }

    @Test public void contactsListOnlyActiveDevicesAndOpenTheChosenCatalog() throws Exception {
        List<StudioInbox.Device> taps = new ArrayList<>();
        StudioContactRows rows = new StudioContactRows(activity, channel, "小麦", taps::add, () -> {});
        activity.setContentView(rows);
        idle();
        assertEquals(2, rows.getChildCount()); // Device and inset separator.
        assertEquals(0, sent.size());
        rows.getChildAt(0).performClick();
        assertSame(channel.inbox.devices.get("a"), taps.get(0));
        dialog = new StudioDialog(activity, channel);
        dialog.showDevice(taps.get(0));
        assertEquals(1, sent.size());
        dialog.onBackPressed();
        assertFalse(dialog.isShowing());
        roster.put("devices", new JSONArray());
        channel.refresh();
        idle();
        assertEquals(0, rows.getChildCount());
    }

    private static final String ROOM = "143ef0e5-2af9-4bb3-9ae3-ac2a3c41cabf";

    private JSONObject titles(long revision, String name) throws Exception {
        return new JSONObject().put("deviceId","a").put("imUserId","im-a").put("revision",revision)
            .put("titles",new JSONObject().put(ROOM,name));
    }

    private StudioInbox.Device workstation() {
        StudioInbox.Device owner = new StudioInbox.Device("a","im-a","maiim","grant",false);
        owner.expires = System.currentTimeMillis()+60000;
        owner.name = "测试电脑";
        channel.inbox.devices.put(owner.id,owner);
        return owner;
    }

    @Test public void projectedInputsShareOneTitleReadAndKeepTheSameRoom() throws Exception {
        channel.refresh(); idle();
        StudioInbox.Device owner = workstation();
        directory = new JSONObject().put("ownerId","account").put("studios",new JSONArray().put(titles(2,"项目周报")));
        StudioFrame first = StudioFrame.input("a",ROOM,"first input",null);
        channel.committed(owner,new StudioStore.Entry(first,true,null,"ok"));
        channel.committed(owner,new StudioStore.Entry(StudioFrame.input("a","another","second input",null),true,null,"ok"));
        StudioInbox.Room room = owner.rooms.get(ROOM);
        assertEquals("工作站会话 · 测试电脑",new StudioRecent(owner,room).title);
        assertEquals(0,directoryReads);
        room.draft = "保留草稿";
        room.unread = 3;
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(200,java.util.concurrent.TimeUnit.MILLISECONDS);
        assertEquals(1,directoryReads);
        assertTrue(sent.isEmpty());
        assertFalse(owner.sessions.containsKey(ROOM));
        assertSame(room,StudioRecent.list(channel,"项目周报").get(0).room);
        assertEquals("项目周报 · 测试电脑",new StudioRecent(owner,room).title);
        assertEquals(3,room.unread);
        assertEquals("保留草稿",room.draft);
        assertEquals(1,room.turns.size());
        assertSame(first,room.turns.get(0).input);
        channel.acceptDirectory("another",titles(4,"other account"));
        channel.acceptDirectory("account",titles(4,"other install").put("imUserId","other"));
        channel.acceptDirectory("account",titles(1,"old"));
        idle();
        assertEquals("项目周报",owner.displayTitle(ROOM));
        channel.acceptDirectory("account",titles(3,"新标题"));
        idle();
        assertEquals("新标题 · 测试电脑",new StudioRecent(owner,room).title);
        assertEquals(1,directoryReads);
        assertTrue(sent.isEmpty());
    }

    @Test public void restoredUuidIsHiddenAndRetiredOwnerCannotSupplyLateTitles() throws Exception {
        channel.refresh(); idle();
        StudioInbox.Device owner = workstation();
        owner.sessions.put(ROOM,ROOM.toUpperCase(java.util.Locale.ROOT));
        channel.restore(owner,java.util.Collections.singletonList(new StudioStore.Entry(
            StudioFrame.input("a",ROOM,"offline",null),true,null,"ok")));
        assertEquals("工作站会话",owner.displayTitle(ROOM));
        owner.sessions.put(ROOM,"   ");
        assertEquals("工作站会话",owner.displayTitle(ROOM));
        directory = new JSONObject().put("ownerId","other").put("studios",new JSONArray().put(titles(2,"wrong")));
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(200,java.util.concurrent.TimeUnit.MILLISECONDS);
        assertEquals(1,directoryReads);
        assertEquals("工作站会话",owner.displayTitle(ROOM));
        channel.acceptDirectory("account",titles(3,"late"));
        live.set(false);
        idle();
        assertEquals("工作站会话",owner.displayTitle(ROOM));
        assertTrue(StudioRecent.list(channel,"").isEmpty());
    }

    @Test public void earlyInputNeverShowsUuidAndOpenTitleFollowsCatalogEnd() throws Exception {
        channel.refresh(); idle();
        StudioInbox.Device current = channel.inbox.devices.get("a");
        StudioInbox.Room room = current.room(ROOM);
        room.turns.add(new StudioInbox.Turn(StudioFrame.input("a", ROOM, "first input", null)));
        room.draft = "keep draft";
        StudioRecent initial = StudioRecent.list(channel,"").get(0);
        assertEquals("工作站会话 · 测试电脑",initial.title);
        assertTrue(StudioRecent.list(channel,ROOM).isEmpty());
        dialog = new StudioDialog(activity,channel);
        dialog.showRoom(current,room);
        idle();
        TextView title = org.robolectric.util.ReflectionHelpers.getField(dialog,"title");
        assertEquals(initial.title,title.getText().toString());
        assertNotNull(find(dialog.getWindow().getDecorView(),"正在加载会话…"));
        assertNull(find(dialog.getWindow().getDecorView(),"当前目录未包含此会话，请返回刷新。"));
        String request = sent.get(0).id;
        receive(ROOM,"session","late","old-request","不应显示");
        receive(ROOM,"session","new-title",request,"项目周报");
        assertEquals(initial.title,title.getText().toString());
        receive("catalog","end","end",request,"done");
        StudioRecent updated = StudioRecent.list(channel,"项目周报").get(0);
        assertEquals("项目周报 · 测试电脑",updated.title);
        assertEquals(updated.title,title.getText().toString());
        assertNull(find(dialog.getWindow().getDecorView(),"正在加载会话…"));
        assertSame(room,updated.room);
        assertEquals(initial.time,updated.time);
        assertEquals("first input",updated.preview);
        assertEquals("keep draft",room.draft);
        assertEquals(1,room.turns.size());
        assertEquals(1,sent.size());
    }

    @Test public void recentRowsReuseRoomAuthorizationDraftUnreadAndVoiceMetadata() throws Exception {
        channel.refresh(); idle();
        StudioInbox.Device current = channel.inbox.devices.get("a");
        current.sessions.put("one", "计划");
        current.sessions.put("two", "计划");
        StudioInbox.Room first = current.room("one"), second = current.room("two");
        StudioFrame voice = StudioFrame.input(current.id, first.id, "",
            new StudioFrame.Attachment("studio-voice-12s.m4a", "file", 123));
        first.turns.add(new StudioInbox.Turn(voice));
        StudioRecent recent = StudioRecent.list(channel, "").get(0);
        assertSame(first, recent.room);
        assertEquals("[语音] 12″", recent.preview);
        assertEquals("", voice.text);
        assertEquals(1, StudioRecent.list(channel, "").size());
        first.unread = 3;
        second.unread = 7;
        first.draft = "草稿一";
        dialog = new StudioDialog(activity, channel);
        dialog.showRoom(current, first);
        idle();
        assertEquals(0, first.unread);
        assertEquals(7, second.unread);
        EditText editor = org.robolectric.util.ReflectionHelpers.getField(dialog, "editor");
        assertEquals("草稿一", editor.getText().toString());
        editor.setText("草稿二");
        dialog.dismiss();
        assertEquals("草稿二", first.draft);
        assertEquals("", second.draft);
        current.expires = 1;
        assertTrue(StudioRecent.list(channel, "").isEmpty());
    }

    @After public void close() {
        if (dialog != null) dialog.dismiss();
        channel.close();
        activity.finish();
    }

    private void idle() { Shadows.shadowOf(Looper.getMainLooper()).idle(); }
    private View find(View view, String name) {
        if (view instanceof TextView && name.contentEquals(((TextView)view).getText())) return view;
        if (view instanceof ViewGroup) {
            ViewGroup parent = (ViewGroup)view;
            for (int i=0;i<parent.getChildCount();i++) {
                View result = find(parent.getChildAt(i),name);
                if (result!=null) return result;
            }
        }
        return null;
    }
    private void click(String name) {
        View view = find(dialog.getWindow().getDecorView(),name);
        assertNotNull(name,view);
        while (!view.isClickable()) view = (View)view.getParent();
        assertTrue(view.performClick());
        idle();
    }
    private void snapshot(String name) throws Exception {
        String dir = System.getenv("MAICHAT_STUDIO_CAPTURE");
        if (dir == null) return;
        snapshot(dialog.getWindow().getDecorView(), name, 400, 800, View.MeasureSpec.EXACTLY, dir);
    }

    // Keep the Studio fixture independent of optional navigation test classes.
    private static void snapshot(View view, String name, int width, int height, int mode, String dir) throws Exception {
        view.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(height, mode));
        view.layout(0, 0, width, view.getMeasuredHeight());
        if (dir == null || dir.isEmpty()) return;
        Bitmap image = Bitmap.createBitmap(width, view.getMeasuredHeight(), Bitmap.Config.ARGB_8888);
        view.draw(new android.graphics.Canvas(image));
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(new java.io.File(dir,name+".png"))) {
            assertTrue(image.compress(Bitmap.CompressFormat.PNG,100,out));
        } finally { image.recycle(); }
    }
    private StudioInbox.Room openFollowUps() throws Exception {
        dialog = new StudioDialog(activity,channel);
        dialog.show();
        idle();
        click("测试电脑");
        String list = sent.get(0).id;
        receive("shared","session","s",list,"项目周报");
        receive("catalog","end","e",list,"done");
        click("项目周报");
        device = channel.inbox.devices.get("a");
        StudioInbox.Room room = device.room("shared");
        channel.send(device,room,"第一条问题",null);
        channel.send(device,room,"第二条追问",null);
        idle();
        return room;
    }

    private ViewGroup rows() {
        return org.robolectric.util.ReflectionHelpers.getField(dialog,"rows");
    }

    private ActivityBubbleView activityTail() {
        ViewGroup parent = rows();
        for (int i=0; i<parent.getChildCount(); ++i)
            if (parent.getChildAt(i) instanceof ActivityBubbleView) return (ActivityBubbleView)parent.getChildAt(i);
        return null;
    }

    @Test public void lateAnswerFollowsSecondInput() throws Exception {
        StudioInbox.Room room = openFollowUps();
        StudioInbox.Turn first = room.turns.get(0), second = room.turns.get(1);
        first.created = System.currentTimeMillis() - 120000;
        second.created = first.created + 60000;
        receive("shared","result","result-a",first.input.id,"第一条的答案");
        snapshot("follow-up");
        List<String> bodies = new ArrayList<>();
        ViewGroup parent = rows();
        for (int i=0; i<parent.getChildCount(); ++i) {
            if (!(parent.getChildAt(i) instanceof MessageRowView)) continue;
            MessagePresentation row = org.robolectric.util.ReflectionHelpers.getField(parent.getChildAt(i),"value");
            bodies.add(row.copyBody);
        }
        assertEquals(java.util.Arrays.asList("第一条问题","第二条追问","第一条的答案"),bodies);
        assertEquals("第一条的答案",new StudioRecent(device,room).preview);
    }

    @Test public void stepPreviewUsesCompletionTime() throws Exception {
        StudioInbox.Room room = openFollowUps();
        StudioInbox.Turn first = room.turns.get(0);
        first.created = System.currentTimeMillis() - 120000;
        room.turns.get(1).created = first.created + 60000;
        receive("shared","progress","step-a",first.input.id,
            StudioInboxTest.step("shared",first.input.id,"part",1,1,1,"第一轮进度").toString());
        assertEquals("第一轮进度",new StudioRecent(device,room).preview);
    }

    private void progress(StudioFrame input, JSONObject data) throws Exception {
        JSONObject wire=StudioInboxTest.frame("a",ROOM,java.util.UUID.randomUUID().toString(),
            "progress",input.id,data.toString());
        channel.committed(device,new StudioStore.Entry(StudioFrame.incoming(
            wire.toString().getBytes(StandardCharsets.UTF_8),null,0),false,null,""));
        idle();
    }

    // Real dialog and projection, with only the final network boundary replaced.
    @Test public void workstationApprovalIsBoundToOriginalInput() throws Exception {
        channel.refresh(); idle();
        device=workstation();
        device.sessions.put(ROOM,"项目周报");
        List<Consumer<String>> replies=new ArrayList<>();
        StudioTransport route=(peer,f,file,done)-> {
            assertSame(device,peer);
            assertNull(file);
            if ("list".equals(f.kind)) {
                // Complete the catalog requested by showRoom; a timeout would
                // retire all live activity independently of the approval.
                for (JSONObject row : new JSONObject[]{
                        StudioInboxTest.frame("a",ROOM,"session","session",f.id,"项目周报"),
                        StudioInboxTest.frame("a","catalog","end","end",f.id,"done")}) {
                    channel.committed(peer,new StudioStore.Entry(StudioFrame.incoming(
                        row.toString().getBytes(StandardCharsets.UTF_8),null,0),false,null,""));
                }
                done.accept("已发送，等待回执");
                return;
            }
            sent.add(f);
            replies.add(done);
        };
        org.robolectric.util.ReflectionHelpers.setField(channel,"routes",route);
        StudioFrame input=StudioFrame.input("a",ROOM,"检查输出",null);
        channel.committed(device,new StudioStore.Entry(input,true,null,"ok"));
        StudioInbox.Room room=device.room(ROOM);
        dialog=new StudioDialog(activity,channel);
        dialog.showRoom(device,room);
        String first=java.util.UUID.randomUUID().toString(), second=java.util.UUID.randomUUID().toString();
        String command="echo \"<test> & %1\"\n  echo done";
        JSONObject prompt=new JSONObject().put("id",first).put("command",command).put("reason","查看测试输出")
            .put("cwd","C:/Fixture").put("expiresAt",System.currentTimeMillis()+60000);
        JSONObject event=new JSONObject().put("state","approval").put("turnId","runtime-turn").put("approval",prompt);
        progress(input,event);
        snapshot("approval");
        assertNotNull(find(rows(),command));
        assertNotNull(find(rows(),"查看测试输出"));
        assertNotNull(find(rows(),"C:/Fixture"));
        View stale=find(rows(),"拒绝");
        assertNotNull(stale);
        click("允许一次");
        stale.performClick();
        assertEquals(1,sent.size());
        replies.get(0).accept("已发送，等待回执");
        assertFalse(find(rows(),"拒绝").isEnabled());
        prompt.put("id",second);
        progress(input,event.put("approvalClosed",first));
        stale.performClick();
        assertEquals(1,sent.size());
        click("拒绝");
        assertEquals(2,sent.size());
        for (int i=0;i<2;++i) {
            JSONObject frame=sent.get(i).outgoing();
            assertEquals(9,frame.length());
            assertEquals("approval_decision",frame.getString("kind"));
            assertEquals(i==0?"allow_once":"deny",frame.getString("text"));
            assertEquals(input.id,frame.getString("replyTo"));
            assertEquals(i==0?first:second,frame.getString("approvalId"));
            assertEquals("owner",frame.getJSONObject("from").getString("device"));
            assertEquals("inbox",frame.getJSONObject("from").getString("session"));
            assertEquals("a",frame.getJSONObject("to").getString("device"));
            assertEquals(ROOM,frame.getJSONObject("to").getString("session"));
            assertNotEquals(input.id,java.util.UUID.fromString(frame.getString("id")).toString());
        }
        assertEquals(MessageActivityPresentation.Kind.WAITING_FOR_APPROVAL,room.find(input.id).phase);
        progress(input,new JSONObject().put("state","running").put("approvalClosed",second));
        assertEquals(MessageActivityPresentation.Kind.WORKING,room.find(input.id).phase);
        progress(input,event);
        assertNull(find(rows(),"允许一次"));
        assertEquals(MessageActivityPresentation.Kind.WORKING,room.find(input.id).phase);
        assertEquals(1,room.turns.size());
        assertEquals(2,sent.size());

        // Only an explicit failure permits a new tap. An unknown receipt
        // stays locked until a decision arrives from the workstation.
        prompt.put("id",java.util.UUID.randomUUID().toString());
        progress(input,event);
        click("拒绝");
        replies.get(2).accept("发送失败");
        assertTrue(find(rows(),"拒绝").isEnabled());
        click("拒绝");
        assertNotEquals(sent.get(2).id,sent.get(3).id);
        replies.get(3).accept("未确认送达");
        assertFalse(find(rows(),"允许一次").isEnabled());
        progress(input,new JSONObject().put("state","running").put("approvalClosed",prompt.getString("id")));
        assertNull(find(rows(),"拒绝"));
    }

    @Test public void receiptShowsActivityUntilResult() throws Exception {
        StudioInbox.Room room = openFollowUps();
        String key = room.turns.get(0).input.id;
        assertNull(activityTail());
        receive("shared","receipt","accepted",key,"ok");
        snapshot("working");
        assertNotNull(activityTail());
        assertTrue(activityTail().getContentDescription().toString().startsWith("正在执行"));
        assertEquals(key, StudioMessages.activity(device,room).turnId);
        receive("shared","progress","command",key,"{\"state\":\"item\",\"kind\":\"command\"}");
        snapshot("using-tool");
        assertTrue(activityTail().getContentDescription().toString().startsWith("正在使用工具"));
        receive("shared","progress","check",key,"{\"state\":\"approval\"}");
        assertTrue(activityTail().getContentDescription().toString().startsWith("等待确认"));
        receive("shared","result","done",key,"完成了");
        assertNull(activityTail());
    }

    private void receive(String session, String kind, String id, String key, String text) throws Exception {
        byte[] body=StudioInboxTest.frame("a",session,id,kind,key,text).toString().getBytes(StandardCharsets.UTF_8);
        channel.receive("phone","im-a",StudioFrame.incoming(body,null,0),null);
        idle();
    }
    @Test public void contactsThroughMenuPreservesMultilineTurnAndRejectsLateUpdates() throws Exception {
        dialog = new StudioDialog(activity,channel);
        dialog.show();
        idle();
        snapshot("devices");
        click("测试电脑");
        assertEquals(1,sent.size());
        StudioFrame list = sent.get(0);
        assertEquals("list",list.kind);
        receive("shared","session","s",list.id,"项目周报");
        receive("catalog","end","e",list.id,"done");
        snapshot("sessions");
        click("项目周报");
        EditText input = org.robolectric.util.ReflectionHelpers.getField(dialog,"editor");
        input.setText("请整理本周进度\n列出下一步计划");
        input.onEditorAction(android.view.inputmethod.EditorInfo.IME_ACTION_SEND);
        idle();
        StudioFrame task = sent.get(1);
        assertEquals("shared",task.session);
        assertEquals("请整理本周进度\n列出下一步计划",task.text);
        receive("shared","result","r",task.id,"周报已生成。\n下一步是核对上线时间。");
        receipts.get(1).accept(false);
        idle();
        assertNull(find(dialog.getWindow().getDecorView(),"已完成"));
        assertEquals("周报已生成。\n下一步是核对上线时间。",
            StudioRecent.list(channel, "").get(0).room.turns.get(0).response);
        receive("shared","progress","late",task.id,StudioInboxTest.step("shared",task.id,"step1",1,1,1,"先汇总本周完成的工作。").toString());
        assertEquals("先汇总本周完成的工作。", StudioRecent.list(channel,"").get(0).room.turns.get(0)
            .commentary.complete().get(0).body);
        snapshot("result");
        input.setText("整理长答复");
        input.onEditorAction(android.view.inputmethod.EditorInfo.IME_ACTION_SEND);
        idle();
        StudioFrame second = sent.get(2);
        receive("shared","result","end-final-abc",second.id,"已完成（长答复见分段消息）");
        snapshot("waiting");
        receive("shared","progress","last",second.id,StudioInboxTest.step("shared",second.id,
            "final-abc",1,2,2,"没有重复显示。").toString());
        receive("shared","progress","first",second.id,StudioInboxTest.step("shared",second.id,
            "final-abc",1,1,2,"分段正文已合并，").toString());
        assertEquals("分段正文已合并，没有重复显示。",StudioRecent.list(channel,"").get(0).preview);
        snapshot("assembled");
        dialog.onBackPressed();
        click("刷新");
        assertEquals("list",sent.get(3).kind);
        live.set(false);
        channel.close();
        assertFalse(dialog.isShowing());
    }

    @Test public void mockOrExpiredPhoneNeverSends() throws Exception {
        roster.put("mock",true);
        channel.refresh(); idle();
        assertTrue(channel.inbox.devices.isEmpty());
        roster.remove("mock");
        roster.put("im",new JSONObject().put("mock",true));
        channel.refresh(); idle();
        assertTrue(channel.inbox.devices.isEmpty());
        roster.remove("im");
        channel.refresh(); idle();
        device = channel.inbox.devices.get("a");
        live.set(false);
        channel.listSessions(device);
        assertTrue(sent.isEmpty());
    }

    @Test public void attachmentOnlyReopens() throws Exception {
        channel.refresh(); idle();
        device = channel.inbox.devices.get("a");
        String scope = StudioStore.scope("account",device,"test");
        byte[] body = {1,2,3};
        try (StudioStore store = new StudioStore(activity.getCacheDir(),"phone")) {
            store.open();
            StudioFiles file = store.allocate(new StudioFrame.Attachment("studio-voice-3s.m4a","file",body.length));
            Files.write(file.original.toPath(),body);
            StudioFrame voice = StudioFrame.input(device.id,"shared","",file.info);
            store.save(scope,device.expires,voice.outgoing(),new StudioStore.Entry(voice,true,file,"sent"));
        }
        try (StudioStore store = new StudioStore(activity.getCacheDir(),"phone")) {
            store.open();
            StudioStore.Entry restored = store.history(scope).get(0);
            assertEquals("",restored.frame.text);
            assertEquals(3,StudioRecent.seconds(restored.frame));
            assertArrayEquals(body,Files.readAllBytes(restored.original.original.toPath()));
        }
    }

    @Test public void originalAndMetadataTravelTogetherAndLateFilesDoNotReplaceResult() throws Exception {
        channel.refresh(); idle();
        device = channel.inbox.devices.get("a");
        channel.listSessions(device);
        String request = sent.get(0).id;
        receive("shared","session","s",request,"工作");
        receive("catalog","end","e",request,"done");
        StudioInbox.Room room = device.room("shared");
        byte[] body = "原始字节\n第二行".getBytes(StandardCharsets.UTF_8);
        StudioFiles source = new StudioFiles(channel.folder,new StudioFrame.Attachment("原件.txt","file",body.length));
        Files.write(source.original.toPath(),body);
        channel.send(device,room,"",source);
        assertArrayEquals(body,uploaded);
        assertEquals("",sent.get(1).text);
        String input = sent.get(1).id;
        receive("shared","result","final",input,"任务完成");
        JSONObject envelope=StudioInboxTest.file("late",input);
        envelope.put("attachment",new JSONObject().put("kind","file").put("name","副本.txt").put("size",body.length));
        StudioFrame late=StudioFrame.incoming(envelope.toString().getBytes(StandardCharsets.UTF_8),"副本.txt",body.length);
        channel.receive("phone","im-a",late,(target,done)->{
            try { Files.write(target.toPath(),body); done.accept(true); }
            catch (Exception failure) { throw new AssertionError(failure); }
        });
        idle();
        assertEquals(1,room.turns.size());
        assertEquals("任务完成",room.turns.get(0).response);
        assertArrayEquals(body,Files.readAllBytes(room.turns.get(0).files.get(0).local.original.toPath()));
    }

    @Test public void systemPickerAndSaveRoundTripPreserveBytesWithoutAReportedSize() throws Exception {
        byte[] bytes = "附件原件\n内容保持不变".getBytes(StandardCharsets.UTF_8);
        ByteArrayOutputStream saved = new ByteArrayOutputStream();
        android.content.ContentProvider provider = new android.content.ContentProvider() {
            @Override public boolean onCreate() { return true; }
            @Override public String getType(android.net.Uri uri) { return "text/plain"; }
            @Override public android.database.Cursor query(android.net.Uri uri, String[] columns,
                    String selection, String[] args, String sort) {
                android.database.MatrixCursor names = new android.database.MatrixCursor(
                    new String[]{android.provider.OpenableColumns.DISPLAY_NAME});
                names.addRow(new Object[]{"报告.txt"});
                return names;
            }
            @Override public int update(android.net.Uri uri,android.content.ContentValues values,
                    String where,String[] args) { throw new AssertionError(); }
            @Override public int delete(android.net.Uri uri,String where,String[] args) { throw new AssertionError(); }
            @Override public android.net.Uri insert(android.net.Uri uri,android.content.ContentValues values) {
                throw new AssertionError();
            }
        };
        android.content.pm.ProviderInfo info = new android.content.pm.ProviderInfo();
        info.authority = "owned.studio";
        provider.attachInfo(activity,info);
        org.robolectric.shadows.ShadowContentResolver.registerProviderInternal(info.authority,provider);
        android.net.Uri uri = android.net.Uri.parse("content://owned.studio/report");
        android.net.Uri destination = android.net.Uri.parse("content://owned.studio/save");
        // A stream-only provider has neither a local path nor an advertised length.
        Shadows.shadowOf(activity.getContentResolver()).registerInputStreamSupplier(uri,
            () -> new java.io.ByteArrayInputStream(bytes));
        Shadows.shadowOf(activity.getContentResolver()).registerOutputStream(destination, saved);
        StudioFiles picked = StudioFiles.pick(channel.folder,activity.getContentResolver(),uri,false);
        assertEquals(bytes.length,picked.info.size);
        assertEquals("报告.txt",picked.info.name);
        assertArrayEquals(bytes,Files.readAllBytes(picked.original.toPath()));
        picked.export(activity.getContentResolver(),destination);
        assertArrayEquals(bytes,saved.toByteArray());
        assertThrows(java.io.IOException.class,
            () -> StudioFiles.pick(channel.folder,activity.getContentResolver(),uri,true));
    }

    @Test public void attachmentIsAuthorizedBeforeDownloadAndRetryChecksOriginalBytes() throws Exception {
        Bitmap bitmap = Bitmap.createBitmap(3,2,Bitmap.Config.ARGB_8888);
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        bitmap.compress(Bitmap.CompressFormat.PNG,100,out);
        bitmap.recycle();
        byte[] png = out.toByteArray();
        JSONObject share=StudioInboxTest.file("f",null);
        share.getJSONObject("attachment").put("size",png.length);
        StudioFrame decoded=StudioFrame.incoming(share.toString().getBytes(StandardCharsets.UTF_8),"图.png",png.length);
        int[] downloads = {0};
        StudioInbox.Download transfer=(file,done)->{
            try {
                downloads[0]++;
                Files.write(file.toPath(),downloads[0]==1 ? new byte[png.length] : png);
                done.accept(true);
            } catch(Exception failure) { throw new AssertionError(failure); }
        };
        channel.receive("phone","stranger",decoded,transfer);
        idle();
        assertEquals(0,downloads[0]);
        channel.receive("phone","im-a",decoded,transfer);
        idle();
        device=channel.inbox.devices.get("a");
        StudioInbox.Shared entry=device.room("shared").turns.get(0).files.get(0);
        assertNotNull(entry.error);
        assertNull(entry.local);
        channel.download(device,entry);
        idle();
        assertArrayEquals(png,Files.readAllBytes(entry.local.original.toPath()));
        channel.receive("phone","im-a",decoded,transfer);
        assertEquals(2,downloads[0]);
        channel.close();
        assertFalse(entry.local.original.exists());
    }
}
