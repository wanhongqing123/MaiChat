package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ExecutorService;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.shadow.api.Shadow;
import org.robolectric.util.ReflectionHelpers;
import org.robolectric.util.ReflectionHelpers.ClassParameter;

/** Actual source reducer/actions with owned transport and a deterministic actor queue.
 * No source fields are patched: incoming display DTOs exercise the production
 * selection, receipt, request and publication code. Native/network I/O is replaced.
 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {MaiCodexSourceActorTest.OwnedBackend.class,
    MaiCodexSourceActorTest.OwnedBridge.class, MaiCodexSourceActorTest.OwnedAuth.class,
    MaiCodexSourceActorTest.ProjectionInterleave.class})
public final class MaiCodexSourceActorTest {
    private static final String A = "owned-thread-a", B = "owned-thread-b";
    private static final String MESSAGE = "owned-tool-message", PART = "owned-tool-part";
    private Context context;
    private RemoteIMSessionController session;
    private MaiAndroidAccountTools environment;
    private MaiCodexConversations source;
    private File root;

    @Before public void setUp() throws Exception {
        OwnedBackend.instances.clear();
        ProjectionInterleave.beforeProject = null;
        context = ApplicationProvider.getApplicationContext();
        root = Files.createTempDirectory(context.getCacheDir().toPath(), "owned-codex-source-").toFile();
        session = new RemoteIMSessionController(new LocalSettingsStore(new File(root, "settings")),
            new LocalChatHistoryStore(new File(root, "history")));
        session.login("owned-im");
        MaiChatAuthClient auth = new MaiChatAuthClient(context);
        ReflectionHelpers.setField(auth, "accountSessionGeneration", 7L);
        environment = new MaiAndroidAccountTools(context, auth, session, ticket -> false,
            action -> { throw new AssertionError("Source fixture must not execute an IM effect"); });
        source = ReflectionHelpers.callConstructor(MaiCodexConversations.class,
            ClassParameter.from(Context.class, context), ClassParameter.from(MaiAndroidAccountTools.class, environment));
        backend().drain();
        readyAndCatalog(backend(), JSONObject.NULL);
    }

    @After public void tearDown() throws Exception {
        ProjectionInterleave.beforeProject = null;
        environment.revoke();
        // Shadows own no HandlerThread/native engine. Complete only after account
        // revocation so a pending reconnect cannot construct another owner here.
        for (OwnedBackend backend : new ArrayList<>(OwnedBackend.instances)) backend.finishClose();
        for (String field : new String[]{"ioExecutor", "messageHistoryExecutor"}) {
            ExecutorService executor = ReflectionHelpers.getField(session, field);
            if (executor != null) executor.shutdownNow();
        }
        try (java.util.stream.Stream<java.nio.file.Path> files = Files.walk(root.toPath())) {
            for (java.nio.file.Path path : (Iterable<java.nio.file.Path>) files.sorted(Collections.reverseOrder())::iterator)
                Files.deleteIfExists(path);
        }
    }

    @Test public void acceptedDraftEditSurvivesAQueuedSelectionChange() throws Exception {
        selectAndResume(A);
        long epoch = source.snapshot().epoch;
        assertTrue(source.editDraft(A, epoch, "A's unsent draft") > 0);
        source.select(B); // Neither queued actor action has run yet.
        backend().drain();
        resumeReply(B);
        source.select(A);
        backend().drain();
        assertEquals(A, source.snapshot().selected);
        assertEquals("A's unsent draft", source.snapshot().draft);
    }

    @Test public void abandonedToolReadCanBeRequestedAgainAfterABA() throws Exception {
        selectAndResume(A);
        display(A, toolMessage());
        MessagePresentation.ToolField original = outputField();
        source.detail(original.source, original.name, false, source.snapshot().epoch);
        backend().drain();
        assertEquals(1, backend().commands("tool_field").size());
        JSONObject abandoned = backend().last("tool_field");

        source.select(B); backend().drain(); resumeReply(B);
        source.select(A); backend().drain();
        // A late response from the discarded lease must not consume the next
        // read or leave the cached field permanently marked as loading.
        display(A, json("type", "tool_page", "requestId", abandoned.getString("request_id"),
            "text", "retired response", "cursor", "", "hasMore", false));
        MessagePresentation.ToolField current = outputField();
        assertFalse(current.loading);
        assertFalse(current.shown.contains("retired response"));
        source.detail(current.source, current.name, false, source.snapshot().epoch);
        backend().drain();
        assertEquals(2, backend().commands("tool_field").size());
        assertNotEquals(abandoned.getString("request_id"), backend().last("tool_field").getString("request_id"));
    }

    @Test public void retiredRunningFieldReplyCannotOverwriteTheCompletedReadOwner() throws Exception {
        selectAndResume(A);
        JSONObject running = toolMessage();
        running.getJSONObject("value").getJSONArray("parts").getJSONObject(0)
            .put("state", "running").put("detailRevision", "running");
        display(A, running);
        MessagePresentation.ToolField first = outputField();
        source.detail(first.source, first.name, false, source.snapshot().epoch);
        backend().drain();
        String retiredRequest = backend().last("tool_field").getString("request_id");
        assertTrue(outputField().loading);

        // Completion retires the previous cache while preserving the native
        // message/part identity. The next user read owns a fresh field state.
        display(A, toolMessage());
        MessagePresentation.ToolField completed = outputField();
        assertFalse(completed.loading);
        source.detail(completed.source, completed.name, false, source.snapshot().epoch);
        backend().drain();
        assertEquals(2, backend().commands("tool_field").size());
        String currentRequest = backend().last("tool_field").getString("request_id");
        assertNotEquals(retiredRequest, currentRequest);
        assertTrue(outputField().loading);

        display(A, json("type", "tool_page", "requestId", retiredRequest,
            "text", "retired running output", "cursor", "", "hasMore", false));
        assertTrue("the retired response cannot acknowledge the newer read", outputField().loading);
        assertFalse(outputField().shown.contains("retired running output"));

        JSONObject currentPage = json("type", "tool_page", "requestId", currentRequest,
            "text", "owned completed output", "cursor", "", "hasMore", false);
        display(A, currentPage);
        assertFalse(outputField().loading);
        assertEquals("owned completed output", outputField().shown);
        display(A, currentPage); // A duplicate native delivery cannot append it twice.
        assertEquals("owned completed output", outputField().shown);
    }

    @Test public void rejectedHistoryAndLiveAdmissionReleaseLoadingAndAllowFreshReads() throws Exception {
        selectAndResume(A);
        OwnedBackend actor = backend();
        // Finish the initial native reads so only the deliberately rejected
        // request can own the loading indicator in each part of this scenario.
        display(A, json("type", "history", "requestId", actor.last("history").getString("request_id"),
            "messages", new JSONArray(), "cursor", "owned-history-cursor", "hasMore", true));
        display(A, json("type", "live", "requestId", actor.last("live_snapshot").getString("request_id"),
            "messages", new JSONArray(), "removed", new JSONArray(), "busy", false, "turnId", ""));
        assertFalse(source.snapshot().loading);

        actor.rejectNextCommand = "history";
        source.older(source.snapshot().epoch); actor.drain();
        String rejectedHistory = actor.last("history").getString("request_id");
        assertFalse("queue rejection emits no later event to retire this read", source.snapshot().loading);
        assertTrue(source.snapshot().hasMore);
        int historyRequests = actor.commands("history").size();
        source.older(source.snapshot().epoch); actor.drain();
        assertEquals(historyRequests + 1, actor.commands("history").size());
        String retriedHistory = actor.last("history").getString("request_id");
        assertNotEquals(rejectedHistory, retriedHistory);
        display(A, json("type", "history", "requestId", retriedHistory, "messages", new JSONArray(),
            "cursor", "owned-next-history-cursor", "hasMore", true));
        assertFalse(source.snapshot().loading);

        JSONObject unmountedDelta = json("type", "delta", "messageId", "owned-unmounted-message",
            "partId", "owned-unmounted-part", "text", "native continuation");
        actor.rejectNextCommand = "live_snapshot";
        display(A, unmountedDelta);
        String rejectedLive = actor.last("live_snapshot").getString("request_id");
        assertFalse("rejected resync cannot leave a permanent live-read owner", source.snapshot().loading);
        int liveRequests = actor.commands("live_snapshot").size();
        display(A, unmountedDelta);
        assertEquals(liveRequests + 1, actor.commands("live_snapshot").size());
        String retriedLive = actor.last("live_snapshot").getString("request_id");
        assertNotEquals(rejectedLive, retriedLive);
        display(A, json("type", "live", "requestId", retriedLive, "messages", new JSONArray(),
            "removed", new JSONArray(), "busy", false, "turnId", ""));
        assertFalse(source.snapshot().loading);
    }

    @Test public void repeatedReconnectWhileDestroyIsBusyStartsOnlyOneReplacement() throws Exception {
        selectAndResume(A);
        OwnedBackend original = backend();
        source.reconnect(); source.reconnect();
        assertEquals("destroy is still busy", 1, OwnedBackend.instances.size());
        assertTrue(original.closing);
        original.finishClose();
        assertEquals(2, OwnedBackend.instances.size());
        backend().drain();
        readyAndCatalog(backend(), JSONObject.NULL);
        assertEquals("a second completion must not orphan a runtime", 2, OwnedBackend.instances.size());
    }

    @Test public void catalogContinuesWithTheOriginalNativeCursor() throws Exception {
        OwnedBackend actor = backend();
        actor.emit(event("catalog", "", "owned-page-one", json("items", new JSONArray(), "next_cursor", "owned-native-cursor")));
        actor.drain();
        JSONObject next = actor.last("catalog");
        assertEquals("owned-native-cursor", next.getString("cursor"));
        actor.emit(event("catalog", "", next.getString("request_id"), json("items", new JSONArray().put(
            json("id", "owned-older-thread", "title", "Older native page")), "next_cursor", JSONObject.NULL)));
        actor.drain();
        boolean found = false;
        for (MaiCodexConversations.Session row : source.snapshot().sessions)
            found |= row.id.equals("owned-older-thread");
        assertTrue("older native catalog entries must remain selectable", found);
    }

    @Test public void requestingAnotherSelectionImmediatelyInvalidatesTheOldSnapshot() throws Exception {
        selectAndResume(A);
        MaiCodexConversations.Snapshot original = source.snapshot();
        assertTrue(source.current(original));
        source.select(B);
        assertFalse("invalidate before the actor reaches selection", source.current(original));
        assertSame("actor selection has not executed", original, source.snapshot());
        backend().drain();
        assertEquals(B, source.snapshot().selected);
    }

    @Test public void publicationInterleaveCannotStampAWithBsSelectionLease() throws Exception {
        selectAndResume(A);
        display(A, toolMessage());
        long originalEpoch = source.snapshot().epoch;
        ProjectionInterleave.beforeProject = () -> source.select(B);
        source.disclose("owned-disclosure", true, originalEpoch);
        backend().runOne(); // Actual A publication selects B from the projection hook.
        MaiCodexConversations.Snapshot interleaved = source.snapshot();
        assertEquals(A, interleaved.selected);
        assertEquals(originalEpoch, interleaved.epoch);
        assertFalse(source.current(interleaved));
        source.send("must never reach B", interleaved.epoch);
        backend().drain();
        assertEquals(B, source.snapshot().selected);
        assertTrue(backend().commands("send").isEmpty());
    }

    @Test public void acceptedSendKeepsItsCapturedThreadWhenNavigationQueuesBehindIt() throws Exception {
        selectAndResume(A);
        long epoch = source.snapshot().epoch;
        source.send("send to original A", epoch);
        source.select(B);
        backend().drain();
        JSONObject sent = backend().last("send");
        assertEquals(A, sent.getString("thread_id"));
        assertEquals("send to original A", sent.getString("text"));
    }

    @Test public void retiredRuntimeReleasesPendingInputWithoutResendingItsDraft() throws Exception {
        selectAndResume(A);
        source.editDraft(A, source.snapshot().epoch, "unconfirmed input"); backend().drain();
        source.send("unconfirmed input", source.snapshot().epoch); backend().drain();
        assertTrue(source.snapshot().sending);
        OwnedBackend original = backend();
        source.reconnect(); original.finishClose(); backend().drain();
        assertFalse(source.snapshot().sending);
        assertEquals("unconfirmed input", source.snapshot().draft);
        assertFalse(source.snapshot().error.isEmpty());
        assertTrue("retirement never automatically repeats a write", backend().commands("send").isEmpty());
    }

    @Test public void retiredRuntimeReleasesAnUnconfirmedCreateRequest() throws Exception {
        source.create(AIAssistantModelSettings.OPENAI_MODEL, "low"); backend().drain();
        assertTrue(source.snapshot().creating);
        OwnedBackend original = backend();
        source.reconnect(); original.finishClose(); backend().drain();
        assertFalse(source.snapshot().creating);
        assertTrue("retirement never automatically repeats a creation", backend().commands("start").isEmpty());
    }

    private OwnedBackend backend() { return OwnedBackend.instances.get(OwnedBackend.instances.size() - 1); }
    private void readyAndCatalog(OwnedBackend actor, Object cursor) throws Exception {
        actor.emit(event("ready", "", "", json())); actor.drain();
        actor.emit(event("catalog", "", actor.last("catalog").getString("request_id"),
            json("items", new JSONArray().put(json("id", A, "title", "Owned A")).put(json("id", B, "title", "Owned B")),
                "next_cursor", cursor)));
        actor.drain();
    }
    private void selectAndResume(String thread) throws Exception {
        source.select(thread); backend().drain(); resumeReply(thread);
        assertEquals(thread, source.snapshot().selected);
        assertTrue(source.snapshot().ready);
    }
    private void resumeReply(String thread) throws Exception {
        JSONObject resume = backend().last("resume");
        assertEquals(thread, resume.getString("thread_id"));
        backend().emit(event("session_started", thread, resume.getString("request_id"), json())); backend().drain();
        display(thread, json("type", "model", "requestId", backend().last("model_configuration").getString("request_id"),
            "model", AIAssistantModelSettings.OPENAI_MODEL, "effort", "low"));
    }
    private void display(String thread, JSONObject value) throws Exception {
        backend().emit(event("owned_display", thread, "", json()).put("display", new JSONArray().put(value)));
        backend().drain();
    }
    private static JSONObject toolMessage() throws Exception {
        return json("type", "message", "value", json("id", MESSAGE, "role", "assistant", "created", 1L,
            "turnId", "owned-turn", "parts", new JSONArray().put(json("id", PART, "kind", "tool",
                "tool", "maichat_list_contacts", "state", "completed", "callId", PART, "turnId", "owned-turn",
                "detailsAvailable", true, "detailRevision", "completed"))));
    }
    private MessagePresentation.ToolField outputField() {
        for (MessagePresentation row : source.snapshot().rows) for (MessagePresentation.Block block : row.blocks) {
            List<MessagePresentation.Tool> tools = block instanceof MessagePresentation.ToolRun
                ? ((MessagePresentation.ToolRun) block).calls : block instanceof MessagePresentation.Tool
                ? Collections.singletonList((MessagePresentation.Tool) block) : Collections.emptyList();
            for (MessagePresentation.Tool tool : tools) for (MessagePresentation.ToolField field : tool.fields)
                if (field.name.equals("output")) return field;
        }
        throw new AssertionError("actual shared presentation did not expose the owned tool output field");
    }
    private static JSONObject event(String kind, String thread, String request, JSONObject payload) throws Exception {
        return json("kind", kind, "thread_id", thread, "request_id", request, "payload", payload);
    }
    private static JSONObject json(Object... values) throws Exception {
        JSONObject result = new JSONObject();
        for (int i = 0; i < values.length; i += 2) result.put((String) values[i], values[i + 1]);
        return result;
    }

    /** Scheduling/transport seam only; every queued action is production Source code. */
    @Implements(value = MaiAndroidCodexBackend.class, isInAndroidSdk = false)
    public static final class OwnedBackend {
        static final List<OwnedBackend> instances = new ArrayList<>();
        final ArrayDeque<Runnable> tasks = new ArrayDeque<>();
        final List<JSONObject> recorded = new ArrayList<>();
        final CompletableFuture<Void> retired = new CompletableFuture<>();
        Consumer<JSONObject> observer;
        boolean closing;
        String rejectNextCommand;
        @Implementation protected void __constructor__(Context ignored, MaiAndroidAccountTools owner) { instances.add(this); }
        @Implementation protected boolean execute(Runnable action) {
            if (closing) return false;
            tasks.add(action); return true;
        }
        @Implementation protected void open(Consumer<JSONObject> observer) { tasks.add(() -> this.observer = observer); }
        @Implementation protected void request(JSONObject command, Consumer<Boolean> admitted) {
            final JSONObject original;
            try { original = new JSONObject(command.toString()); }
            catch (Exception invalid) { throw new AssertionError(invalid); }
            tasks.add(() -> {
                recorded.add(original);
                // Like the native bounded queue's busy response: reject at
                // admission, leave the engine open, and emit no completion.
                boolean rejected = original.optString("command").equals(rejectNextCommand);
                if (rejected) rejectNextCommand = null;
                if (admitted != null) admitted.accept(!closing && !rejected);
            });
        }
        @Implementation protected boolean isClosing() { return closing; }
        @Implementation protected CompletableFuture<Void> close() { closing = true; return retired; }
        void finishClose() { closing = true; retired.complete(null); }
        void emit(JSONObject event) throws Exception {
            JSONObject packet = json("ok", true, "events", new JSONArray().put(event));
            tasks.add(() -> { assertNotNull("owned backend must be opened", observer); observer.accept(packet); });
        }
        void runOne() { assertFalse("expected an actor task", tasks.isEmpty()); tasks.remove().run(); }
        void drain() {
            int budget = 1000;
            while (!tasks.isEmpty()) { assertTrue("source actor failed to settle", budget-- > 0); runOne(); }
        }
        List<JSONObject> commands(String name) {
            List<JSONObject> matches = new ArrayList<>();
            for (JSONObject value : recorded) if (name.equals(value.optString("command"))) matches.add(value);
            return matches;
        }
        JSONObject last(String name) {
            List<JSONObject> matches = commands(name);
            assertFalse("missing actual source command: " + name, matches.isEmpty());
            return matches.get(matches.size() - 1);
        }
    }

    @Implements(value = MaiMobileCodexBridge.class, isInAndroidSdk = false)
    public static final class OwnedBridge {
        @Implementation protected static byte[] modelCatalog() throws Exception {
            return json("ok", true, "models", new JSONArray().put(json("id", AIAssistantModelSettings.OPENAI_MODEL,
                "provider", "openai", "reasoning_efforts", new JSONArray().put("low").put("high"))))
                .toString().getBytes(StandardCharsets.UTF_8);
        }
    }
    @Implements(value = MaiChatAuthClient.class, isInAndroidSdk = false)
    public static final class OwnedAuth {
        @Implementation protected String accountId() { return "owned-account"; }
    }

    /** One scheduling hook; ordinary rendering always delegates to the real projector. */
    @Implements(value = AIAssistantMessagePresentation.class, isInAndroidSdk = false)
    public static final class ProjectionInterleave {
        static Runnable beforeProject;
        @Implementation protected static MessagePresentation project(AIAssistantController.State state,
                JSONObject message, Set<String> expanded, AIAssistantMessagePresentation.MediaLookup lookup) {
            Runnable hook = beforeProject; beforeProject = null;
            if (hook != null) hook.run();
            return Shadow.directlyOn(AIAssistantMessagePresentation.class, "project",
                ClassParameter.from(AIAssistantController.State.class, state), ClassParameter.from(JSONObject.class, message),
                ClassParameter.from(Set.class, expanded), ClassParameter.from(AIAssistantMessagePresentation.MediaLookup.class, lookup));
        }
    }
}
