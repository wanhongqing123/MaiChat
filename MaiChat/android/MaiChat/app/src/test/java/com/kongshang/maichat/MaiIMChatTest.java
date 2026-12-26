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
}
