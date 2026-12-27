package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

// No network, SDK login or real session. Exercise authorization and replay
// boundaries through the same transport and persistence callbacks as the app.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class SessionRelayTest {
    private static JSONObject frame(String kind, String id, String reply) throws Exception {
        return new JSONObject().put("ns","maichat.session.relay").put("v",1)
            .put("kind",kind).put("id",id).put("text","hello").put("share","grant").put("replyTo",reply);
    }

    private static final class Fixture implements ChatTransport, ChatTransport.Receiver, StudioPhone.Mail {
        final AtomicInteger sent = new AtomicInteger(), confirmed = new AtomicInteger(), received = new AtomicInteger();
        JSONObject grant, pending;
        boolean reject, accepted, display, unknown, repeat, persist;
        String route, lastId, verifiedReply;
        RemoteIMMessage row;
        SessionRelay bind(String transport) {
            route = transport;
            Context context = ApplicationProvider.getApplicationContext();
            return new SessionRelay("owner",route,this,this,this,() -> true,
                context.getSharedPreferences(UUID.randomUUID().toString(), Context.MODE_PRIVATE), "friend"::equals);
        }
        @Override public void sendMessage(RemoteIMMessage draft, RemoteIMClient.SendCompletion done) { fail("ordinary"); }
        @Override public void sendMessage(RemoteIMGroupMessage draft, RemoteIMClient.SendCompletion done) { fail("group"); }
        @Override public void onIncomingMessage(RemoteIMMessage message) { fail("uncommitted"); }
        @Override public CompletableFuture<Boolean> persist(RemoteIMMessage message, BooleanSupplier current) {
            row = message;
            return CompletableFuture.completedFuture(persist && current.getAsBoolean());
        }
        @Override public void sendRelay(String owner, String peer, String id, String payload, BooleanSupplier current,
                RemoteIMClient.SendCompletion done) {
            assertEquals("friend",peer);
            assertTrue(current.getAsBoolean());
            assertTrue(SessionRelay.validPacket(payload,id));
            lastId = id;
            sent.incrementAndGet();
            if (unknown) done.onError(-1,"unknown"); else done.onSuccess(id,1);
        }
        @Override public StudioPhone.Reply post(String action, JSONObject body) throws Exception {
            assertEquals(route, body.getString("transport"));
            if (!action.equals("pending")) assertEquals("friend",body.getString("peer"));
            JSONObject reply = new JSONObject();
            switch (action) {
                case "prepare":
                    if (!repeat) reply.put("frame",frame("input", body.getString("id"),null));
                    break;
                case "receive":
                    received.incrementAndGet();
                    reply.put("accepted",accepted).put("display",display).put("replyTo",verifiedReply);
                    break;
                case "pending": reply.put("pending",new JSONArray().put(pending)); break;
                case "confirm": confirmed.incrementAndGet(); break;
                case "grant": grant = body; break;
                case "list": case "revoke": break;
                default: fail(action);
            }
            return new StudioPhone.Reply(reject ? 403 : 200, reply);
        }
    }

    @Test public void onlyExplicitlyAcceptedInputsAndCommittedCorrelatedRepliesAreSettled() throws Exception {
        for (String route : new String[]{"tencent","maiim"}) {
            Fixture f = new Fixture();
            try (SessionRelay relay = f.bind(route)) {
                UUID id = UUID.randomUUID();
                String input = frame("input",id.toString(),null).toString();
                assertFalse(relay.receive("owner","friend",input,1).get(3,TimeUnit.SECONDS));
                f.accepted = true;
                assertTrue(relay.receive("owner","friend",input,1).get(3,TimeUnit.SECONDS));
                assertNull(f.row);
                String reply = frame("result","result-id",id.toString()).toString();
                f.display = true;
                assertFalse(relay.receive("owner","friend",reply,2).get(3,TimeUnit.SECONDS));
                assertNull(f.row);
                assertTrue(relay.prepare("friend","grant",id,"hello").get(3,TimeUnit.SECONDS));
                assertEquals(id.toString(), f.lastId);
                f.verifiedReply = "different";
                assertFalse(relay.receive("owner","friend",reply,2).get(3,TimeUnit.SECONDS));
                assertNull(f.row);
                f.verifiedReply = id.toString();
                f.repeat = true;
                assertFalse(relay.prepare("friend","grant",id,"hello").get(3,TimeUnit.SECONDS));
                assertEquals(1, f.sent.get());
                assertFalse(relay.receive("owner","friend",reply,2).get(3,TimeUnit.SECONDS));
                f.persist = true;
                assertTrue(relay.receive("owner","friend",reply,2).get(3,TimeUnit.SECONDS));
                assertEquals("relay-result-id",f.row.remoteId());
                assertEquals(RemoteIMOrigin.MACHINE,f.row.origin());
                assertEquals("会话回复\nhello",f.row.text());
                f.reject = true;
                assertFalse(relay.receive("owner","friend",reply,2).get(3,TimeUnit.SECONDS));
            }
        }
    }

    @Test public void rejectsWrongLoginAndNonTextCapabilitiesBeforeNetwork() throws Exception {
        Fixture f = new Fixture();
        try (SessionRelay relay = f.bind("maiim")) {
            JSONObject input = frame("input","id",null);
            assertFalse(relay.receive("owner","unknown",input.toString(),1).get(3,TimeUnit.SECONDS));
            assertFalse(relay.receive("another","friend",input.toString(),1).get(3,TimeUnit.SECONDS));
            assertFalse(relay.receive("owner","friend",input.put("file","no").toString(),1).get(3,TimeUnit.SECONDS));
            assertFalse(relay.receive("owner","friend",frame("control","id","old").toString(),1).get(3,TimeUnit.SECONDS));
            assertEquals(0,f.received.get());
            assertEquals(0,f.sent.get());
        }
    }

    @Test public void confirmOnlyAfterSuccessAndNeverResubmitAnAmbiguousSend() throws Exception {
        for (boolean ambiguous : new boolean[]{false,true}) {
            Fixture f = new Fixture();
            f.pending = new JSONObject().put("peer","friend").put("frame",frame("receipt","ack","input"));
            f.unknown = ambiguous;
            try (SessionRelay relay = f.bind("tencent")) {
                ReflectionHelpers.callInstanceMethod(relay,"poll");
                ReflectionHelpers.callInstanceMethod(relay,"poll");
                assertEquals(1, f.sent.get());
                assertEquals(ambiguous ? 0 : 1, f.confirmed.get());
            }
        }
    }

    @Test public void onlyTheBoundTargetEpochIsGranted() throws Exception {
        Fixture f = new Fixture();
        try (SessionRelay relay = f.bind("maiim")) {
            for (String id : new String[]{"native","hcx_remote"}) {
                JSONObject session = new JSONObject().put("id",id).put("online",true)
                    .put("session_epoch","n").put("invoke_epoch","c")
                    .put("device_slot","mac").put("login_session_id","device-login");
                relay.grant("friend","alias",session).get(3,TimeUnit.SECONDS);
                assertTrue(f.grant.getBoolean("allow_text_result"));
                assertEquals(id.equals("native")?"n":"c",f.grant.getJSONObject("target").getString("epoch"));
                assertEquals(4,f.grant.getJSONObject("target").length());
            }
        }
    }
    @Test public void customPollCannotTurnIntoTextOrAGroupAndWaitsForTheConsumer() throws Exception {
        AtomicInteger routed = new AtomicInteger();
        CompletableFuture<Boolean> stored = new CompletableFuture<>();
        CompletableFuture<JSONArray> settlement = new CompletableFuture<>();
        CompletableFuture<Void> entered = new CompletableFuture<>();
        String body = frame("result", "ok", "input").toString();
        JSONArray rows = new JSONArray();
        for (String id : new String[]{"owned","foreign","group"}) {
            rows.put(new JSONObject().put("id",id).put("delivery_id",id).put("sender","friend")
                .put("receiver", id.equals("group") ? "" : "owner")
                .put("group_id", id.equals("group") ? "g" : "").put("created",1).put("kind","custom")
                .put("content",id.equals("foreign") ? "{}" : body));
        }
        MaiIMChat chat = new MaiIMChat("owner", (op, request) -> {
            if ("connect".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("ok",true).put("user_id","owner"));
            if ("preferences".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("rooms",new JSONArray()));
            if ("poll".equals(op)) return new StudioPhone.Reply(200, new JSONObject().put("messages",rows));
            if ("ack".equals(op)) settlement.complete(request.getJSONArray("ids"));
            return new StudioPhone.Reply(200,new JSONObject().put("ok",true));
        }, new ChatTransport.Receiver() {
            @Override public void onIncomingMessage(RemoteIMMessage message) { fail(); }
            @Override public CompletableFuture<Boolean> receiveRelay(String owner,String sender,String raw,long created) {
                assertEquals("friend",sender);
                assertEquals(body,raw);
                routed.incrementAndGet();
                entered.complete(null);
                return stored;
            }
        }, () -> true, step -> { throw new AssertionError(); });
        try {
            chat.start();
            entered.get(3, TimeUnit.SECONDS);
            assertFalse(settlement.isDone());
            stored.complete(true);
            assertEquals("[\"owned\"]",settlement.get(3,TimeUnit.SECONDS).toString());
            assertEquals(1,routed.get());
        } finally { chat.stop(); }
    }
}
