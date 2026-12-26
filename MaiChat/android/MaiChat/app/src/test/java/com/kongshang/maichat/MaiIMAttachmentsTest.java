package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public final class MaiIMAttachmentsTest {
    @Rule public final TemporaryFolder folder = new TemporaryFolder();
    private static final byte[] BYTES = new byte[]{1, 2, 3, 4};
    private static final String SHA = "9f64a747e1b97f131fabb6b447296c9b6f0201e79fb3c5356e6c77e89b6a806a";
    private RemoteIMMediaPaths paths() { return new RemoteIMMediaPaths(folder.getRoot()); }

    private RemoteIMMessage draft(String kind) throws Exception {
        File f = new File(folder.getRoot(), "fixture.jpg");
        Files.write(f.toPath(), BYTES);
        String p = f.getAbsolutePath();
        RemoteIMMessage m = new RemoteIMMessage("stable","", "me","friend","说明",
            RemoteIMMessage.Direction.OUTGOING,RemoteIMMessage.Status.PENDING,1,
            kind.equals("image") ? new RemoteIMImageAttachment(p,1,1,4) : null,
            kind.equals("voice") ? new RemoteIMVoiceAttachment(p,3) : null,
            kind.equals("file") ? new RemoteIMFileAttachment(p,"记录.txt","text/plain",4) : null,
            kind.equals("video") ? new RemoteIMVideoAttachment(p,"",7,20,20,4) : null, RemoteIMOrigin.HUMAN);
        m.setCaptionAbove(true);
        return m;
    }

    private static JSONObject ticket(String method) throws Exception {
        return new JSONObject().put("action",method).put("size",4).put("sha256",SHA)
            .put("url","https://owned.invalid/object");
    }

    private static final class Sink implements ChatTransport.Receiver {
        final CompletableFuture<RemoteIMMessage> incoming = new CompletableFuture<>();
        final CompletableFuture<Boolean> committed = new CompletableFuture<>();
        @Override public void onIncomingMessage(RemoteIMMessage m) { fail(); }
        @Override public CompletableFuture<Boolean> persist(RemoteIMMessage m,BooleanSupplier valid) {
            incoming.complete(m);
            return committed;
        }
    }

    private static final class Receipt implements RemoteIMClient.SendCompletion {
        final CompletableFuture<String> result = new CompletableFuture<>();
        @Override public void onSuccess(String id,long created) { result.complete(id); }
        @Override public void onError(int code,String detail) { result.complete("failed"); }
    }

    @Test public void allDirectMediaUseOneTicketThenOneSendOnTheOriginalOperation() throws Exception {
        for (String kind : new String[]{"image","file","voice","video"}) {
            List<String> calls = new ArrayList<>();
            MaiIMAttachments media = new MaiIMAttachments(paths(), (request, file, valid) -> {
                calls.add(request.getString("method"));
                assertEquals(3,request.getJSONObject("headers").length());
                assertArrayEquals(BYTES,Files.readAllBytes(file.toPath()));
                return 200;
            }, () -> true);
            MaiIMChat chat = new MaiIMChat("me", (op, body) -> {
                calls.add(op);
                assertEquals("stable",body.getString("operation"));
                assertEquals("说明",body.getString("content"));
                assertTrue(body.getBoolean("caption_above"));
                JSONObject meta = body.getJSONObject("attachment");
                assertEquals(kind,meta.getString("kind"));
                assertEquals(SHA,meta.getString("sha256"));
                assertEquals(kind.equals("voice") ? 3 : kind.equals("video") ? 7 : 0, meta.optInt("duration"));
                return new StudioPhone.Reply(200,new JSONObject());
            }, new Sink(), () -> true, step -> {
                String op = step.getString("action");
                JSONObject body = step.getJSONObject("message");
                if (op.equals("start")) return new JSONObject().put("action","upload").put("body",body);
                if (op.equals("upload")) return ticket("PUT").put("body",body.put("file_id","object"));
                assertEquals("object",body.getString("file_id"));
                return new JSONObject().put("action","accepted").put("id","sent").put("created",2);
            }, media);
            try {
                Receipt done = new Receipt();
                chat.sendMessage(draft(kind),done);
                assertEquals("sent",done.result.get(3,TimeUnit.SECONDS));
                assertEquals(java.util.Arrays.asList("upload","PUT","send"),calls);
            } finally { chat.stop(); }
        }
    }

    @Test public void corruptDownloadsNeverReachHistoryOrLeavePartialFiles() throws Exception {
        MaiIMAttachments media = new MaiIMAttachments(paths(), (request, file, valid) -> {
            Files.write(file.toPath(),new byte[]{1, 2, 3, 5});
            return 200;
        }, () -> true);
        try {
            media.incoming(message(), ticket("GET"), "me","friend");
            fail("same-size corrupt original");
        } catch (IOException expected) {}
        assertEquals(0, paths().directory("Incoming","Files").list().length);
    }

    private static JSONObject message() throws Exception {
        return new JSONObject().put("id","i").put("created",2).put("delivery_id","d")
            .put("sender","friend").put("receiver","me").put("group_id","")
            .put("kind","file").put("file_id","object").put("content","说明").put("caption_above",true)
            .put("attachment",new JSONObject().put("kind","file").put("name","记录.txt")
                .put("size",4).put("sha256",SHA));
    }

    @Test public void originalAndCaptionMustCommitBeforeAck() throws Exception {
        Sink sink = new Sink();
        CompletableFuture<String> settled = new CompletableFuture<>();
        MaiIMAttachments media = new MaiIMAttachments(paths(),(request,file,valid) -> {
            assertEquals("GET",request.getString("method"));
            assertEquals(0,request.getJSONObject("headers").length());
            Files.write(file.toPath(),BYTES);
            return 200;
        },() -> true);
        MaiIMChat chat = new MaiIMChat("me",(op,body)-> {
            if (op.equals("poll")) return new StudioPhone.Reply(200,new JSONObject().put("messages",new JSONArray().put(message())));
            if (!op.equals("download")) settled.complete(op);
            return new StudioPhone.Reply(200,new JSONObject().put("ok",true));
        },sink,()->true,step -> ticket("GET"),media);
        try {
            chat.start();
            RemoteIMMessage row=sink.incoming.get(4,TimeUnit.SECONDS);
            assertTrue(row.captionAbove());
            assertEquals("说明",row.text());
            assertEquals("记录.txt",row.fileAttachment().fileName());
            assertArrayEquals(BYTES,Files.readAllBytes(new File(row.fileAttachment().localPath()).toPath()));
            assertFalse(settled.isDone());
            sink.committed.complete(true);
            assertEquals("ack",settled.get(3,TimeUnit.SECONDS));
        } finally { chat.stop(); }
    }

    @Test public void quoteRoundTripsAsStructuredTextWithoutSendingAnotherMessage() throws Exception {
        JSONObject returned = new JSONObject();
        AtomicInteger sends = new AtomicInteger();
        Sink sink = new Sink();
        RemoteIMQuote quote = new RemoteIMQuote("ref","friend","原文","text");
        MaiIMChat chat = new MaiIMChat("me",(op,body)-> {
            if ("send".equals(op)) {
                sends.incrementAndGet();
                returned.put("quote",body.getJSONObject("quote"));
            }
            if ("poll".equals(op)) {
                returned.put("id","i").put("delivery_id","d").put("sender","friend")
                    .put("receiver","me").put("group_id","").put("created",3).put("content","reply").put("kind","text");
                return new StudioPhone.Reply(200,new JSONObject().put("messages",new JSONArray().put(returned)));
            }
            return new StudioPhone.Reply(200,new JSONObject().put("ok",true));
        },sink,()->true,step -> "start".equals(step.getString("action"))
            ? new JSONObject().put("action","send").put("body",step.getJSONObject("message"))
            : new JSONObject().put("action","accepted").put("id","sent").put("created",2));
        try {
            Receipt done = new Receipt();
            RemoteIMMessage text=draft("text");
            text.setQuote(quote);
            chat.sendMessage(text,done);
            assertEquals("sent",done.result.get(3,TimeUnit.SECONDS));
            chat.start();
            assertEquals(quote,sink.incoming.get(3,TimeUnit.SECONDS).quote());
            sink.committed.complete(true);
            assertEquals(1,sends.get());
        } finally { chat.stop(); }
    }
}
