package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.graphics.Bitmap;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

// Real JNI, SQLite and Android image validation. Only the HTTP and OS file
// transfer boundaries are replaced. No credentials, external traffic or tasks.
@RunWith(AndroidJUnit4.class)
public final class UnifiedIMInstrumentedTest {
    private static final String OBJECT = "00000000-0000-0000-0000-000000000001";
    private static final String URL = "https://fixture.oss-test.aliyuncs.com/studio-mail/abc/" + OBJECT + ".bin?fixture";
    private static JSONObject device(String id, String transport) throws Exception {
        return new JSONObject().put("device_id", id).put("im_user_id", "im-" + id).put("platform", "mac")
            .put("device_name", "same").put("transport", transport).put("grant_id", "g-" + id)
            .put("expires", 4102444800000L);
    }

    static JSONObject roster() throws Exception {
        return new JSONObject().put("app_id", "maistudio").put("owner_id", "A").put("self", "u")
            .put("human", "u").put("expires", 4102444800000L).put("delivery_version", 2)
            .put("devices", new JSONArray().put(device("D","maiim")).put(device("T","tencent")))
            .put("peers", new JSONObject().put("D", "im-D")).put("grants", new JSONObject().put("D", "g-D"));
    }

    private static StudioPhone.Reply ok(JSONObject data) throws Exception {
        return new StudioPhone.Reply(200, data.put("ok", true));
    }

    private static File root() throws Exception {
        return Files.createTempDirectory(InstrumentationRegistry.getInstrumentation().getTargetContext()
            .getCacheDir().toPath(), "im-fixture").toFile();
    }

    private static JSONObject reply(StudioFrame original, String id, String kind, String body) throws Exception {
        JSONObject f = original.outgoing();
        JSONObject owner = f.getJSONObject("from");
        f.put("from", f.getJSONObject("to")).put("to", owner).put("kind", kind).put("text", body)
            .put("replyTo", original.id).put("id", id);
        return new JSONObject().put("frame", f).put("id", id).put("sender","im-D").put("source_grant","g-D");
    }

    @Test public void capabilityMatrixAndLifetime() throws Exception {
        for (String kind : Arrays.asList("text","custom","image","file")) {
            assertTrue(IMClients.supportsOrdinary("direct", kind));
            assertEquals(1, StudioNative.route("studio","",kind,true));
            assertEquals(1, StudioNative.route("studio","tencent",kind,false));
            assertEquals(2, StudioNative.route("studio","maiim",kind,false));
            assertEquals(0, StudioNative.route("studio","",kind,false));
            assertEquals(0, StudioNative.route("studio","future",kind,false));
        }
        assertEquals(0, StudioNative.route("studio","maiim","video",false));
        assertEquals(0, StudioNative.route("group","maiim","text",false));
        assertEquals(2, StudioNative.route("session","maiim","text",false));
        StudioNative client = new StudioNative(roster().put("device","owner"));
        client.close();
        client.close();
        try { client.call(MaiIMAdapter.operation("poll")); fail("closed"); }
        catch (IOException expected) { }
    }

    @Test public void originalImageAndFileRoundTripAndNoRetryAfterLostSend() throws Exception {
        File base = root();
        for (String kind : Arrays.asList("image","file")) {
            File file = new File(base, kind.equals("image") ? "原图.png" : "数据.csv");
            try (FileOutputStream out = new FileOutputStream(file)) {
                if ("image".equals(kind)) {
                    Bitmap bitmap = Bitmap.createBitmap(4, 3, Bitmap.Config.ARGB_8888);
                    assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, out));
                } else out.write(new byte[]{1, 0, 2, 3});
            }
            byte[] data = Files.readAllBytes(file.toPath());
            StudioFrame.Attachment info = new StudioFrame.Attachment(file.getName(),kind,data.length);
            StudioFiles original = StudioFiles.stored(base,info);
            StudioFrame input = StudioFrame.input("D","room","配文 😀",info);
            List<String> calls = new ArrayList<>();
            AtomicInteger sends = new AtomicInteger();
            JSONObject incoming = reply(input,"attachment","attachment","附件").put("file_id", OBJECT)
                .put("attachment",input.attachment());
            StudioPhone.Mail net = (op, body) -> {
                calls.add(op);
                switch (op) {
                    case "upload":
                        return ok(new JSONObject().put("file_id", OBJECT).put("upload_url",URL)
                            .put("upload_headers",new JSONObject().put("Content-Type","application/octet-stream")
                            .put("Content-Length",Integer.toString(data.length)).put("x-oss-forbid-overwrite","true")));
                    case "send":
                        assertEquals("g-D",body.getString("target_grant"));
                        assertEquals("配文 😀",body.getJSONObject("frame").getString("text"));
                        assertEquals(input.id,body.getJSONObject("frame").getString("id"));
                        assertEquals(OBJECT,body.getString("file_id"));
                        assertFalse(body.has("upload_url"));
                        if (sends.incrementAndGet() > 1) throw new IOException("response lost");
                        return ok(new JSONObject().put("id","accepted"));
                    case "poll": return ok(new JSONObject().put("messages",new JSONArray().put(incoming)));
                    case "download": return ok(new JSONObject().put("read_url",URL).put("attachment",input.attachment()));
                    default: throw new AssertionError(op);
                }
            };
            try (MaiIMAdapter adapter = new MaiIMAdapter(roster(),net,(step,target,live) -> {
                assertTrue(live.getAsBoolean());
                String method = step.getString("method");
                calls.add(method);
                if (method.equals("PUT")) assertArrayEquals(data, Files.readAllBytes(target.toPath()));
                else Files.write(target.toPath(),data);
                return 200;
            }, () -> true)) {
                assertEquals("accepted",adapter.send(input,original,() -> true).getString("id"));
                StudioFiles local = new StudioFiles(base,info);
                adapter.download(adapter.poll().getJSONArray("messages").getJSONObject(0),local,() -> true);
                assertArrayEquals(data,Files.readAllBytes(local.original.toPath()));
                assertEquals(Arrays.asList("upload","PUT","send","poll","download","GET"),calls);
                calls.clear();
                try { adapter.send(StudioFrame.input("D","room","配文 😀",info),original,() -> false); fail("stale"); }
                catch (IOException expected) { assertTrue(calls.isEmpty()); }
                try { adapter.send(input,original,() -> true); fail("expected uncertain"); }
                catch (MaiIMAdapter.Failure failure) { assertTrue(failure.uncertain); }
                assertEquals(Arrays.asList("upload","PUT","send"),calls);
            }
        }
    }

    @Test public void projectionCorrelatesPreviouslyUnmatchedResultAndNeverExecutes() throws Exception {
        File base = root();
        StudioFrame f = StudioFrame.input("D","same","另一端提交 😀",null);
        JSONObject projection = new JSONObject().put("projection",true).put("target_grant","g-D")
            .put("id","delivery-copy").put("sender","u").put("frame",f.outgoing());
        JSONArray page = new JSONArray().put(reply(f,"result","result","完成")).put(projection)
            .put(reply(f,"late","progress","{\"state\":\"running\"}"))
            .put(reply(f,"stale","result","旧授权").put("source_grant","old"));
        AtomicInteger legacy = new AtomicInteger();
        for (int attempt = 0; attempt < 2; attempt++) {
            CountDownLatch ack = new CountDownLatch(1);
            AtomicReference<StudioChannel> channel = new AtomicReference<>();
            StudioPhone phone = new StudioPhone((path,method,body) -> { throw new AssertionError(path); },
                (op, body) -> {
                    if (op.equals("roster")) return ok(roster());
                    if (op.equals("poll")) {
                        assertTrue(body.getBoolean("sync_inputs"));
                        return ok(new JSONObject().put("messages",page).put("delivery_version",2));
                    }
                    if (op.equals("ack")) {
                        assertEquals(3,body.getJSONArray("ids").length());
                        assertFalse(body.toString().contains("stale"));
                        ack.countDown();
                        return ok(new JSONObject());
                    }
                    throw new AssertionError(op);
                });
            androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
                StudioChannel c = new StudioChannel(phone,"A","u",() -> true,
                    (login,peer,data,file,frame,authority,done) -> legacy.incrementAndGet(),base,Runnable::run);
                channel.set(c);
                c.refresh();
            });
            assertTrue(ack.await(6,TimeUnit.SECONDS));
            AtomicReference<StudioInbox.Room> room = new AtomicReference<>();
            CountDownLatch closed = new CountDownLatch(1);
            InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
                StudioChannel c = channel.get();
                room.set(c.inbox.devices.get("D").room("same"));
                c.enqueueMail(closed::countDown);
                c.close();
            });
            assertTrue(closed.await(3, TimeUnit.SECONDS));
            assertEquals(1,room.get().turns.size());
            assertEquals("已完成", room.get().find(f.id).status);
            assertEquals("完成", room.get().find(f.id).response);
            assertEquals(attempt == 0 ? 1 : 0,room.get().unread);
            assertEquals(0, legacy.get());
        }
    }

    @Test public void failedDownloadsDeferAndLostAckDoesNotDuplicateAfterPaging() throws Exception {
        File base = root();
        StudioFrame request = StudioFrame.input("D","exports","export",null);
        JSONArray batch = new JSONArray();
        JSONObject metadata = new JSONObject().put("name","table.csv").put("size",3).put("kind","file");
        for (int i = 0; i < 32; ++i) {
            JSONObject row = reply(request,"share"+i,"attachment","file").put("attachment",metadata).put("file_id",OBJECT);
            row.getJSONObject("frame").remove("replyTo");
            batch.put(row);
        }
        JSONObject received = batch.getJSONObject(0);
        AtomicInteger page = new AtomicInteger(), downloads = new AtomicInteger(), ack = new AtomicInteger();
        CountDownLatch replay = new CountDownLatch(1);
        StudioPhone phone = new StudioPhone((path,method,data) -> { throw new AssertionError(path); },
            (op,body) -> {
                switch (op) {
                    case "roster": return ok(roster());
                    case "poll":
                        int index = page.incrementAndGet();
                        JSONObject result = new JSONObject().put("delivery_version",2);
                        if (index == 1) return ok(result.put("messages",batch).put("more",true).put("next_cursor","next"));
                        if (index == 2) assertEquals("next",body.getString("after"));
                        return ok(result.put("messages",new JSONArray().put(received)));
                    case "defer":
                        assertEquals(32,body.getJSONArray("ids").length());
                        assertEquals(0,ack.get());
                        return ok(new JSONObject());
                    case "download":
                        return ok(new JSONObject().put("read_url",URL).put("attachment",metadata));
                    case "ack":
                        assertEquals(1,body.getJSONArray("ids").length());
                        assertEquals("share0",body.getJSONArray("ids").getString(0));
                        assertEquals(33,downloads.get());
                        if (ack.incrementAndGet() == 1) throw new IOException("lost ACK");
                        replay.countDown();
                        return ok(new JSONObject());
                    default: throw new AssertionError(op);
                }
            },(step,target,live) -> {
                if (downloads.incrementAndGet() <= 32) return 503;
                Files.write(target.toPath(),new byte[]{1,2,3});
                return 200;
            });
        AtomicReference<StudioChannel> ref = new AtomicReference<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            StudioChannel c = new StudioChannel(phone,"A","u",() -> true,
                (l,p,b,file,frame,a,done) -> { throw new AssertionError("wrong route"); },base,Runnable::run);
            ref.set(c);
            c.refresh();
        });
        boolean finished = replay.await(10,TimeUnit.SECONDS);
        AtomicReference<StudioInbox.Room> room = new AtomicReference<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            room.set(ref.get().inbox.devices.get("D").room("exports"));
            ref.get().close();
        });
        assertTrue(finished);
        assertEquals(1,room.get().turns.size());
        assertEquals(1,room.get().unread);
        assertArrayEquals(new byte[]{1,2,3},Files.readAllBytes(room.get().turns.get(0).files.get(0).local.original.toPath()));
    }

    @Test public void mixedRosterSendsOnceAndNeverFallsBackOnRejection() throws Exception {
        File base = root();
        AtomicInteger nativeCalls = new AtomicInteger(), legacyCalls = new AtomicInteger();
        CountDownLatch ready = new CountDownLatch(1), settled = new CountDownLatch(1);
        StudioPhone phone = new StudioPhone((path,method,data) -> { throw new AssertionError(path); },
            (op,body) -> {
                if (op.equals("roster")) return ok(roster());
                if (op.equals("poll")) {
                    ready.countDown();
                    return ok(new JSONObject().put("messages",new JSONArray()));
                }
                assertEquals("send",op);
                assertEquals("D",body.getJSONObject("frame").getJSONObject("to").getString("device"));
                nativeCalls.incrementAndGet();
                return new StudioPhone.Reply(403,new JSONObject());
            });
        AtomicReference<StudioChannel> ref = new AtomicReference<>();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            StudioChannel c = new StudioChannel(phone,"A","u",() -> true,
                (login,peer,data,file,frame,allowed,done) -> {
                    assertEquals("im-T",peer);
                    legacyCalls.incrementAndGet();
                    done.accept(true);
                },base,Runnable::run);
            ref.set(c);
            c.refresh();
        });
        assertTrue(ready.await(5,TimeUnit.SECONDS));
        StudioChannel c = ref.get();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            for (StudioInbox.Device device : c.inbox.devices.values()) {
                device.sessions.put("42","test");
                try { c.submit(device,device.room("42"),"send",null); }
                catch (Exception e) { throw new AssertionError(e); }
            }
            c.enqueueMail(settled::countDown);
        });
        assertTrue(settled.await(5, TimeUnit.SECONDS));
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> {
            assertEquals("发送失败",c.inbox.devices.get("D").room("42").turns.get(0).status);
            assertEquals("已发送，等待回执",c.inbox.devices.get("T").room("42").turns.get(0).status);
            c.close();
        });
        assertEquals(1,nativeCalls.get());
        assertEquals(1,legacyCalls.get());
    }

    @Test public void ownerRouteRejectsAnotherEpochAndCannotClaimAnotherSource() throws Exception {
        try (StudioNative client = new StudioNative(roster().put("device","owner"))) {
            JSONObject to = new JSONObject().put("device","D").put("session","42").put("epoch","g-D");
            JSONObject route = new JSONObject().put("to",to);
            JSONObject op = MaiIMAdapter.operation("create").put("sessionRoute",route).put("id","req")
                .put("text","owner task");
            JSONObject accepted = client.call(op).getJSONObject("message");
            assertEquals("g-D",accepted.getString("target_grant"));
            assertEquals("owner",accepted.getJSONObject("frame").getJSONObject("from").getString("device"));
            to.put("epoch","another");
            assertEquals("refresh_roster",client.call(op).getString("error"));
            to.put("epoch","g-D");
            route.put("source_session","not-the-owner");
            assertEquals("invalid_route",client.call(op).getString("error"));
        }
    }

    @Test public void priorFileAcceptanceDoesNotUploadAgain() throws Exception {
        File dir = root();
        File file = new File(dir,"test.csv");
        Files.write(file.toPath(), new byte[]{1,2,3});
        StudioFrame.Attachment metadata = new StudioFrame.Attachment("test.csv","file",3);
        StudioFrame frame = StudioFrame.input("D","room","",metadata);
        AtomicInteger count = new AtomicInteger();
        try (MaiIMAdapter adapter = new MaiIMAdapter(roster(),(op,body) -> {
            count.incrementAndGet();
            assertEquals("upload",op);
            assertEquals(frame.id,body.getJSONObject("frame").getString("id"));
            assertEquals("g-D",body.getString("target_grant"));
            return ok(new JSONObject().put("accepted_id","already-accepted"));
        },(step,target,live) -> { throw new AssertionError("second upload"); }, () -> true)) {
            assertEquals("already-accepted",adapter.send(frame,StudioFiles.stored(dir,metadata),
                () -> true).getString("id"));
            assertEquals(1,count.get());
        }
    }
}
