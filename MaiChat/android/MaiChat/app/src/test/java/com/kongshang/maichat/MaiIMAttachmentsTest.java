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

    @Test public void directAndGroupMediaUseOneTicketThenOneSendOnTheOriginalOperation() throws Exception {
        for (boolean group : new boolean[]{false,true})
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
                assertEquals(group ? "room" : "",body.getString("group_id"));
                assertEquals(group ? "" : "friend",body.getString("receiver"));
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
                if (group) chat.sendMessage(new RemoteIMGroupMessage("stable","","room","me","说明",1,
                    RemoteIMGroupMessage.Status.PENDING).withMedia(draft(kind)),done);
                else chat.sendMessage(draft(kind),done);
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
            if (op.equals("connect")) return new StudioPhone.Reply(200,new JSONObject().put("ok",true).put("user_id","me"));
            if (op.equals("preferences")) return new StudioPhone.Reply(200,new JSONObject().put("rooms",new JSONArray()));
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
            if (op.equals("connect")) return new StudioPhone.Reply(200,new JSONObject().put("ok",true).put("user_id","me"));
            if (op.equals("preferences")) return new StudioPhone.Reply(200,new JSONObject().put("rooms",new JSONArray()));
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

    @Test public void groupHistoryDownloadsOnceWithoutDeliveryAck() throws Exception {
        List<String> calls = new java.util.concurrent.CopyOnWriteArrayList<>();
        MaiIMAttachments media = new MaiIMAttachments(paths(),(step,file,valid) -> {
            Files.write(file.toPath(), BYTES); return 200;
        },()->true);
        java.util.concurrent.CountDownLatch ready = new java.util.concurrent.CountDownLatch(1);
        JSONObject row = message().put("group_id","room").put("receiver","");
        row.remove("delivery_id");
        MaiIMChat chat = new MaiIMChat("me",(op,body) -> {
            calls.add(op);
            JSONObject ok = new JSONObject().put("ok",true).put("user_id","me")
                .put("rooms",new JSONArray()).put("messages",new JSONArray());
            if ("poll".equals(op)) ready.countDown();
            if ("history".equals(op)) {
                assertEquals("room",body.getString("group_id")); assertEquals(20,body.getInt("count"));
                assertEquals("earlier",body.getString("before"));
                ok.put("messages",new JSONArray().put(row)).put("more",true).put("next_cursor","next");
            }
            return new StudioPhone.Reply(200,ok);
        },new Sink(),()->true,call->ticket("GET"),media);
        try {
            chat.start(); assertTrue(ready.await(2,TimeUnit.SECONDS));
            ChatRooms.Page page = chat.history("room","earlier",()->true).get(2,TimeUnit.SECONDS);
            assertEquals("next",page.before); assertEquals(1,page.messages.size());
            RemoteIMMessage m = page.messages.get(0).media();
            assertArrayEquals(BYTES,Files.readAllBytes(new File(m.fileAttachment().localPath()).toPath()));
            assertFalse(calls.contains("ack")); assertFalse(calls.contains("defer"));
        } finally { chat.stop(); }
    }
}
