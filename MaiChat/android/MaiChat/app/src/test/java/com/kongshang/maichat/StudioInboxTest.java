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
        StudioFrame.Attachment image = new StudioFrame.Attachment("图.png","image",StudioFrame.MAX_FILE);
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
        assertEquals(StudioFrame.MAX_FILE,cloud.getJSONObject("attachment").get("size"));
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
        StudioCommentary.Paragraph step = turn.commentary.rows(null).get(0).get(0);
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
        MessagePresentation row = StudioMessages.presentation(a,room,turn,turn.commentary.rows(null).get(0));
        assertFalse(row.metadataOwner);
        StudioInbox.Device maiim = new StudioInbox.Device("a","im-a","maiim","grant",false);
        assertFalse(StudioToolDetail.allowed(maiim,turn.commentary.rows(null).get(0).get(0)));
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
        assertEquals(2, turn.commentary.rows(null).size());
        assertTrue(reply("im-a", tool(input,2,"completed",0)));
        assertTrue(reply("im-a", comment("stage",input.id,"middle",3,1,1,"continue")));
        java.util.List<java.util.List<StudioCommentary.Paragraph>> rows = turn.commentary.rows(null);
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
        assertEquals(3, turn.commentary.rows(null).size());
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
