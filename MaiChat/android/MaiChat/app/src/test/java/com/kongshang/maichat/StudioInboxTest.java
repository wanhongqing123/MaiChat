package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Before;
import org.junit.Test;

public class StudioInboxTest {
    final StudioInbox inbox = new StudioInbox();
    StudioInbox.Device a, b;

    static java.util.List<java.util.List<StudioCommentary.Paragraph>> stepRows(StudioInbox.Room room) {
        java.util.List<java.util.List<StudioCommentary.Paragraph>> groups = new java.util.ArrayList<>();
        for (StudioTimeline.Row row : StudioTimeline.rows(room))
            if (row.kind == StudioTimeline.Kind.STEP) groups.add(row.steps);
        return groups;
    }

    @Test public void historyOrdersRepliesAcrossFollowUpsAndKeepsTheirIds() throws Exception {
        JSONObject source = new JSONObject().put("deviceId","pc").put("imUserId","ms_host")
            .put("deviceName","Offline").put("grantId","original").put("platform","mac");
        JSONArray rows = new JSONArray();
        // Two completed steps arrive in reverse sequence, followed by a terminal
        // answer. The in-order times straddle the next question.
        String[] kinds = {"input","message","message","result","input","input"};
        long[] times = {100,420,250,400,200,300};
        for (int i=0; i<kinds.length; i++) {
            int turn = i<4 ? 1 : i-2;
            rows.put(new JSONObject(source.toString()).put("session","s").put("position",turn)
                .put("turnId","turn"+turn).put("kind",kinds[i]).put("text","row"+i)
                .put("created",times[i]).put("expires",1000).put("itemId","id"+i).put("seq",i<4?i:0));
        }
        JSONObject page = new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",6).put("more",false)
            .put("now",500).put("rows",rows);
        StudioHistory history = new StudioHistory();
        assertTrue(history.accept(page,"account","phone",inbox.devices));
        StudioInbox.Device device = history.sources.get("pc");
        StudioInbox.Room room = device.room("s");
        java.util.List<StudioTimeline.Row> visible = StudioTimeline.rows(room);
        assertEquals(6,visible.size());
        assertEquals("turn1",visible.get(0).turn.input.id);
        assertEquals("turn2",visible.get(1).turn.input.id);
        assertEquals("id1",visible.get(2).steps.get(0).key);
        assertEquals(250,visible.get(2).time);
        assertEquals(420,visible.get(2).steps.get(0).completedAt);
        assertEquals("turn3",visible.get(3).turn.input.id);
        assertEquals("id2",visible.get(4).steps.get(0).key);
        assertEquals(400,visible.get(4).time);
        assertEquals("id3",visible.get(5).turn.responseId);
        assertEquals("row3",new StudioRecent(device,room).preview);
        assertEquals(400,new StudioRecent(device,room).time);
        assertNull(StudioMessages.activity(device,room));
    }

    private StudioInbox.Device journalDevice() {
        StudioInbox.Device d = new StudioInbox.Device("a","im-a","maiim","grant",false);
        d.expires = System.currentTimeMillis()+60000;
        inbox.devices.put("a",d);
        return d;
    }

    private void event(StudioInbox.Device device, StudioFrame input, String id, String kind,
                       String body, long at, boolean replay) throws Exception {
        StudioFrame frame = text(frame(device.id,input.session,id,kind,input.id,body));
        inbox.project(device,new StudioStore.Entry(frame,false,null,"received",at),replay);
    }

    @Test public void activityBelongsToLiveInputAndPhaseChangesOnly() throws Exception {
        StudioInbox.Device device = journalDevice();
        StudioInbox.Room room = device.room("s");
        StudioFrame one = StudioFrame.input("a","s","one",null);
        StudioFrame two = StudioFrame.input("a","s","two",null);
        event(device,one,"historic","receipt","ok",110,true);
        inbox.project(device,new StudioStore.Entry(one,true,null,"已发送，等待回执",100),false);
        event(device,one,"old","progress","{\"state\":\"running\"}",120,true);
        assertNull(StudioMessages.activity(device,room));
        event(device,one,"receipt","receipt","ok",130,false);
        event(device,one,"running","progress","{\"state\":\"running\"}",140,false);
        MessageActivityPresentation phase = StudioMessages.activity(device,room);
        assertEquals(130,phase.phaseStartedAtMillis);
        assertEquals(100,phase.taskStartedAtMillis);
        for (String kind : new String[]{"command","diff","tool"}) {
            event(device,one,kind,"progress","{\"state\":\"item\",\"kind\":\""+kind+"\"}",150,false);
            assertEquals(MessageActivityPresentation.Kind.TOOL,StudioMessages.activity(device,room).kind);
        }
        event(device,one,"same","progress","{\"state\":\"item\",\"kind\":\"tool\"}",155,false);
        event(device,one,"duplicate","receipt","ok",160,false);
        assertEquals(150,StudioMessages.activity(device,room).phaseStartedAtMillis);
        inbox.project(device,new StudioStore.Entry(two,true,null,"已发送，等待回执",170),false);
        assertEquals(one.id,StudioMessages.activity(device,room).turnId);
        event(device,two,"running2","progress","{\"state\":\"running\"}",175,false);
        event(device,one,"question","progress","{\"state\":\"question\"}",180,false);
        assertEquals(two.id,StudioMessages.activity(device,room).turnId);
        event(device,two,"error","error","failed",190,false);
        phase = StudioMessages.activity(device,room);
        assertEquals(MessageActivityPresentation.Kind.WAITING_FOR_APPROVAL,phase.kind);
        assertEquals(180,phase.phaseStartedAtMillis);
        assertEquals(100,phase.taskStartedAtMillis);
        assertNull(StudioMessages.activity(device,device.room("other")));
        assertNull(StudioMessages.activity(b,room));
        event(device,one,"result","result","done",200,false);
        event(device,one,"late","progress","{\"state\":\"running\"}",210,false);
        assertNull(StudioMessages.activity(device,room));
    }

    @Test public void toolGroupsCannotSpanAnInterveningInput() throws Exception {
        StudioInbox.Device owner = journalDevice();
        StudioInbox.Room room = owner.room("s");
        StudioFrame first = StudioFrame.input("a","s","first",null);
        StudioFrame second = StudioFrame.input("a","s","second",null);
        inbox.project(owner,new StudioStore.Entry(first,true,null,"sent",100),false);
        inbox.project(owner,new StudioStore.Entry(second,true,null,"sent",200),false);
        for (int seq=1; seq<=2; seq++) {
            StudioFrame frame = text(tool(first,seq,"completed",0));
            inbox.project(owner,new StudioStore.Entry(frame,false,null,"received",seq==1?150:250),false);
        }
        java.util.List<StudioTimeline.Row> rows = StudioTimeline.rows(room);
        assertEquals(4,rows.size());
        assertEquals("tool-1",rows.get(1).steps.get(0).key);
        assertEquals(second.id,rows.get(2).turn.input.id);
        assertEquals("tool-2",rows.get(3).steps.get(0).key);
        assertEquals("Shell · 已完成",new StudioRecent(owner,room).preview);
        StudioInbox.Turn turn = room.find(first.id);
        turn.openSteps.add("tools/tool-2");
        turn.openSteps.add("tool-2");
        StudioToolDetail detail = new StudioToolDetail(owner,room,turn,rows.get(3).steps.get(0),"tools/tool-2");
        assertTrue(detail.visible(owner,room));
    }

    @Test public void approvalExpiresAndCannotMoveToAnotherGrant() throws Exception {
        StudioInbox.Device device = journalDevice();
        StudioInbox.Room room = device.room("s");
        StudioFrame input = StudioFrame.input("a","s","original",null);
        inbox.project(device,new StudioStore.Entry(input,true,null,"ok"),false);
        StudioInbox.Turn turn = room.find(input.id);
        String id = "abcdef12-1234-4123-8123-123456789abc";
        JSONObject prompt = new JSONObject().put("id",id).put("command","echo test").put("expiresAt",1);
        JSONObject state = new JSONObject().put("state","approval").put("approval",prompt).put("turnId","runtime");
        event(device,input,"expired","progress",state.toString(),1,false);
        assertNull(turn.approval);
        prompt.put("expiresAt",System.currentTimeMillis()+30000);
        event(device,input,"saved","progress",state.toString(),2,true);
        assertNull(turn.approval);
        prompt.put("id",id.toUpperCase(java.util.Locale.ROOT));
        event(device,input,"bad","progress",state.toString(),3,false);
        assertNull(turn.approval);
        prompt.put("id",id);
        event(device,input,"live","progress",state.toString(),4,false);
        StudioApproval first = turn.approval;
        assertTrue(first.active());
        device.online = false;
        assertFalse(first.active());
        device.online = true;
        event(device,input,"done","result","finished",5,false);
        assertFalse(first.active());
        event(device,input,"late","progress",state.toString(),6,false);
        assertNull(turn.approval);

        StudioFrame other = StudioFrame.input("a","s","two",null);
        inbox.project(device,new StudioStore.Entry(other,true,null,"ok"),false);
        event(device,other,"new","progress",state.toString(),7,false);
        StudioApproval retired = room.find(other.id).approval;
        assertTrue(retired.active());
        inbox.install(roster(device("a","other")),"account","phone");
        assertFalse(retired.active());
        assertNull(room.find(other.id).approval);
    }

    @Test public void offlineAndReplacedGrantsDiscardTheTail() throws Exception {
        StudioInbox.Device device = journalDevice();
        StudioInbox.Room room = device.room("s");
        StudioFrame input = StudioFrame.input("a","s","original",null);
        inbox.project(device,new StudioStore.Entry(input,true,null,"发送中",100),false);
        event(device,input,"run","progress","{\"state\":\"running\"}",110,false);
        assertNotNull(StudioMessages.activity(device,room));
        device.timeout(device.list().id);
        assertNull(StudioMessages.activity(device,room));
        event(device,input,"again","progress","{\"state\":\"running\"}",150,false);
        assertNotNull(StudioMessages.activity(device,room));
        StudioInbox.Turn saved = new StudioInbox.Turn(input);
        saved.response = "done";
        saved.answered = 160;
        room.history.add(saved);
        assertNull(StudioMessages.activity(device,room));
        inbox.install(roster(device("a","other")),"account","phone");
        assertNull(room.find(input.id).phase);
        assertNull(StudioMessages.activity(inbox.devices.get("a"),room));
    }

    @Test public void completedFragmentsAndFilesSortIndividually() throws Exception {
        StudioInbox.Device d = journalDevice();
        StudioInbox.Room room = d.room("shared");
        StudioFrame first = StudioFrame.input("a","shared","first",null);
        StudioFrame second = StudioFrame.input("a","shared","second",null);
        inbox.project(d,new StudioStore.Entry(first,true,null,"sent",100),false);
        inbox.project(d,new StudioStore.Entry(second,true,null,"sent",200),false);
        String half = step("shared",first.id,"step",1,1,2,"first ").toString();
        event(d,first,"fragment1","progress",half,150,false);
        assertEquals("second",new StudioRecent(d,room).preview);
        event(d,first,"fragment2","progress",step("shared",first.id,"step",1,2,2,"reply").toString(),300,false);
        event(d,first,"duplicate","progress",half,500,false);
        assertEquals("first reply",new StudioRecent(d,room).preview);
        assertEquals(300,new StudioRecent(d,room).time);
        StudioFrame share = StudioFrame.incoming(bytes(file("shared-file",first.id)),"图.png",42);
        StudioInbox.Shared attachment = new StudioInbox.Shared(share,null);
        attachment.created = 250;
        room.find(first.id).files.add(attachment);
        java.util.List<StudioTimeline.Row> rows = StudioTimeline.rows(room);
        assertEquals(4,rows.size());
        assertEquals(StudioTimeline.Kind.FILE,rows.get(2).kind);
        assertEquals(250,rows.get(2).time);
        assertEquals(StudioTimeline.Kind.STEP,rows.get(3).kind);
    }

    @Test public void standaloneHistoryImageSurvivesWithoutAnInputAndMergesWithLive() throws Exception {
        JSONObject source = new JSONObject().put("deviceId","pc").put("imUserId","ms_host")
            .put("deviceName","Offline").put("grantId","original").put("platform","mac");
        JSONObject info = new JSONObject().put("kind","image").put("name","design.png").put("size",23);
        JSONObject row = new JSONObject(source.toString()).put("session","room1").put("position",1)
            .put("turnId","pic").put("itemId","pic").put("kind","attachment").put("fileId","file")
            .put("text","image").put("attachment",info).put("seq",1000002).put("expires",200).put("created",10);
        JSONObject page = new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",1).put("more",false).put("now",100)
            .put("rows",new JSONArray().put(row));
        StudioHistory history = new StudioHistory();
        assertTrue(history.accept(page,"account","phone",inbox.devices));
        StudioInbox.Room room=history.sources.get("pc").room("room1");
        assertEquals(1,room.displayTurns().size());
        assertNull(room.find("pic"));
        StudioInbox.Shared image = room.history.get(0).files.get(0);
        assertEquals("pic",image.frame.id);
        assertTrue(history.missing().containsKey("file"));
        StudioInbox.Turn live = new StudioInbox.Turn(null);
        live.files.add(new StudioInbox.Shared(image.frame,null));
        room.turns.add(live);
        assertEquals(1,room.displayTurns().size());
        assertSame(live,room.displayTurns().get(0));
    }

    @Test public void lateLoginChatHistoryNeverCreatesAnExecutableInput() throws Exception {
        JSONObject source = new JSONObject().put("deviceId","pc").put("imUserId","ms_host")
            .put("deviceName","Offline").put("grantId","original").put("platform","mac");
        JSONObject row = new JSONObject(source.toString()).put("session","room1").put("position",1)
            .put("turnId","voice-turn").put("expires",200).put("created",10);
        JSONArray rows = new JSONArray();
        String[] kinds={"input","message","result"}, values={"owned","12","done"};
        for (int i=0;i<3;i++) rows.put(new JSONObject(row.toString()).put("kind",kinds[i])
            .put("itemId","item"+i).put("seq",i).put("text",values[i]));
        JSONObject page = new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",3).put("more",false).put("now",100)
            .put("rows",rows);
        String path = System.getenv("STUDIO_CHAT_SAMPLE");
        if (path != null && !path.isEmpty()) page = new JSONObject(new String(
            java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(path)), StandardCharsets.UTF_8));
        String owner=page.getString("ownerId"), human=page.getString("human");
        StudioHistory history=new StudioHistory();
        assertTrue(history.accept(page,owner,human,inbox.devices));
        assertFalse(history.accept(page,owner,human,inbox.devices));
        StudioInbox.Room room=history.sources.get("pc").room("room1");
        assertTrue(room.turns.isEmpty() && room.waiting.isEmpty());
        assertEquals(1,room.displayTurns().size());
        StudioInbox.Turn turn=room.displayTurns().get(0);
        assertEquals(turn.input.file==null ? "owned" : "",turn.input.text);
        assertEquals("12",turn.commentary.complete().get(0).body);
        assertEquals("done",turn.response);
        if (path!=null) {
            assertEquals(1,StudioRecent.seconds(turn.input));
            assertEquals(1,history.missing().size());
        }
        assertTrue(history.accept(page.put("sources",new JSONArray()),owner,human,inbox.devices));
        assertTrue(room.displayTurns().isEmpty() && history.missing().isEmpty());
    }

    @Test public void publicHistoryIsReadOnlyOrderedAndBoundToOriginalGrant() throws Exception {
        JSONObject source = new JSONObject().put("deviceId","pc").put("imUserId","ms_host")
            .put("deviceName","Offline").put("grantId","original").put("persistent",true).put("platform","mac");
        JSONObject row = new JSONObject(source.toString()).put("session","room").put("position",1)
            .put("turnId","desktop-12345678-1234-4abc-8def-123456789abc").put("expires",200).put("created",10);
        JSONObject a = new JSONObject(row.toString()).put("itemId","a").put("seq",1).put("text","first");
        JSONObject b = new JSONObject(row.toString()).put("itemId","b").put("seq",2).put("text","second");
        JSONObject page = new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",3).put("more",false).put("now",100)
            .put("rows",new JSONArray().put(b).put(a).put(b)).put("expected",new JSONArray().put("first").put("second"));
        String path = System.getenv("STUDIO_PUBLIC_PAGE");
        if (path != null && !path.isEmpty()) page = new JSONObject(new String(
            java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(path)), StandardCharsets.UTF_8));
        String owner = page.getString("ownerId"), human = page.getString("human");
        JSONArray expected = page.getJSONArray("expected");
        for (int i=0;i<2;++i) {
            StudioHistory history = new StudioHistory();
            assertTrue(history.accept(page,owner,human,inbox.devices));
            assertFalse(history.accept(page,owner,human,inbox.devices));
            StudioInbox.Device offline = history.sources.values().iterator().next();
            assertFalse(inbox.current(offline));
            assertTrue(history.readable(offline));
            assertNotNull(history.persistent(offline));
            StudioInbox.Room room = offline.rooms.values().iterator().next();
            assertEquals(0,room.unread);
            assertTrue(room.turns.isEmpty() && room.waiting.isEmpty());
            assertEquals(expected.length(),room.history.size());
            int index=0;
            for (StudioInbox.Turn t:room.displayTurns()) {
                assertNull(t.input);
                assertTrue(expected.getString(index++).equals(t.response));
            }
            JSONObject stale = new JSONObject(page.toString()).put("sources",new JSONArray());
            assertThrows(IOException.class, () -> history.accept(stale,"another",human,inbox.devices));
            assertTrue(history.accept(stale,owner,human,inbox.devices));
            assertTrue(room.history.isEmpty());
            assertFalse(history.readable(offline));
        }
    }

    private JSONObject device(String id, String peer) throws Exception {
        return new JSONObject().put("device_id",id).put("im_user_id",peer).put("platform","windows")
            .put("device_name","测试电脑").put("expires",System.currentTimeMillis()+60000);
    }
    private JSONObject roster(JSONObject... rows) throws Exception {
        JSONArray array = new JSONArray();
        for (JSONObject row : rows) array.put(row);
        return new JSONObject().put("app_id","maistudio").put("owner_id","account")
            .put("human","phone").put("devices",array);
    }
    @Before public void setup() throws Exception {
        inbox.install(roster(device("a","im-a"),device("b","im-b")),"account","phone");
        a = inbox.devices.get("a");
        b = inbox.devices.get("b");
    }
    static JSONObject frame(String device, String session, String id, String kind, String reply, String text)
        throws Exception {
        JSONObject o = new JSONObject().put("ns","maistudio.session").put("v",1).put("id",id)
            .put("kind",kind).put("text",text)
            .put("from",new JSONObject().put("device",device).put("session",session))
            .put("to",new JSONObject().put("device","owner").put("session","inbox"));
        if (reply != null) o.put("replyTo",reply);
        return o;
    }
    private static byte[] bytes(JSONObject o) { return o.toString().getBytes(StandardCharsets.UTF_8); }
    private static StudioFrame text(JSONObject o) throws Exception { return StudioFrame.incoming(bytes(o),null,0); }
    private boolean reply(String peer, JSONObject row) throws Exception {
        return inbox.receive("phone",peer,text(row),null);
    }
    static JSONObject file(String id, String reply) throws Exception {
        return new JSONObject().put("namespace","multi-ai-code").put("version",2).put("origin","machine")
            .put("attachment",new JSONObject().put("name","图.png").put("kind","image").put("size",42))
            .put("studio",frame("a","shared",id,"attachment",reply,"原图"));
    }
    private boolean receiveFile(String peer, JSONObject envelope) throws Exception {
        return inbox.receive("phone",peer,StudioFrame.incoming(bytes(envelope),"图.png",42),
            (dest,done) -> fail("The reducer must not start downloads"));
    }

    @Test public void lateCommentaryIsAcceptedAfterFinalButInvalidPartsAreRejected() throws Exception {
        StudioFrame input = StudioFrame.input("a","s","start",null);
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        a.room("s").turns.add(turn);
        assertTrue(reply("im-a",frame("a","s","final","result",input.id,"final answer")));
        JSONObject piece = step("s",input.id,"item_a",1,1,1,"step");
        assertTrue(reply("im-a",frame("a","s","late","progress",input.id,piece.toString())));
        assertEquals("final answer",turn.response);
        assertThrows(java.io.IOException.class, () -> text(frame("a","s","invalid","progress",input.id,
            piece.put("fragment",new JSONObject().put("index",1)).toString())));
    }

    @Test public void catalogOnlyCommitsOnMatchingEndAndExpires() throws Exception {
        StudioFrame request = a.list();
        JSONObject sent = new JSONObject(new String(request.encode(),StandardCharsets.UTF_8));
        assertEquals("list",sent.get("kind"));
        assertEquals("sessions",sent.get("text"));
        assertEquals("owner",sent.getJSONObject("from").get("device"));
        assertEquals("inbox",sent.getJSONObject("from").get("session"));
        assertEquals("catalog",sent.getJSONObject("to").get("session"));
        JSONObject session = frame("a","shared","1","session",request.id,"工作");
        assertFalse(reply("im-b",session));
        assertFalse(inbox.receive("other","im-a",text(session),null));
        assertTrue(reply("im-a",session));
        assertFalse(reply("im-a",session));
        assertFalse(reply("im-a",frame("a","catalog","2","end","unrelated","done")));
        assertTrue(a.sessions.isEmpty());
        assertTrue(reply("im-a",frame("a","catalog","2","end",request.id,"done")));
        assertEquals("工作",a.sessions.get("shared"));
        assertTrue(b.sessions.isEmpty());
        StudioFrame next = a.list();
        a.timeout(request.id);
        assertEquals(next.id,a.listing);
        a.timeout(next.id);
        assertNull(a.listing);
        assertEquals("工作",a.sessions.get("shared"));
        assertTrue(reply("im-a",frame("a","catalog","3","changed",null,"update")));
        a.expires = 1;
        assertThrows(IOException.class,a::list);
        assertFalse(reply("im-a",frame("a","catalog","4","changed",null,"update")));
    }

    @Test public void repliesRequireSenderAddressAndRequestAndCannotOverwriteCompletion() throws Exception {
        StudioFrame input = StudioFrame.input("a","shared","第一行\n第二行",null);
        assertEquals(input.text,new JSONObject(new String(input.encode(),StandardCharsets.UTF_8)).get("text"));
        StudioInbox.Room room = a.room("shared");
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        room.turns.add(turn);
        assertFalse(reply("im-b",frame("b","shared","p","result",input.id,"wrong device")));
        assertFalse(reply("im-a",frame("a","other","p","result",input.id,"wrong session")));
        assertFalse(reply("im-a",frame("a","shared","p","result","wrong","wrong request")));
        assertTrue(reply("im-a",frame("a","shared","p","receipt",input.id,"ok")));
        assertEquals("已接收",turn.status);
        assertTrue(reply("im-a",frame("a","shared","q","progress",input.id,"{\"state\":\"approval\"}")));
        assertEquals("请在电脑上审批",turn.status);
        assertTrue(reply("im-a",frame("a","shared","r","result",input.id,"一\n二")));
        assertFalse(reply("im-a",frame("a","shared","s","progress",input.id,"{\"state\":\"running\"}")));
        assertEquals("一\n二",turn.response);
        assertEquals("已完成",turn.status);
        assertEquals(1,room.unread);
        inbox.reading(room);
        assertEquals(0,room.unread);
        assertTrue(receiveFile("im-a",file("f",input.id)));
        assertEquals(1,turn.files.size());
        assertEquals("已完成",turn.status);
        assertEquals(0,room.unread);
    }

    @Test public void sharesDoNotAcceptForeignSendersOrInvalidCorrelations() throws Exception {
        JSONObject share = file("f",null);
        assertFalse(receiveFile("im-b",share));
        assertFalse(receiveFile("im-a",file("f","missing")));
        assertTrue(a.rooms.isEmpty());
        assertTrue(receiveFile("im-a",share));
        assertFalse(receiveFile("im-a",share));
        assertEquals(1,a.room("shared").unread);
        assertNull(a.room("shared").turns.get(0).input);
        assertEquals("电脑分享",a.room("shared").turns.get(0).status);
        inbox.install(roster(device("a","new-id")),"account","phone");
        assertFalse(inbox.current(a));
        assertTrue(inbox.devices.get("a").rooms.isEmpty());
        assertThrows(IOException.class,()->inbox.install(roster(device("a","new-id")),"foreign","phone"));
        assertTrue(inbox.devices.isEmpty());
    }

    @Test public void rejectsAmbiguousRosterAndExpiredGrants() throws Exception {
        assertThrows(IOException.class,()->inbox.install(roster(device("a","same"),device("b","same")),"account","phone"));
        assertTrue(inbox.devices.isEmpty());
        inbox.install(roster(device("b","im-b").put("expires",System.currentTimeMillis()/1000)),"account","phone");
        assertTrue(inbox.devices.isEmpty());
        assertThrows(IOException.class,()->inbox.install(roster(device("b","phone")),"account","phone"));
    }

    @Test public void byteLimitsOriginalsAndReservedMetadata() throws Exception {
        assertTrue(StudioFrame.owns("{\"studio\":null}",null));
        assertTrue(StudioFrame.owns("{\"studio\":",null));
        assertFalse(StudioFrame.owns("{\"namespace\":\"multi-ai-code\",\"version\":2}",null));
        assertTrue(StudioFrame.owns(null,bytes(frame("a","b","c","unknown",null,"d"))));
        assertThrows(Exception.class,()->text(frame("a","b","c","receipt","d","x").put("replyTo",JSONObject.NULL)));
        assertThrows(Exception.class,()->text(frame("a","b","c","attachment","d","hello")));
        assertThrows(Exception.class,()->text(frame("a","b","c","receipt","d","x").put("v","1")));
        assertThrows(Exception.class,()->text(frame("a","b","c","receipt","d","x").put("from",
            new JSONObject().put("device","a").put("session","b").put("extra",1))));
        assertThrows(Exception.class,()->StudioFrame.incoming(new byte[]{(byte)0xff},null,0));
        assertThrows(Exception.class,()->StudioFrame.input("a","catalog","task",null));
        assertThrows(Exception.class,()->StudioFrame.input("a","shared","中".repeat(2667),null));
        assertThrows(Exception.class,()->StudioFrame.input("a","shared","\n".repeat(6000)+"x",null).encode());
        assertTrue(StudioFrame.input("a","shared","x".repeat(8000),null).encode().length<10000);
        StudioFrame.Attachment image = new StudioFrame.Attachment("图.png","image",StudioFrame.MAX_IMAGE_VOICE);
        assertThrows(IOException.class, () -> new StudioFrame.Attachment("图.png", "image", 28L*1024*1024+1));
        assertThrows(IOException.class, () -> new StudioFrame.Attachment("studio-voice-2s.m4a", "file", 28L*1024*1024+1));
        assertEquals(100*1024*1024, new StudioFrame.Attachment("clip.mp4", "file", 100L*1024*1024).size);
        assertThrows(Exception.class,()->StudioFrame.input("a","shared","中".repeat(300),image).encode());
        byte[] data = StudioFrame.input("a","shared","",image).encode();
        JSONObject cloud = new JSONObject(new String(data,StandardCharsets.UTF_8));
        assertEquals("human",cloud.get("origin"));
        JSONObject input = cloud.getJSONObject("studio");
        assertEquals("",input.get("text"));
        assertEquals("",StudioFrame.decode(input,image,true).text);
        assertThrows(IOException.class,()->StudioFrame.input("a","shared","\u3000",null));
        assertThrows(IOException.class,()->StudioFrame.metadata(new JSONObject()
            .put("name","x.png").put("kind","image").put("size","1")));
        assertThrows(IOException.class,()->StudioFrame.decode(input,null,true));
        assertThrows(IOException.class,()->StudioFrame.input("a","shared"," \n",null));
        assertThrows(IOException.class,()->StudioFrame.input("a","shared",null,image));
        assertEquals("",StudioFrame.input("a","shared"," \n",image).text);
        for (String caption : new String[]{"  保留\n换行  ","请查看图片","请听这条语音并回复"}) {
            JSONObject frame = StudioFrame.input("a","shared",caption,image).outgoing();
            StudioFrame projected = StudioFrame.decode(frame,image,true);
            assertEquals(caption,projected.text);
            assertEquals(caption,StudioRecent.caption(projected));
        }
        for (Object bad : new Object[]{JSONObject.NULL,123," \t",null}) {
            input.put("text",bad);
            assertThrows(IOException.class,()->StudioFrame.decode(input,image,true));
        }
        StudioFrame.Attachment audio = new StudioFrame.Attachment("studio-voice-12s.m4a","file",81);
        StudioFrame voice = StudioFrame.decode(StudioFrame.input("a","shared","",audio).outgoing(),audio,true);
        assertEquals("",voice.text);
        assertEquals(12,StudioRecent.seconds(voice));
        assertEquals(StudioFrame.MAX_IMAGE_VOICE,cloud.getJSONObject("attachment").get("size"));
        assertThrows(Exception.class,()->StudioFrame.incoming(bytes(file("f",null)),"图.png",43));
        assertThrows(Exception.class,()->StudioFrame.incoming(bytes(file("f",null)),"file.png",42));
        for (String n : new String[]{"..","../x","a\\b","NUL.txt","cOm1.jpg","x.","中文".repeat(31)})
            assertThrows(IOException.class,()->new StudioFrame.Attachment(n,"file",1));
        assertThrows(IOException.class,()->new StudioFrame.Attachment("large","file",StudioFrame.MAX_FILE+1));
        byte[] original = "original\n原件".getBytes(StandardCharsets.UTF_8);
        ByteArrayOutputStream copy = new ByteArrayOutputStream();
        StudioFiles.copy(new ByteArrayInputStream(original),copy);
        assertArrayEquals(original,copy.toByteArray());
    }
    @Test public void startupFilterDoesNotRewriteAuthorizedRoutes() {
        assertTrue(StudioRoutes.selected("maiim", "auto"));
        assertTrue(StudioRoutes.selected("tencent", "auto"));
        assertTrue(StudioRoutes.selected("", "tencent"));
        assertFalse(StudioRoutes.selected("", "maiim"));
        assertFalse(StudioRoutes.selected("maiim", "tencent"));
        assertFalse(StudioRoutes.selected("tencent", "maiim"));
    }

    static JSONObject step(String room, String reply, String item, int seq, int part, int parts, String text)
            throws Exception {
        JSONObject data = new JSONObject().put("messageVersion",1).put("sessionId",room).put("turnId",reply)
            .put("id",item).put("seq",seq).put("role","assistant").put("created",0).put("completed",0)
            .put("active",false).put("parts",new JSONArray().put(new JSONObject().put("id",item)
                .put("created",0).put("kind","text").put("text",text)));
        if (parts>1) data.put("fragment",new JSONObject().put("index",part).put("count",parts));
        return data;
    }

    @Test public void stepsStayWithTheAuthorizedInput() throws Exception {
        JSONObject data = step("s","request","cmd",1,1,1,"unused");
        data.getJSONArray("parts").put(0,new JSONObject().put("id","cmd").put("created",0)
            .put("kind","tool").put("tool","commandExecution").put("state","declined"));
        assertEquals("Shell · 已拒绝", StudioCommentary.Piece.parse(data.toString(),"s","request").text);
        assertThrows(IOException.class, () -> StudioCommentary.Piece.parse(data.toString(),"s","other"));
        assertThrows(IOException.class, () -> StudioCommentary.Piece.parse(data.toString(),"other","request"));
    }

    private JSONObject comment(String envelope, String reply, String item, int seq, int part, int parts, String text)
            throws Exception {
        JSONObject data = step("s",reply,item,seq,part,parts,text);
        return frame("a","s",envelope,"progress",reply,data.toString());
    }

    private JSONObject tool(StudioFrame input, int seq, String state, int exit) throws Exception {
        String item = "tool-" + seq;
        JSONObject packet = step("s", input.id, item, seq, 1, 1, "unused");
        packet.getJSONArray("parts").put(0, new JSONObject().put("kind","tool").put("id",item)
            .put("tool","commandExecution").put("state",state).put("exitCode",exit)
            .put("durationMs",13).put("input","never expose tool input"));
        return frame("a","s","envelope-" + seq,"progress",input.id,packet.toString());
    }

    static JSONObject fileStep(String turn,String id,int seq,String path) throws Exception {
        JSONObject packet=step("s",turn,id,seq,1,1,"unused");
        JSONObject file=new JSONObject().put("action","update").put("path",path)
            .put("additions",2).put("deletions",1);
        packet.getJSONArray("parts").put(0,new JSONObject().put("kind","tool").put("id",id)
            .put("created",0).put("tool","fileChange").put("state","completed").put("file",file));
        return packet;
    }

    @Test public void phoneTurnKeepsFileAndChangeAcrossSplitJournals() throws Exception {
        StudioInbox.Device device=journalDevice();
        StudioInbox.Room room=device.room("s");
        StudioFrame input=StudioFrame.input("a","s","edit and send",null);
        inbox.project(device,new StudioStore.Entry(input,true,null,"sent",10),false);
        String id="a".repeat(64);
        event(device,input,"edit","progress",fileStep(input.id,id,1,"App/Login.swift").toString(),20,false);
        StudioInbox.Turn saved=new StudioInbox.Turn(input);
        saved.created=10;
        StudioFrame file=StudioFrame.decode(frame("a","s","send","attachment",input.id,"Login.swift"),
            new StudioFrame.Attachment("Login.swift","file",42),false);
        StudioInbox.Shared share=new StudioInbox.Shared(file,null);
        share.created=30;
        saved.files.add(share);
        room.history.add(saved);
        java.util.List<StudioTimeline.Row> rows=StudioTimeline.rows(room);
        assertEquals(3,rows.size());
        assertEquals(StudioTimeline.Kind.STEP,rows.get(1).kind);
        assertSame(share,rows.get(2).file);
        room.find(input.id).files.add(share);
        assertEquals(3,StudioTimeline.rows(room).size());
        saved.response="done";
        saved.answered=40;
        rows=StudioTimeline.rows(room);
        assertEquals(4,rows.size());
        assertEquals(StudioTimeline.Kind.STEP,rows.get(1).kind);
        assertEquals(StudioTimeline.Kind.FILE,rows.get(2).kind);
        String key=input.id+"/"+id;
        room.openFiles.add(key);
        StudioTimeline.Row card=rows.get(1);
        assertTrue(new StudioToolDetail(device,room,card.turn,card.steps.get(0),key).visible(device,room));
    }

    @Test public void sendsRemainAttachmentsEvenWhenTheyQuoteTheSameChange() throws Exception {
        StudioInbox.Device owner=journalDevice();
        StudioInbox.Room room=owner.room("s");
        String turn="desktop-12345678-1234-4abc-8def-123456789abc", id="d".repeat(64);
        String caption=fileStep(turn,id,1,"App/Login.swift").toString();
        StudioFrame edit=text(frame("a","s","progress1","progress",turn,caption));
        inbox.project(owner,new StudioStore.Entry(edit,false,null,"received",10),false);
        room.openFiles.add(turn+"/"+id);
        java.io.File folder=java.nio.file.Files.createTempDirectory("fc1").toFile();
        int index=0;
        try {
            for (String name:new String[]{"Login.swift","Existing.cpp","remote-im-diff-old.html"}) {
                String item="sent"+(++index);
                JSONObject envelope=file(item,null)
                    .put("studio",frame("a","s",item,"attachment",index==1 ? turn : null,caption))
                    .put("attachment",new JSONObject().put("kind","file").put("name",name).put("size",3));
                StudioFrame share=StudioFrame.incoming(bytes(envelope),name,3);
                assertNull(share.commentary);
                StudioFiles local=new StudioFiles(folder,share.file);
                try {
                    StudioStore.Entry receipt=new StudioStore.Entry(share,false,local,"received",10+index);
                    inbox.project(owner,receipt,false);
                    inbox.project(owner,receipt,true);
                    java.util.List<StudioTimeline.Row> rows=StudioTimeline.rows(room);
                    assertEquals(index+1,rows.size());
                    assertEquals(StudioTimeline.Kind.STEP,rows.get(0).kind);
                    assertEquals("Login.swift",rows.get(0).steps.get(0).tool.file.name());
                    assertEquals(StudioTimeline.Kind.FILE,rows.get(index).kind);
                    assertEquals(item,rows.get(index).file.frame.id);
                    assertEquals(name,rows.get(index).file.frame.file.name);
                    assertTrue(room.openFiles.contains(turn+"/"+id));
                } finally { local.remove(); }
            }
        } finally { folder.delete(); }
    }

    @Test public void historyFileSurvivesNewRowsAndRejectsAnotherGrant() throws Exception {
        String turn="desktop-12345678-1234-4abc-8def-123456789abc", id="f".repeat(64);
        StudioInbox.Device owner=new StudioInbox.Device("pc","ms_host","maiim","grant",false);
        owner.expires=System.currentTimeMillis()+60000;
        JSONObject source=new JSONObject().put("deviceId","pc").put("imUserId","ms_host")
            .put("deviceName","PC").put("grantId","grant").put("platform","windows");
        JSONObject detail=new JSONObject().put("ok",true).put("device","pc").put("grant","grant")
            .put("session","s").put("turn",turn).put("item",id).put("content","old").put("truncated",false);
        JSONObject row=new JSONObject(source.toString()).put("session","s").put("turnId",turn)
            .put("position",1).put("expires",300).put("created",30).put("itemId",id).put("seq",1)
            .put("kind","tool").put("text",fileStep(turn,id,1,"App/Login.swift").toString()).put("detail",detail);
        JSONObject page=new JSONObject().put("sources",new JSONArray().put(source))
            .put("ownerId","account").put("human","phone").put("next",1).put("more",false).put("now",100)
            .put("rows",new JSONArray().put(row));
        StudioHistory history=new StudioHistory();
        assertTrue(history.accept(page,"account","phone",java.util.Map.of("pc",owner)));
        StudioInbox.Room room=owner.room("s");
        assertEquals("old",stepRows(room).get(0).get(0).received.content);
        room.openFiles.add(turn+"/"+id);
        String next="e".repeat(64);
        JSONObject second=new JSONObject(row.toString()).put("itemId",next).put("seq",2)
            .put("text",fileStep(turn,next,2,"App/Next.swift").toString())
            .put("detail",new JSONObject(detail.toString()).put("grant","stale").put("item",next));
        page.put("next",2).put("rows",new JSONArray().put(second));
        assertTrue(history.accept(page,"account","phone",java.util.Map.of("pc",owner)));
        assertEquals(2,stepRows(room).size());
        assertTrue(room.openFiles.contains(turn+"/"+id));
        assertNull(stepRows(room).get(1).get(0).received);
        String third="b".repeat(64);
        JSONObject malformed=new JSONObject(row.toString()).put("itemId",third).put("seq",3)
            .put("text",fileStep(turn,third,3,"App/Third.swift").toString()).put("detail","invalid");
        page.put("next",3).put("rows",new JSONArray().put(malformed));
        assertTrue(history.accept(page,"account","phone",java.util.Map.of("pc",owner)));
        assertEquals(3,stepRows(room).size());
        assertNull(stepRows(room).get(2).get(0).received);
        // An independent send may be grouped with a desktop turn or carry its own ID.
        JSONArray shares=new JSONArray();
        for (String name:new String[]{"Login.swift","remote-im-diff-old.html"}) {
            String item="send"+shares.length();
            shares.put(new JSONObject(row.toString()).put("itemId",item).put("seq",1000001+shares.length())
                .put("turnId",shares.length()==0 ? turn : item).put("kind","attachment").put("fileId",item)
                .put("attachment",new JSONObject().put("kind","file").put("name",name).put("size",23))
                .put("text","fileChange").put("created",40+shares.length()));
        }
        page.put("next",5).put("rows",shares);
        assertTrue(history.accept(page,"account","phone",java.util.Map.of("pc",owner)));
        java.util.List<StudioTimeline.Row> rows=StudioTimeline.rows(room);
        assertEquals(5,rows.size());
        assertEquals("Login.swift",rows.get(3).file.frame.file.name);
        assertEquals("remote-im-diff-old.html",rows.get(4).file.frame.file.name);
        assertEquals(3,stepRows(room).size());
    }

    @Test public void filesHaveIndependentIdentityAndBoundDetails() throws Exception {
        StudioInbox.Device owner=new StudioInbox.Device("a","im-a","maiim","grant",false);
        owner.expires=System.currentTimeMillis()+60000;
        StudioFrame input=StudioFrame.input("a","s","question",null);
        StudioInbox.Turn turn=new StudioInbox.Turn(input);
        StudioInbox.Room room=owner.room("s");
        room.turns.add(turn);
        String id="c".repeat(64);
        JSONObject packet=fileStep(input.id,id,1,"App/Login.swift");
        assertTrue(turn.commentary.add(StudioCommentary.Piece.parse(packet.toString(),"s",input.id)));
        assertTrue(turn.commentary.add(StudioCommentary.Piece.parse(
            fileStep(input.id,"d".repeat(64),2,"Other/Login.swift").toString(),"s",input.id)));
        assertEquals(2,stepRows(room).size());
        StudioCommentary.Paragraph step=stepRows(room).get(0).get(0);
        StudioToolDetail read=new StudioToolDetail(owner,room,turn,step,input.id+"/"+id);
        JSONObject echo=read.request().put("ok",true).put("truncated",true).put("content","");
        assertEquals("",read.parse(new StudioPhone.Reply(200,echo)).content);
        assertTrue(read.parse(new StudioPhone.Reply(404,null)).retry);
        for (String key : new String[]{"device","grant","session","turn","item"})
            assertTrue(read.parse(new StudioPhone.Reply(200,new JSONObject(echo.toString()).put(key,"other"))).retry);
        assertTrue(read.parse(new StudioPhone.Reply(200,echo.put("command","command"))).retry);
        JSONObject part=packet.getJSONArray("parts").getJSONObject(0);
        JSONObject file=part.getJSONObject("file");
        file.put("path","App/Other");
        assertFalse(turn.commentary.add(StudioCommentary.Piece.parse(packet.toString(),"s",input.id)));
        for (String path:new String[]{"/root","../src","a/../b","C:/path","dir\\file","a//b"}) {
            file.put("path",path);
            try { StudioCommentary.Piece.parse(packet.toString(),"s",input.id); fail(path); }
            catch (IOException expected) { }
        }
        file.put("path","src/File").put("action","add");
        part.put("state","declined");
        StudioCommentary.Piece denied=StudioCommentary.Piece.parse(packet.toString(),"s",input.id);
        assertFalse(StudioToolDetail.allowed(owner,new StudioCommentary.Paragraph(denied)));
        java.util.List<String> lines=new java.util.ArrayList<>();
        denied.tool.file.render("+++ raw\n@@ -1 +2 @@\n",(old,n,s,t)->lines.add(old+":"+n+":"+s+t));
        assertEquals(java.util.List.of("0:1: +++ raw","0:2: @@ -1 +2 @@"),lines);
        lines.clear();
        step.tool.file.render("--- x\n+++ y\n@@ -3 +4 @@\n-old\n+new\n next",(old,n,s,t)->lines.add(old+":"+n+":"+s+t));
        assertEquals(java.util.List.of("3:0:-old","0:4:+new","4:5: next"),lines);
    }

    @Test public void detailEchoAndByteLimitAreStrictAndRetryIsExplicit() throws Exception {
        StudioInbox.Device device = new StudioInbox.Device("a","im-a","maiim","grant-a",false);
        device.expires = System.currentTimeMillis()+60000;
        StudioFrame input = StudioFrame.input("a","s","start",null);
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        StudioInbox.Room room = device.room("s");
        room.turns.add(turn);
        String item = "e".repeat(64);
        JSONObject packet = step("s",input.id,item,1,1,1,"unused");
        JSONObject value = new JSONObject().put("kind","tool").put("id",item)
            .put("tool","commandExecution").put("state","completed").put("durationMs",53);
        packet.getJSONArray("parts").put(0,value);
        assertTrue(turn.commentary.add(StudioCommentary.Piece.parse(packet.toString(),"s",input.id)));
        StudioCommentary.Paragraph step = stepRows(room).get(0).get(0);
        assertTrue(StudioToolDetail.allowed(device,step));
        assertFalse(StudioToolDetail.allowed(new StudioInbox.Device("a","im-a","maiim","",false),step));
        assertFalse(StudioToolDetail.allowed(new StudioInbox.Device("a","im-a","tencent","grant-a",false),step));
        value.put("tool","Shell");
        assertFalse(turn.commentary.add(StudioCommentary.Piece.parse(packet.toString(),"s",input.id)));
        StudioToolDetail detail = new StudioToolDetail(device,room,turn,step,"tools/" + item);
        assertFalse(detail.visible(device,room));
        turn.openSteps.add("tools/" + item);
        turn.openSteps.add(item);
        assertTrue(detail.visible(device,room));
        assertFalse(detail.visible(device,device.room("other")));
        assertFalse(detail.visible(new StudioInbox.Device("a","im-a","maiim","grant-b",false),room));
        JSONObject request = detail.request();
        assertEquals(5,request.length());
        assertEquals("a",request.getString("device"));
        assertEquals("grant-a",request.getString("grant"));
        assertEquals("s",request.getString("session"));
        assertEquals(input.id,request.getString("turn"));
        assertEquals(item,request.getString("item"));
        JSONObject echo = detail.request().put("ok",true).put("command","  echo test  ")
            .put("output","本地结果").put("truncated",false);
        byte[] bytes = echo.toString().getBytes(StandardCharsets.UTF_8);
        byte[] full = java.util.Arrays.copyOf(bytes,32768);
        java.util.Arrays.fill(full,bytes.length,full.length,(byte)' ');
        assertEquals("  echo test  ",detail.parse(StudioToolDetail.decode(200,full)).command);
        for (byte[] malformed : new byte[][] {java.util.Arrays.copyOf(full,32769), {(byte)0xff}}) {
            try { StudioToolDetail.decode(200,malformed); fail(); } catch (IOException expected) { }
        }
        for (String field : new String[]{"device","grant","session","turn","item","command","output","truncated","ok"}) {
            JSONObject wrong = new JSONObject(echo.toString()).put(field,42);
            assertEquals("",detail.parse(new StudioPhone.Reply(200,wrong)).command);
            if (request.has(field)) {
                wrong.put(field,"other");
                assertEquals("",detail.parse(new StudioPhone.Reply(200,wrong)).output);
            }
        }
        for (int status : new int[]{401,403,404,409,429,504}) {
            StudioToolDetail.Result result = detail.parse(new StudioPhone.Reply(status,echo));
            assertTrue(result.command.isEmpty() && result.output.isEmpty());
            assertEquals(status == 429 || status == 504,result.retry);
            if (status == 404) assertTrue(result.note.isEmpty());
        }
        assertFalse(step.body.contains("echo test"));
        turn.openSteps.clear();
        assertFalse(detail.visible(device,room));
    }

    @Test public void onePublicStepStartsCollapsedWithDurationAsMetadataOnly() throws Exception {
        StudioFrame input = StudioFrame.input("a","s","start",null);
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        StudioInbox.Room room = a.room("s");
        room.turns.add(turn);
        JSONObject packet = step("s",input.id,"single",1,1,1,"unused");
        packet.getJSONArray("parts").put(0,new JSONObject().put("kind","tool").put("id","single")
            .put("tool","commandExecution").put("state","completed").put("durationMs",53));
        assertTrue(turn.commentary.add(StudioCommentary.Piece.parse(packet.toString(),"s",input.id)));
        MessagePresentation row = StudioMessages.presentation(a,room,turn,stepRows(room).get(0));
        assertFalse(row.metadataOwner);
        StudioInbox.Device maiim = new StudioInbox.Device("a","im-a","maiim","grant",false);
        assertFalse(StudioToolDetail.allowed(maiim,stepRows(room).get(0).get(0)));
        assertTrue(row.blocks.get(0) instanceof MessagePresentation.ToolRun);
        MessagePresentation.ToolRun run = (MessagePresentation.ToolRun)row.blocks.get(0);
        assertFalse(run.expanded);
        assertEquals("Shell 执行 1 次 · 已完成",run.title);
        assertEquals(input.id,run.source.turnId);
        assertEquals("步骤 1 · 53 毫秒",run.calls.get(0).metadata);
        assertTrue(run.calls.get(0).fields.isEmpty());
    }

    @Test public void publicToolsGroupOnlyAcrossAdjacentStepsOfOneInput() throws Exception {
        StudioFrame input = StudioFrame.input("a","s","start",null);
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        StudioInbox.Room room = a.room("s");
        room.turns.add(turn);
        assertTrue(reply("im-a", tool(input,4,"completed",7)));
        assertTrue(reply("im-a", tool(input,1,"declined",0)));
        assertEquals(2, stepRows(room).size());
        assertTrue(reply("im-a", tool(input,2,"completed",0)));
        assertTrue(reply("im-a", comment("stage",input.id,"middle",3,1,1,"continue")));
        java.util.List<java.util.List<StudioCommentary.Paragraph>> rows = stepRows(room);
        assertEquals(3, rows.size());
        MessagePresentation first = StudioMessages.presentation(a, room, turn, rows.get(0));
        MessagePresentation.ToolRun run = (MessagePresentation.ToolRun) first.blocks.get(0);
        assertEquals(2, run.calls.size());
        assertFalse(run.expanded);
        assertEquals(input.id, run.source.turnId);
        assertEquals("tool-1", run.originalMembers.get(0).partId);
        assertEquals("已拒绝", run.calls.get(0).statusLabel);
        assertTrue(run.title.contains("有拒绝"));
        assertTrue(run.calls.get(0).fields.isEmpty());
        assertFalse(run.calls.get(0).readDetails);
        assertFalse(run.calls.get(0).metadata.contains("never expose"));
        turn.openSteps.add(run.key);
        turn.openSteps.add("tool-2");
        run = (MessagePresentation.ToolRun) StudioMessages.presentation(a, room, turn, rows.get(0)).blocks.get(0);
        assertTrue(run.expanded && run.calls.get(1).expanded && !run.calls.get(0).expanded);
        assertEquals("continue", StudioMessages.presentation(a,room,turn,rows.get(1)).copyBody);
        MessagePresentation.ToolRun single = (MessagePresentation.ToolRun)
            StudioMessages.presentation(a, room, turn, rows.get(2)).blocks.get(0);
        assertEquals("Shell 执行 1 次 · 有失败", single.title);
        MessagePresentation.Tool tail = single.calls.get(0);
        assertEquals("error", tail.phase);
        assertTrue(tail.metadata.contains("退出码 7"));
        assertEquals("Shell · 失败", new StudioRecent(a, room).preview);
        assertFalse(reply("im-a",comment("collision",input.id,"tool-1",1,1,1,"Shell · 已拒绝")));
        assertEquals(3, stepRows(room).size());
    }

    @Test public void longAnswerEndBeforePartsShowsPendingThenOnlyCompleteBody() throws Exception {
        StudioFrame input = StudioFrame.input("a","s","start",null);
        StudioInbox.Turn turn = new StudioInbox.Turn(input);
        a.room("s").turns.add(turn);
        assertTrue(reply("im-a",frame("a","s","end-final-abc123","result",input.id,"已完成（长答复见分段消息）")));
        assertEquals("正在接收长答复…",turn.visibleResponse());
        assertTrue(reply("im-a",comment("p2",input.id,"final-abc123",3,2,2,"下文")));
        assertTrue(reply("im-a",comment("p2copy",input.id,"final-abc123",3,2,2,"下文")));
        assertFalse(reply("im-a",comment("conflict",input.id,"final-abc123",3,2,2,"冲突")));
        assertTrue(turn.commentary.complete().isEmpty());
        assertTrue(reply("im-a",comment("p1",input.id,"final-abc123",3,1,2,"上文")));
        assertEquals("上文下文",turn.visibleResponse());
        assertTrue(reply("im-a",comment("step",input.id,"normal",1,1,1,"第一段")));
        assertEquals("第一段",turn.commentary.complete().get(0).body);
        assertEquals(2,turn.commentary.complete().size());
        assertEquals(1,a.room("s").unread);
        assertEquals("上文下文",new StudioRecent(a,a.room("s")).preview);
    }

    @Test public void shortResultRequiresBothMarkerIdAndExactText() throws Exception {
        for (String id : new String[]{"normal","end-final-abc123"}) {
            StudioFrame input = StudioFrame.input("a","s","start",null);
            StudioInbox.Turn turn = new StudioInbox.Turn(input);
            a.room("s").turns.add(turn);
            String value = id.startsWith("end") ? "真实答复" : "已完成（长答复见分段消息）";
            assertTrue(reply("im-a",frame("a","s",id,"result",input.id,value)));
            assertEquals(value,turn.visibleResponse());
        }
    }
}
