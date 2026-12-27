package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

// Exercise the same adapter as the account picker without a test APK or network.
public final class MaiIMChatTest {
    private static class Sink implements ChatTransport.Receiver {
        @Override public void onIncomingMessage(RemoteIMMessage m) { fail("No uncommitted delivery"); }
    }

    @Test public void operationIsTheStableDraftIdAndAnUncertainSendIsNeverReplayed() throws Exception {
        java.util.List<JSONObject> requests = new java.util.concurrent.CopyOnWriteArrayList<>();
        CountDownLatch failed = new CountDownLatch(1);
        MaiIMChat chat = new MaiIMChat("u", (op, body) -> {
            requests.add(body);
            return new StudioPhone.Reply(503, new JSONObject());
        }, new Sink(), () -> true, step -> new JSONObject().put("action","send").put("body",step.getJSONObject("message")));
        RemoteIMMessage draft = new RemoteIMMessage("u", "peer", "您好",
            RemoteIMMessage.Direction.OUTGOING, RemoteIMMessage.Status.PENDING, 1, null, null);
        try {
            chat.sendMessage(draft, new RemoteIMClient.SendCompletion() {
                @Override public void onSuccess(String id, long created) { fail(); }
                @Override public void onError(int code, String message) { failed.countDown(); }
            });
            assertTrue(failed.await(3, TimeUnit.SECONDS));
            assertEquals(1, requests.size());
            assertEquals(draft.id(), requests.get(0).getString("operation"));
            assertEquals("peer", requests.get(0).getString("receiver"));
            assertEquals("", requests.get(0).getString("group_id"));
            assertEquals("您好", requests.get(0).getString("content"));
        } finally { chat.stop(); }
    }

    private JSONObject item(String id, String kind, String to, String group) throws Exception {
        return new JSONObject().put("delivery_id", id).put("kind", kind).put("sender","peer")
            .put("receiver", to).put("group_id", group).put("content", "你好").put("created", 1L).put("id", id);
    }

    @Test public void waitForCommitAndDeferFailedGroupUntrustedCustomAndWrongOwner() throws Exception {
        CompletableFuture<Boolean> saved = new CompletableFuture<>();
        CountDownLatch writing = new CountDownLatch(1), settled = new CountDownLatch(1);
        JSONArray rows = new JSONArray().put(item("a","text","u","")).put(item("b","text","","g"))
            .put(item("c","custom","u","")).put(item("d","text","other",""));
        java.util.List<String> calls = new java.util.concurrent.CopyOnWriteArrayList<>();
        AtomicBoolean active = new AtomicBoolean(true);
        MaiIMChat chat = new MaiIMChat("u", (op, body) -> {
            if ("connect".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("ok",true).put("user_id","u"));
            if ("preferences".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("rooms",new JSONArray()));
            if ("disconnect".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("ok", true));
            if ("poll".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("messages",rows));
            calls.add(op + body.getJSONArray("ids").join(","));
            if ("defer".equals(op)) settled.countDown();
            return new StudioPhone.Reply(200, new JSONObject().put("ok",true));
        }, new Sink() {
            @Override public CompletableFuture<Boolean> persist(RemoteIMMessage m, BooleanSupplier current) {
                assertEquals("a",m.remoteId());
                writing.countDown();
                return saved;
            }
            @Override public CompletableFuture<Boolean> persist(String owner, RemoteIMGroupMessage m, BooleanSupplier current) {
                assertEquals("g",m.groupId());
                return CompletableFuture.completedFuture(false);
            }
        }, active::get, step -> { throw new AssertionError(); });
        try {
            chat.start();
            assertTrue(writing.await(3, TimeUnit.SECONDS));
            assertTrue(calls.isEmpty());
            saved.complete(true);
            assertTrue(settled.await(3, TimeUnit.SECONDS));
            assertEquals(java.util.Arrays.asList("ack\"a\"", "defer\"b\",\"c\",\"d\""), calls);
        } finally { active.set(false); chat.stop(); }
    }

    @Test public void connectsBeforePollingAndRejectsIdentityMismatch() throws Exception {
        CountDownLatch called = new CountDownLatch(1);
        java.util.List<String> calls = new java.util.concurrent.CopyOnWriteArrayList<>();
        MaiIMChat chat = new MaiIMChat("u", (op, body) -> {
            calls.add(op); called.countDown();
            return new StudioPhone.Reply(200, new JSONObject().put("ok",true).put("user_id","other"));
        }, new Sink(), () -> true, step -> { throw new AssertionError(); });
        try {
            chat.start();
            assertTrue(called.await(2, TimeUnit.SECONDS));
            assertEquals("connect", calls.get(0));
            assertFalse(chat.ready());
        } finally { chat.stop(); }
    }

    @Test public void reconnectWatchAndRoomMutationsAreLoginBound() throws Exception {
        AtomicBoolean current = new AtomicBoolean(true);
        java.util.concurrent.atomic.AtomicInteger connects = new java.util.concurrent.atomic.AtomicInteger();
        CountDownLatch offline = new CountDownLatch(1), online = new CountDownLatch(1), watched = new CountDownLatch(1);
        CountDownLatch disconnected = new CountDownLatch(1);
        java.util.List<String> changes = new java.util.concurrent.CopyOnWriteArrayList<>();
        MaiIMChat chat = new MaiIMChat("u", (op, data) -> {
            JSONObject ok = new JSONObject().put("ok",true);
            switch (op) {
                case "connect":
                    if (connects.incrementAndGet() == 1) return new StudioPhone.Reply(503,ok);
                    ok.put("user_id","u"); break;
                case "disconnect": disconnected.countDown(); break;
                case "preferences": ok.put("rooms",new JSONArray().put(new JSONObject().put("room","group:g")
                    .put("muted",true).put("pinned",false))); break;
                case "watch":
                    assertTrue(data.getJSONArray("users").length() <= 100);
                    ok.put("cursor","c").put("status",new JSONObject().put("peer","online").put("stranger","online"))
                        .put("profiles",new JSONObject().put("peer","https://example.invalid/profile").put("stranger","foreign"));
                    break;
                case "poll": ok.put("messages",new JSONArray()); break;
                case "set-preferences":
                    assertEquals("g",data.getString("group_id")); assertFalse(data.has("receiver"));
                    assertTrue(data.getBoolean("pinned")); break;
                case "mute-member": changes.add(op + data.getInt("seconds")); break;
                default: changes.add(op);
            }
            return new StudioPhone.Reply(200,ok);
        }, new Sink() {
            @Override public void onChatConnection(ChatRooms owner, boolean active) {
                if (active) online.countDown(); else offline.countDown();
            }
            @Override public void onDirectory(ChatRooms r, java.util.Map<String,String> urls,
                    java.util.Map<String,RemoteIMClient.PresenceStatus> states) {
                assertFalse(urls.containsKey("stranger"));
                assertEquals(RemoteIMClient.PresenceStatus.ONLINE,states.get("peer"));
                watched.countDown();
            }
        },current::get,step -> {throw new AssertionError();});
        try {
            chat.observe(java.util.Collections.singletonList("peer"));
            chat.start();
            assertTrue(offline.await(3,TimeUnit.SECONDS));
            Thread.sleep(50);
            chat.reconnect();
            assertTrue(online.await(3,TimeUnit.SECONDS));
            assertTrue(watched.await(3,TimeUnit.SECONDS));
            assertTrue(chat.flags(true,"g").muted);
            chat.preference(true,"g",true,true).get(2,TimeUnit.SECONDS);
            assertTrue(chat.flags(true,"g").pinned && chat.flags(true,"g").muted);
            assertFalse(chat.flags(false,"g").muted);
            chat.avatar("https://example.invalid/self",current::get).get(2,TimeUnit.SECONDS);
            chat.invite("g",java.util.Collections.singletonList("peer")).get(2,TimeUnit.SECONDS);
            chat.mute("g","peer",60).get(2,TimeUnit.SECONDS);
            chat.mute("g","peer",0).get(2,TimeUnit.SECONDS);
            chat.recall("r").get(2,TimeUnit.SECONDS);
            chat.dismiss("g").get(2,TimeUnit.SECONDS);
            assertEquals(java.util.Arrays.asList("set-avatar","invite-members","mute-member60","mute-member0","recall","dismiss-group"),changes);
        } finally { chat.stop(); }
        assertTrue(disconnected.await(2,TimeUnit.SECONDS));
        assertFalse(chat.ready());
    }

    @Test public void recallAckWaitsForReplacementIncludingOwnCopy() throws Exception {
        CompletableFuture<Boolean> write = new CompletableFuture<>();
        CountDownLatch storing = new CountDownLatch(1), ack = new CountDownLatch(1);
        JSONObject changed = item("remote","text","peer","").put("sender","u").put("recalled",true)
            .put("content","消息已撤回").put("delivery_id","replacement");
        MaiIMChat chat = new MaiIMChat("u",(op,data) -> {
            JSONObject ok = new JSONObject().put("ok",true).put("user_id","u").put("rooms",new JSONArray());
            if ("poll".equals(op)) ok.put("messages",new JSONArray().put(changed));
            if ("ack".equals(op)) { assertEquals("replacement",data.getJSONArray("ids").getString(0)); ack.countDown(); }
            return new StudioPhone.Reply(200,ok);
        },new Sink(){
            @Override public CompletableFuture<Boolean> recall(String owner,String peer,String group,String id,
                    String sender,long time,BooleanSupplier current) {
                assertEquals("peer",peer); assertEquals("u",sender); assertEquals("remote",id);
                storing.countDown(); return write;
            }
        },()->true,step->{throw new AssertionError();});
        try {
            chat.start(); assertTrue(storing.await(2,TimeUnit.SECONDS)); assertEquals(1,ack.getCount());
            write.complete(true); assertTrue(ack.await(2,TimeUnit.SECONDS));
        } finally { chat.stop(); }
    }
}
