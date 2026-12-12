// Real APK-owned Rust library and shared mobile host; no user login, real
// supplier, MaiAgent creation, tool side effect or normal user App operation.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import android.os.SystemClock;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicBoolean;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class CodexBridgeInstrumentedTest {
    private static byte[] bytes(JSONObject value) { return value.toString().getBytes(StandardCharsets.UTF_8); }
    private static JSONObject object(byte[] value) throws Exception {
        assertNotNull(value);
        return new JSONObject(new String(value, StandardCharsets.UTF_8));
    }
    @Test public void actualLibraryLifecycleAndCatalogDoNotCreateMaiAgent() throws Exception {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        Object previous = AIAssistantController.initializedAccountToolOwner();
        JSONObject catalog = object(MaiMobileCodexBridge.modelCatalog());
        assertTrue(catalog.optBoolean("ok"));
        assertEquals(8, catalog.getJSONArray("models").length());
        assertFalse(MaiMobileCodexBridge.invocationCurrent("invented-ticket"));
        long host = MaiMobileCodexBridge.createToolHost((name, arguments, invocation) -> {
            throw new AssertionError("No tool should execute during owned startup/catalog");
        });
        assertTrue(host > 0);
        assertFalse(MaiMobileCodexBridge.attachMaiAgent(0, host));
        AtomicBoolean active = new AtomicBoolean(true);
        MaiMobileCodexBridge.Credentials credentials = new MaiMobileCodexBridge.Credentials() {
            public boolean isCurrent(long generation, byte[] binding) {
                return active.get() && generation == 17
                    && "owned-route".equals(new String(binding, StandardCharsets.UTF_8));
            }
            public byte[] resolve(long generation, byte[] binding, boolean refresh) {
                return isCurrent(generation, binding) ? "owned-device-key".getBytes(StandardCharsets.UTF_8) : null;
            }
        };
        File root = new File(context.getNoBackupFilesDir(), "CodexBridgeOwned-" + UUID.randomUUID());
        File store = new File(root, "store"), workspace = new File(root, "workspace");
        assertTrue(store.mkdirs()); assertTrue(workspace.mkdirs());
        Files.write(new File(store, "environments.toml").toPath(), "default=\"none\"\ninclude_local=false\n".getBytes(StandardCharsets.UTF_8));
        Files.write(new File(store, "config.toml").toPath(), "respect_system_proxy=false\n".getBytes(StandardCharsets.UTF_8));
        long engine = 0;
        try {
            engine = MaiMobileCodexBridge.create(context, host, credentials);
            assertTrue(engine > 0);
            JSONObject model = new JSONObject().put("id", "glm-5.4").put("wire_api", "responses")
                .put("base_url", "http://127.0.0.1:1/v1").put("context_window", 1048576);
            JSONObject options = new JSONObject().put("storage_directory", store.getPath())
                .put("workspace", workspace.getPath()).put("account_generation", 17)
                .put("credential_binding", "owned-route").put("model", model);
            assertTrue(object(MaiMobileCodexBridge.request(engine,
                bytes(new JSONObject().put("command", "configure").put("account_id", "owned-device-account")
                    .put("options", options)))).optBoolean("ok"));
            boolean ready = false;
            long deadline = SystemClock.elapsedRealtime() + 20000;
            while (!ready && SystemClock.elapsedRealtime() < deadline) {
                JSONObject reply = object(MaiMobileCodexBridge.poll(engine)); assertTrue(reply.optBoolean("ok"));
                JSONArray events = reply.getJSONArray("events");
                for (int i = 0; i < events.length(); ++i) {
                    JSONObject event = events.getJSONObject(i);
                    assertNotEquals("adapter_error", event.optString("kind"));
                    assertNotEquals("error", event.optString("kind"));
                    if (event.optString("kind").equals("ready")) ready = true;
                }
                if (!ready) SystemClock.sleep(10);
            }
            assertTrue("Original native ready event missing", ready);
            assertTrue(object(MaiMobileCodexBridge.request(engine,
                bytes(new JSONObject().put("command", "catalog").put("request_id", "owned-catalog")
                    .put("cursor", JSONObject.NULL)))).optBoolean("ok"));
            boolean observed = false;
            deadline = SystemClock.elapsedRealtime() + 10000;
            while (!observed && SystemClock.elapsedRealtime() < deadline) {
                JSONArray events = object(MaiMobileCodexBridge.poll(engine)).getJSONArray("events");
                for (int i = 0; i < events.length(); ++i) {
                    JSONObject event = events.getJSONObject(i);
                    if (event.optString("request_id").equals("owned-catalog")
                        && event.optString("kind").equals("catalog")) {
                        assertEquals(0, event.getJSONObject("payload").getJSONArray("items").length());
                        observed = true;
                    }
                }
                if (!observed) SystemClock.sleep(10);
            }
            assertTrue("Original empty owned catalog was not read", observed);
        } finally {
            active.set(false);
            if (engine != 0) {
                MaiMobileCodexBridge.revoke(engine);
                long deadline = SystemClock.elapsedRealtime() + 30000;
                int status;
                do { status = MaiMobileCodexBridge.destroy(engine, 0); if (status != 0) SystemClock.sleep(10); }
                while (status != 0 && SystemClock.elapsedRealtime() < deadline);
                assertEquals("JNI callback owner retired before native destroy", 0, status);
            }
            MaiMobileCodexBridge.revokeToolHost(host); MaiMobileCodexBridge.destroyToolHost(host);
        }
        assertSame("Codex startup must not create another MaiAgent", previous,
            AIAssistantController.initializedAccountToolOwner());
    }
}
