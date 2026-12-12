// Actual APK Rust Core -> owned loopback Responses supplier -> shared C++ DTO.
// The contacts result below is a JNI dispatch fixture, not Android account-service
// acceptance. No user account, IM operation, paid supplier or MaiAgent is created.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import android.os.SystemClock;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class CodexCoreLoopbackInstrumentedTest {
    private static final String PROMPT = "Owned APK loopback input";
    private static final String ANSWER = "Owned APK loopback answer";
    private static final String CONTACTS = "owned-jni-contacts-marker";
    private static final String CALL = "owned-readonly-contacts-call";
    private static final int BODY_LIMIT = 1024 * 1024;
    private static final long DEADLINE_MS = 45000;

    private static byte[] bytes(String value) { return value.getBytes(StandardCharsets.UTF_8); }
    private static String text(byte[] value) { return new String(value, StandardCharsets.UTF_8); }
    private static JSONObject object(byte[] value) throws Exception {
        assertNotNull("Native reply missing", value);
        return new JSONObject(text(value));
    }

    private static String failureLocation(String message, Throwable error) {
        // Preserve an actionable source location without copying exception
        // messages, which JSON/HTTP parsers can populate with provider bytes.
        for (StackTraceElement frame : error.getStackTrace())
            if (frame.getClassName().startsWith(CodexCoreLoopbackInstrumentedTest.class.getName()))
                return message + " at test line " + frame.getLineNumber();
        return message;
    }

    @Test public void originalInputReceiptAndHistorySurviveActualCoreResponse() throws Exception {
        Fixture fixture = new Fixture(false, false);
        try {
            fixture.open();
            fixture.startAndSend();
            fixture.await(() -> fixture.display("outcome", null) != null, "completed Core turn");
            assertCompletedTranscript(fixture);
            fixture.assertHistoryAndLive();
            assertEquals("One real Responses request", 1, fixture.supplier.requests.get());
            assertEquals("Plain answer must not dispatch a host tool", 0, fixture.toolCalls.get());
            fixture.closeSession();
        } finally { fixture.close(); }
    }

    @Test public void originalDynamicToolWaiterCallsV2HandlerAndReturnsOutputToCore() throws Exception {
        Fixture fixture = new Fixture(true, false);
        try {
            fixture.open();
            fixture.startAndSend();
            fixture.await(() -> fixture.display("outcome", null) != null, "Core tool continuation");
            assertCompletedTranscript(fixture);
            assertEquals("A single original dynamic call", 1, fixture.toolCalls.get());
            assertEquals("Original request then tool-output continuation", 2, fixture.supplier.requests.get());
            assertTrue("Core must send the fixture output back to the supplier", fixture.supplier.sawToolOutput.get());
            JSONObject invocation = fixture.invocation.get();
            assertNotNull("Trusted JNI invocation missing", invocation);
            assertEquals(fixture.thread, invocation.getString("sessionId"));
            assertEquals(fixture.display("outcome", null).getString("turnId"), invocation.getString("turnId"));
            assertFalse("A returned ticket is no longer executable",
                MaiMobileCodexBridge.invocationCurrent(invocation.getString("id")));
            fixture.assertHistoryAndLive();
            fixture.closeSession();
        } finally { fixture.close(); }
    }

    @Test public void interruptInvalidatesOriginalTicketAndDestroyWaitsForBlockedCallback() throws Exception {
        Fixture fixture = new Fixture(true, true);
        try {
            fixture.open();
            fixture.startAndSend();
            fixture.await(() -> fixture.entered.getCount() == 0, "original JNI callback barrier");
            String ticket = fixture.invocation.get().getString("id");
            assertTrue(MaiMobileCodexBridge.invocationCurrent(ticket));
            fixture.command("interrupt", "owned-stop");
            // request(interrupt) synchronously cancels the shared invocation;
            // the original Java owner stays retained behind the explicit barrier.
            assertFalse(MaiMobileCodexBridge.invocationCurrent(ticket));
            fixture.await(() -> fixture.display("outcome", null) != null, "original aborted turn");
            assertEquals("canceled", fixture.display("outcome", null).getString("state"));
            fixture.closeSession();
            assertEquals("Blocked callback must retain its owner", 2,
                MaiMobileCodexBridge.destroy(fixture.engine, 0));
            assertEquals(1, fixture.toolCalls.get());
            fixture.release.countDown();
        } finally { fixture.close(); }
        assertFalse("Canceled callback must not regain authority", fixture.currentAfterRelease.get());
        assertEquals("Late tool result must not restart Core", 1, fixture.supplier.requests.get());
        assertEquals("No callback reentry", 1, fixture.toolCalls.get());
    }

    private static void assertCompletedTranscript(Fixture fixture) throws Exception {
        JSONObject outcome = fixture.display("outcome", null);
        assertEquals("completed", outcome.getString("state"));
        JSONObject receipt = fixture.display("receipt", "owned-send");
        assertNotNull("Original input receipt missing", receipt);
        String userId = receipt.getString("messageId");
        assertFalse(userId.isEmpty());
        assertNotEquals("Core item ID must not be synthesized from the request", "owned-send", userId);
        JSONObject user = fixture.message(userId);
        assertNotNull("Receipt must identify the original displayed user item", user);
        assertEquals("user", user.getString("role"));
        assertEquals(PROMPT, messageText(user));
        JSONObject assistant = fixture.message("owned-loopback-answer");
        assertNotNull("Supplier item identity must survive Core and C++ projection", assistant);
        assertEquals("assistant", assistant.getString("role"));
        assertEquals(ANSWER, messageText(assistant));
        assertEquals(outcome.getString("turnId"), assistant.getString("turnId"));
        assertEquals(outcome.getString("turnId"), user.getString("turnId"));
        assertTrue("The exact host route must resolve credentials", fixture.keyResolutions.get() > 0);
        fixture.checkFailure();
    }

    private static String messageText(JSONObject message) throws Exception {
        StringBuilder value = new StringBuilder();
        JSONArray parts = message.getJSONArray("parts");
        for (int i = 0; i < parts.length(); ++i) {
            JSONObject part = parts.getJSONObject(i);
            if ("text".equals(part.getString("kind"))) value.append(part.getString("text"));
        }
        return value.toString();
    }

    private interface Condition { boolean ready() throws Exception; }

    private static final class Fixture implements AutoCloseable {
        final Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        final Object priorMaiAgent = AIAssistantController.initializedAccountToolOwner();
        final File root = new File(context.getNoBackupFilesDir(), "CodexCoreLoopbackOwned-" + UUID.randomUUID());
        final File store = new File(root, "store"), workspace = new File(root, "workspace");
        final String key = "owned-loopback-key-" + UUID.randomUUID();
        final AtomicReference<String> failure = new AtomicReference<>();
        final AtomicReference<JSONObject> invocation = new AtomicReference<>();
        final AtomicBoolean active = new AtomicBoolean(true), retired = new AtomicBoolean();
        final AtomicBoolean lateOwnerUse = new AtomicBoolean(), currentAfterRelease = new AtomicBoolean();
        final AtomicInteger keyResolutions = new AtomicInteger(), toolCalls = new AtomicInteger();
        final CountDownLatch entered = new CountDownLatch(1), release = new CountDownLatch(1);
        final List<JSONObject> displays = new ArrayList<>();
        final boolean tools, block;
        final Supplier supplier;
        // These owners are fields, retained across every destroy(0) busy result.
        final MaiMobileCodexBridge.Credentials credentials;
        final MaiMobileCodexBridge.ToolHandler handler;
        long host, engine;
        volatile String thread = "";
        boolean ready, closed;

        Fixture(boolean tools, boolean block) throws Exception {
            this.tools = tools; this.block = block;
            credentials = new MaiMobileCodexBridge.Credentials() {
                public boolean isCurrent(long generation, byte[] binding) {
                    if (retired.get()) lateOwnerUse.set(true);
                    boolean matches = generation == 17 && binding != null && "owned-route".equals(text(binding));
                    if (!matches) failure.compareAndSet(null, "Credential callback used an unexpected route");
                    return active.get() && matches;
                }
                public byte[] resolve(long generation, byte[] binding, boolean refresh) {
                    if (retired.get()) lateOwnerUse.set(true);
                    if (!isCurrent(generation, binding)) return null;
                    keyResolutions.incrementAndGet();
                    return bytes(key);
                }
            };
            handler = (name, arguments, metadata) -> {
                if (retired.get()) lateOwnerUse.set(true);
                try {
                    assertTrue("Unexpected host execution", this.tools);
                    assertEquals("maichat_list_contacts", text(name));
                    assertEquals(0, object(arguments).length());
                    assertEquals("One original call only", 1, toolCalls.incrementAndGet());
                    JSONObject trusted = object(metadata);
                    assertFalse(trusted.getString("id").isEmpty());
                    assertEquals(thread, trusted.getString("sessionId"));
                    assertFalse(trusted.getString("turnId").isEmpty());
                    assertEquals(CALL, trusted.getString("callId"));
                    assertEquals(workspace.getCanonicalPath(), trusted.getString("workspace"));
                    assertTrue(MaiMobileCodexBridge.invocationCurrent(trusted.getString("id")));
                    invocation.set(trusted);
                    entered.countDown();
                    if (this.block) {
                        assertTrue("Owned callback release deadline", release.await(120, TimeUnit.SECONDS));
                        currentAfterRelease.set(MaiMobileCodexBridge.invocationCurrent(trusted.getString("id")));
                    }
                    // Only this owned fixture supplies contacts; no Android
                    // account service is invoked or represented as accepted.
                    return bytes(new JSONObject().put("ok", true).put("output",
                        new JSONObject().put("contacts", new JSONArray().put(CONTACTS))).toString());
                } catch (Throwable error) {
                    failure.compareAndSet(null, failureLocation("Owned V2 tool callback assertion failed", error));
                    entered.countDown();
                    return bytes("{\"ok\":false,\"error\":\"Owned fixture failed\"}");
                }
            };
            supplier = new Supplier(key, tools, failure);
        }

        void open() throws Exception {
            assertTrue(store.mkdirs()); assertTrue(workspace.mkdirs());
            Files.write(new File(store, "environments.toml").toPath(), bytes("default=\"none\"\ninclude_local=false\n"));
            Files.write(new File(store, "config.toml").toPath(), bytes("respect_system_proxy=false\n"));
            assertFalse("Fresh storage has no Codex login", new File(store, "auth.json").exists());
            host = MaiMobileCodexBridge.createToolHost(handler);
            assertTrue(host > 0);
            engine = MaiMobileCodexBridge.create(context, host, credentials);
            assertTrue(engine > 0);
            JSONObject model = new JSONObject().put("id", "glm-5.4").put("wire_api", "responses")
                .put("base_url", supplier.baseUrl()).put("context_window", 1048576);
            JSONObject options = new JSONObject().put("storage_directory", store.getCanonicalPath())
                .put("workspace", workspace.getCanonicalPath()).put("account_generation", 17)
                .put("credential_binding", "owned-route").put("model", model);
            request(new JSONObject().put("command", "configure").put("account_id", "owned-loopback-account")
                .put("options", options));
            await(() -> ready, "native ready");
        }

        void startAndSend() throws Exception {
            command("start", "owned-start");
            await(() -> !thread.isEmpty(), "original session header");
            request(new JSONObject().put("command", "send").put("request_id", "owned-send")
                .put("thread_id", thread).put("text", PROMPT));
        }

        void request(JSONObject command) throws Exception {
            assertTrue("Native command admission failed", object(MaiMobileCodexBridge.request(engine,
                bytes(command.toString()))).getBoolean("ok"));
        }

        void command(String command, String requestId) throws Exception {
            JSONObject value = new JSONObject().put("command", command).put("request_id", requestId);
            if (!thread.isEmpty()) value.put("thread_id", thread);
            request(value);
        }

        void pump() throws Exception {
            checkFailure();
            JSONObject reply = object(MaiMobileCodexBridge.poll(engine));
            assertTrue("Native delivery failed", reply.getBoolean("ok"));
            assertFalse("Credential escaped into native delivery", reply.toString().contains(key));
            JSONArray events = reply.getJSONArray("events");
            for (int i = 0; i < events.length(); ++i) {
                JSONObject event = events.getJSONObject(i);
                String kind = event.getString("kind");
                assertFalse("Native asynchronous failure", "error".equals(kind) || "adapter_error".equals(kind));
                if ("ready".equals(kind)) ready = true;
                if ("session_started".equals(kind)) {
                    assertEquals("owned-start", event.getString("request_id"));
                    thread = event.getString("thread_id"); assertFalse(thread.isEmpty());
                }
                if ("session_closed".equals(kind)) {
                    assertEquals("owned-close", event.getString("request_id"));
                    assertEquals(thread, event.getString("thread_id")); closed = true;
                }
                if ("core_event".equals(kind) || "history_page".equals(kind) || "live_snapshot".equals(kind)) {
                    assertFalse("Android must consume only the common display DTO", event.has("payload"));
                    assertEquals(thread, event.getString("thread_id"));
                    assertTrue(event.getLong("sequence") > 0);
                    assertNotNull(event.optJSONArray("display"));
                }
                JSONArray projected = event.optJSONArray("display");
                if (projected != null) for (int j = 0; j < projected.length(); ++j) {
                    JSONObject dto = projected.getJSONObject(j);
                    assertNotEquals("Projected Core failure", "failure", dto.getString("type"));
                    displays.add(dto);
                    assertTrue("Owned display delivery exceeded budget", displays.size() <= 1000);
                }
            }
            checkFailure();
        }

        void await(Condition condition, String expected) throws Exception {
            long deadline = SystemClock.elapsedRealtime() + DEADLINE_MS;
            do {
                pump();
                if (condition.ready()) return;
                // Poll scheduling only; interleaving assertions use callback
                // barriers or original Core events, never elapsed sleeps.
                SystemClock.sleep(10);
            } while (SystemClock.elapsedRealtime() < deadline);
            fail("Missing " + expected);
        }

        JSONObject display(String type, String requestId) {
            for (int i = displays.size() - 1; i >= 0; --i) {
                JSONObject value = displays.get(i);
                if (type.equals(value.optString("type"))
                    && (requestId == null || requestId.equals(value.optString("requestId")))) return value;
            }
            return null;
        }

        JSONObject message(String id) throws Exception {
            for (int i = displays.size() - 1; i >= 0; --i) {
                JSONObject value = displays.get(i);
                if ("message".equals(value.optString("type")) && id.equals(value.getJSONObject("value").getString("id")))
                    return value.getJSONObject("value");
            }
            return null;
        }

        void assertHistoryAndLive() throws Exception {
            String userId = display("receipt", "owned-send").getString("messageId");
            Map<String, JSONObject> history = new HashMap<>();
            String cursor = "";
            for (int page = 0; page < 16; ++page) {
                String id = "owned-history-" + page;
                request(new JSONObject().put("command", "history").put("request_id", id).put("thread_id", thread)
                    .put("cursor", cursor.isEmpty() ? JSONObject.NULL : cursor).put("limit", 1));
                await(() -> display("history", id) != null, "original history page");
                JSONObject dto = display("history", id);
                JSONArray messages = dto.getJSONArray("messages");
                for (int i = 0; i < messages.length(); ++i) {
                    JSONObject value = messages.getJSONObject(i); history.put(value.getString("id"), value);
                }
                String next = dto.getString("cursor");
                if (!dto.getBoolean("hasMore")) { assertEquals("", next); break; }
                assertFalse("History cursor must advance", next.isEmpty() || next.equals(cursor));
                assertTrue(next.length() <= 4096); cursor = next;
                assertTrue("Owned two-message history did not terminate", page < 15);
            }
            assertNotNull("History lost original user ID", history.get(userId));
            assertNotNull("History lost original assistant ID", history.get("owned-loopback-answer"));
            assertEquals(PROMPT, messageText(history.get(userId)));
            assertEquals(ANSWER, messageText(history.get("owned-loopback-answer")));
            command("live_snapshot", "owned-live");
            await(() -> display("live", "owned-live") != null, "common live snapshot");
            JSONObject live = display("live", "owned-live");
            assertFalse("Completed turn must be idle", live.getBoolean("busy"));
            assertTrue(live.getBoolean("historyReady"));
        }

        void closeSession() throws Exception {
            command("close", "owned-close"); await(() -> closed, "clean original close");
        }

        void checkFailure() { assertNull(failure.get(), failure.get()); }

        @Override public void close() throws Exception {
            release.countDown();
            active.set(false);
            boolean destroyed = engine == 0;
            try {
                if (engine != 0) {
                    MaiMobileCodexBridge.revoke(engine);
                    long deadline = SystemClock.elapsedRealtime() + 30000;
                    int status;
                    do {
                        status = MaiMobileCodexBridge.destroy(engine, 0);
                        assertTrue("Unexpected native retirement status", status == 0 || status == 2);
                        if (status != 0) SystemClock.sleep(10);
                    } while (status != 0 && SystemClock.elapsedRealtime() < deadline);
                    assertEquals("Callback owners retained until native destroy succeeds", 0, status);
                    destroyed = true; retired.set(true);
                    // Stale handles cannot reach a retired Java callback owner.
                    assertFalse(object(MaiMobileCodexBridge.request(engine,
                        bytes("{\"command\":\"catalog\",\"request_id\":\"owned-after-destroy\",\"cursor\":null}"))).getBoolean("ok"));
                    assertFalse(object(MaiMobileCodexBridge.poll(engine)).getBoolean("ok"));
                    engine = 0;
                }
            } finally {
                try {
                    // Keep native owners and store intact if retirement failed;
                    // deleting underneath a live callback would invalidate proof.
                    if (destroyed && host != 0) {
                        MaiMobileCodexBridge.revokeToolHost(host); MaiMobileCodexBridge.destroyToolHost(host); host = 0;
                    }
                } finally {
                    try { supplier.close(); }
                    finally { if (destroyed) deleteOwnedRoot(); }
                }
            }
            assertFalse("Callback used after successful destroy", lateOwnerUse.get());
            assertSame("Codex must not create another MaiAgent", priorMaiAgent,
                AIAssistantController.initializedAccountToolOwner());
            checkFailure();
        }

        private void deleteOwnedRoot() throws Exception {
            assertEquals(context.getNoBackupFilesDir().getCanonicalFile(), root.getParentFile().getCanonicalFile());
            assertTrue(root.getName().startsWith("CodexCoreLoopbackOwned-"));
            if (!root.exists()) return;
            // walkFileTree does not follow links; only this UUID-owned tree is removed.
            Files.walkFileTree(root.toPath(), new SimpleFileVisitor<Path>() {
                @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attributes) throws IOException {
                    Files.delete(file); return FileVisitResult.CONTINUE;
                }
                @Override public FileVisitResult postVisitDirectory(Path directory, IOException error) throws IOException {
                    if (error != null) throw error;
                    Files.delete(directory); return FileVisitResult.CONTINUE;
                }
            });
        }
    }

    private static final class Supplier implements AutoCloseable {
        final AtomicInteger requests = new AtomicInteger();
        final AtomicBoolean sawToolOutput = new AtomicBoolean();
        final AtomicReference<String> failure;
        final String key;
        final boolean tools;
        final ServerSocket server;
        final Thread worker;
        volatile boolean closing;
        volatile Socket connection;

        Supplier(String key, boolean tools, AtomicReference<String> failure) throws Exception {
            this.key = key; this.tools = tools; this.failure = failure;
            server = new ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"));
            server.setSoTimeout(1000);
            worker = new Thread(this::serve, "owned-codex-loopback");
            worker.setDaemon(true); worker.start();
        }

        String baseUrl() { return "http://127.0.0.1:" + server.getLocalPort() + "/v1"; }

        private void serve() {
            while (!closing) {
                try (Socket socket = server.accept()) {
                    connection = socket; socket.setSoTimeout(10000);
                    if (!closing) handle(socket);
                } catch (SocketTimeoutException error) {
                    if (connection != null && !closing) failure.compareAndSet(null, "Owned supplier read deadline");
                } catch (Throwable error) {
                    // Never print provider bodies, headers, keys or parser errors.
                    if (!closing) failure.compareAndSet(null, failureLocation("Owned supplier protocol assertion failed", error));
                } finally { connection = null; }
            }
        }

        private void handle(Socket socket) throws Exception {
            InputStream input = socket.getInputStream(); OutputStream output = socket.getOutputStream();
            assertEquals("POST /v1/responses HTTP/1.1", line(input));
            Map<String, String> headers = new HashMap<>();
            int headerBytes = 0;
            for (;;) {
                String value = line(input); headerBytes += value.length() + 2;
                assertTrue("Owned HTTP header limit", headerBytes <= 65536);
                if (value.isEmpty()) break;
                int colon = value.indexOf(':'); assertTrue(colon > 0);
                String name = value.substring(0, colon).toLowerCase(Locale.ROOT);
                assertNull("Duplicate HTTP header", headers.put(name, value.substring(colon + 1).trim()));
            }
            assertTrue("Only host-owned Authorization accepted", ("Bearer " + key).equals(headers.get("authorization")));
            for (Map.Entry<String, String> header : headers.entrySet())
                if (!"authorization".equals(header.getKey()))
                    assertFalse("Key must occur only in Authorization", header.getValue().contains(key));
            if ("100-continue".equalsIgnoreCase(headers.get("expect"))) {
                output.write(bytes("HTTP/1.1 100 Continue\r\n\r\n")); output.flush();
            }
            byte[] raw = body(input, headers);
            String json = text(raw);
            assertFalse("Key must not enter Responses JSON", json.contains(key));
            JSONObject request = new JSONObject(json);
            assertEquals("glm-5.4", request.getString("model"));
            assertTrue("Responses stream required", request.getBoolean("stream"));
            assertTrue("Original user input must reach Core's supplier request", json.contains(PROMPT));
            int count = requests.incrementAndGet();
            assertTrue("Unexpected supplier retry or reentry", count <= (tools ? 2 : 1));
            JSONObject item;
            if (tools && count == 1) {
                JSONArray definitions = request.getJSONArray("tools"); boolean found = false;
                for (int i = 0; i < definitions.length(); ++i)
                    found |= "maichat_list_contacts".equals(definitions.getJSONObject(i).optString("name"));
                assertTrue("Core must advertise its shared read-only tool", found);
                item = new JSONObject().put("type", "function_call").put("id", "owned-contacts-item")
                    .put("call_id", CALL).put("name", "maichat_list_contacts").put("arguments", "{}");
            } else {
                if (tools) {
                    JSONArray inputs = request.getJSONArray("input"); boolean found = false;
                    for (int i = 0; i < inputs.length(); ++i) {
                        JSONObject value = inputs.getJSONObject(i);
                        if ("function_call_output".equals(value.optString("type")) && CALL.equals(value.optString("call_id"))) {
                            assertTrue("The real handler output must reach original Core", value.getString("output").contains(CONTACTS));
                            found = true;
                        }
                    }
                    assertTrue("Original dynamic tool continuation missing", found); sawToolOutput.set(true);
                }
                item = new JSONObject().put("id", "owned-loopback-answer").put("type", "message").put("role", "assistant")
                    .put("content", new JSONArray().put(new JSONObject().put("type", "output_text").put("text", ANSWER)));
            }
            String responseId = "owned-loopback-response-" + count;
            String sse = event(new JSONObject().put("type", "response.created").put("response", new JSONObject().put("id", responseId)))
                + event(new JSONObject().put("type", "response.output_item.done").put("item", item))
                + event(new JSONObject().put("type", "response.completed").put("response", new JSONObject().put("id", responseId)));
            byte[] payload = bytes(sse);
            output.write(bytes("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: "
                + payload.length + "\r\nConnection: close\r\n\r\n"));
            output.write(payload); output.flush();
        }

        private static String event(JSONObject value) { return "data: " + value + "\n\n"; }

        private static String line(InputStream input) throws IOException {
            ByteArrayOutputStream value = new ByteArrayOutputStream();
            while (value.size() <= 8192) {
                int next = input.read(); if (next < 0) throw new EOFException("Owned HTTP line incomplete");
                if (next == '\r') {
                    if (input.read() != '\n') throw new IOException("Owned HTTP line delimiter");
                    return new String(value.toByteArray(), StandardCharsets.US_ASCII);
                }
                value.write(next);
            }
            throw new IOException("Owned HTTP line limit");
        }

        private static byte[] body(InputStream input, Map<String, String> headers) throws Exception {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            String transfer = headers.get("transfer-encoding");
            if (transfer != null) {
                assertEquals("chunked", transfer.toLowerCase(Locale.ROOT));
                assertFalse(headers.containsKey("content-length"));
                for (int chunks = 0; chunks < 65536; ++chunks) {
                    String size = line(input).split(";", 2)[0].trim();
                    long length = Long.parseLong(size, 16);
                    assertTrue(length >= 0 && length <= BODY_LIMIT - output.size());
                    if (length == 0) {
                        int trailerBytes = 0;
                        for (;;) {
                            String trailer = line(input); trailerBytes += trailer.length() + 2;
                            assertTrue(trailerBytes <= 65536);
                            if (trailer.isEmpty()) return output.toByteArray();
                        }
                    }
                    read(input, output, (int) length); assertEquals("", line(input));
                }
                throw new IOException("Owned HTTP chunk count limit");
            }
            long length = Long.parseLong(headers.get("content-length"));
            assertTrue(length > 0 && length <= BODY_LIMIT);
            read(input, output, (int) length); return output.toByteArray();
        }

        private static void read(InputStream input, ByteArrayOutputStream output, int length) throws IOException {
            byte[] buffer = new byte[8192];
            while (length > 0) {
                int count = input.read(buffer, 0, Math.min(length, buffer.length));
                if (count < 0) throw new EOFException("Owned HTTP body incomplete");
                output.write(buffer, 0, count); length -= count;
            }
        }

        @Override public void close() throws Exception {
            closing = true;
            try { server.close(); }
            finally {
                try { Socket socket = connection; if (socket != null) socket.close(); }
                finally { worker.join(5000); }
            }
            assertFalse("Owned supplier thread survived cleanup", worker.isAlive());
        }
    }
}
