// Android scheduling/ownership for the shared mobile C API. Original Codex
// Core owns threads, storage, tools and permissions; no second execution loop.
package com.kongshang.maichat;

import android.content.Context;
import android.os.Handler;
import android.os.HandlerThread;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

final class MaiAndroidCodexBackend {
    private final Context context;
    private final HandlerThread thread = new HandlerThread("MaiChat-CodexHost");
    private final Handler worker;
    private final AtomicBoolean closing = new AtomicBoolean();
    private final CompletableFuture<Void> closed = new CompletableFuture<>();
    private final MaiAndroidAccountTools environment;
    private long engine;
    private Consumer<JSONObject> observer;
    private boolean opened;
    private String workspace = "";
    private final Runnable poll = this::poll;

    MaiAndroidCodexBackend(Context context, MaiAndroidAccountTools environment) {
        this.context = context.getApplicationContext(); this.environment = environment;
        thread.start(); worker = new Handler(thread.getLooper());
    }
    private static byte[] bytes(JSONObject value) { return value.toString().getBytes(StandardCharsets.UTF_8); }
    private static JSONObject object(byte[] data) throws Exception {
        if (data == null || data.length > 8 * 1024 * 1024) throw new IOException("Codex response unavailable");
        return new JSONObject(new String(data, StandardCharsets.UTF_8));
    }
    static JSONArray modelRoutes(JSONObject catalog) throws Exception {
        if (!catalog.optBoolean("ok")) throw new IOException("Codex model catalog unavailable");
        JSONArray source = catalog.getJSONArray("models"), routes = new JSONArray();
        java.util.Set<String> seen = new java.util.HashSet<>();
        if (source.length() != 8) throw new IOException("Codex model catalog is incomplete");
        for (int i = 0; i < source.length(); ++i) {
            JSONObject entry = new JSONObject(source.getJSONObject(i).toString());
            String provider = entry.getString("provider"), model = entry.getString("id");
            String base = AIAssistantModelSettings.baseUrlForModel(model);
            String expected = AIAssistantModelSettings.OPENAI_MODEL.equals(model) ? "openai"
                : AIAssistantModelSettings.isOpenRouterModel(model) ? "openrouter"
                : model.startsWith("deepseek-") ? "deepseek" : model.startsWith("glm-") ? "glm" : "";
            if (!(provider.equals("glm") || provider.equals("deepseek") || provider.equals("openrouter") || provider.equals("openai"))
                    || base.isEmpty() || !provider.equals(expected) || !seen.add(model))
                throw new IOException("Unsupported or conflicting host model route");
            entry.remove("provider"); entry.put("base_url", base).put("wire_api", "responses");
            routes.put(new JSONObject().put("credential_binding", provider).put("model", entry));
        }
        return routes;
    }
    void open(Consumer<JSONObject> events) {
        worker.post(() -> {
            if (opened) return;
            opened = true;
            observer = events;
            if (closing.get() || !environment.isCurrent()) { failed("account_changed"); close(); return; }
            try {
                File root = new File(AIAssistantController.accountDirectory(context, environment.imUser), "Codex");
                File store = new File(root, "store"), work = new File(root, "workspace");
                if ((!store.mkdirs() && !store.isDirectory()) || (!work.mkdirs() && !work.isDirectory()))
                    throw new IOException("Codex account storage unavailable");
                File environments = new File(store, "environments.toml");
                if (!environments.exists()) Files.write(environments.toPath(),
                    "default = \"none\"\ninclude_local = false\n".getBytes(StandardCharsets.UTF_8));
                workspace = work.getCanonicalPath(); environment.allowWorkspace(work);
                JSONArray routes = modelRoutes(object(MaiMobileCodexBridge.modelCatalog()));
                if (MaiCodexOwnedUiConfig.enabled()) {
                    JSONArray owned = new JSONArray();
                    for (int i = 0; i < routes.length(); ++i) {
                        JSONObject route = routes.getJSONObject(i);
                        if (AIAssistantModelSettings.OPENAI_MODEL.equals(route.getJSONObject("model").getString("id"))) {
                            route.getJSONObject("model").put("base_url", MaiCodexOwnedUiConfig.modelUrl());
                            owned.put(route);
                        }
                    }
                    routes = owned;
                }
                JSONObject first = routes.getJSONObject(0);
                JSONArray rest = new JSONArray();
                for (int i = 1; i < routes.length(); ++i) rest.put(routes.get(i));
                engine = MaiMobileCodexBridge.create(context, environment.nativeHost(), environment.credentials(() -> !closing.get()));
                if (engine == 0) throw new IOException("Codex native library unavailable");
                JSONObject options = new JSONObject().put("storage_directory", store.getCanonicalPath())
                    .put("workspace", workspace).put("account_generation", environment.nativeGeneration)
                    .put("credential_binding", first.getString("credential_binding"))
                    .put("model", first.getJSONObject("model")).put("model_routes", rest);
                JSONObject accepted = object(MaiMobileCodexBridge.request(engine,
                    bytes(new JSONObject().put("command", "configure").put("account_id", environment.account)
                        .put("options", options))));
                if (!accepted.optBoolean("ok")) throw new IOException("Codex configuration rejected");
                worker.post(poll);
            } catch (Exception | LinkageError failure) { failed("startup_failed"); close(); }
        });
    }
    void request(JSONObject command, Consumer<Boolean> admitted) {
        // Copy before queueing: UI edits cannot change an admitted command's
        // original thread/request/permission identity while it waits.
        final String encoded = command.toString();
        worker.post(() -> {
            boolean ok = false;
            try {
                if (!closing.get() && environment.isCurrent() && engine != 0)
                    ok = object(MaiMobileCodexBridge.request(engine, encoded.getBytes(StandardCharsets.UTF_8))).optBoolean("ok");
            } catch (Exception failure) { failed("request_failed"); }
            if (admitted != null) admitted.accept(ok);
        });
    }
    private void poll() {
        if (closing.get()) return;
        if (!environment.isCurrent()) { failed("account_changed"); close(); return; }
        try {
            JSONObject response = object(MaiMobileCodexBridge.poll(engine));
            if (!response.optBoolean("ok")) { failed("source_resync_required"); close(); return; }
            if (observer != null && response.getJSONArray("events").length() > 0) observer.accept(response);
            worker.postDelayed(poll, 50);
        } catch (Exception failure) { failed("source_failed"); close(); }
    }
    private void failed(String code) {
        try {
            if (observer != null) observer.accept(new JSONObject().put("ok", false).put("errorCode", code));
        } catch (Exception ignored) { /* Failure delivery must not tear down a callback owner early. */ }
    }
    boolean isClosing() { return closing.get(); }
    boolean execute(Runnable action) { return !closing.get() && worker.post(action); }
    CompletableFuture<Void> close() {
        if (closing.compareAndSet(false, true)) worker.post(() -> {
            worker.removeCallbacks(poll);
            if (engine != 0) MaiMobileCodexBridge.revoke(engine);
            retire();
        });
        return closed;
    }
    private void retire() {
        if (engine != 0) {
            int status = MaiMobileCodexBridge.destroy(engine, 0);
            if (status != 0) {
                if (status != 2) failed("shutdown_failed");
                worker.postDelayed(this::retire, status == 2 ? 100 : 1000); return;
            }
        }
        engine = 0; observer = null; closed.complete(null); thread.quitSafely();
    }
}
