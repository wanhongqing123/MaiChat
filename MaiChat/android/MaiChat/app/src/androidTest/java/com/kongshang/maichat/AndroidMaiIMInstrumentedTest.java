// End-to-end Android adapter test. Only the temporary local TLS server, test
// account and model are permitted. Uses the product panel, Agent and JNI path.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import android.content.Intent;
import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public class AndroidMaiIMInstrumentedTest {
    private static byte[] get(String method) throws Exception {
        HttpURLConnection c=(HttpURLConnection)new URL("http://127.0.0.1:18190/test/"+method).openConnection();
        c.setConnectTimeout(3000); c.setReadTimeout(5000);
        try (InputStream stream=c.getInputStream(); ByteArrayOutputStream data=new ByteArrayOutputStream()) {
            byte[] part=new byte[8192];
            for (int n;(n=stream.read(part))>0;) data.write(part,0,n);
            return data.toByteArray();
        } finally { c.disconnect(); }
    }
    private static JSONObject read(String path) throws Exception {
        return new JSONObject(new String(get(path),StandardCharsets.UTF_8));
    }
    private static JSONObject room(AIAssistantController app) {
        JSONArray list=app.state.data.optJSONArray("sessions");
        for (int i=0;list!=null && i<list.length();i++) {
            JSONObject row=list.optJSONObject(i);
            if (row!=null && "ses_mock_mac".equals(row.optString("id"))) return row;
        }
        return null;
    }
    private interface Check { boolean ready() throws Exception; }
    private static void await(String context, Check condition) throws Exception {
        for (int i=0;i<120;i++) {
            if (condition.ready()) return;
            Thread.sleep(200);
        }
        fail(context);
    }
    private Field shared;
    private Object previous;
    @org.junit.After public void restoreController() throws Exception {
        synchronized (AIAssistantController.class) {
            if (shared != null) shared.set(null, previous);
        }
    }

    @Test public void androidAndMacUseMaiIMOverTls() throws Exception {
        Context context=InstrumentationRegistry.getInstrumentation().getTargetContext();
        org.junit.Assume.assumeTrue(BuildConfig.DEBUG && BuildConfig.USE_LOCAL_UI_AUTH &&
            context.getPackageName().endsWith(".isolated") &&
            MaiChatAuthClient.shared(context).sessionSyncWebSocketUrl().startsWith("wss://localhost:18191"));
        MaiChatAuthClient auth=MaiChatAuthClient.shared(context);
        auth.loginWithPassword("sync-ui-test","local sync UI test passphrase",true);
        try (ActivityScenario<AIAssistantTestActivity> screen=ActivityScenario.launch(
            new Intent(context,AIAssistantTestActivity.class).putExtra("model_url","http://127.0.0.1:18189"))) {
            CompletableFuture<AIAssistantController> started=new CompletableFuture<>();
            screen.onActivity(activity->started.complete(activity.panel.controller));
            AIAssistantController app=started.get(10,TimeUnit.SECONDS);
            await("local agent",()->app.state.ready);
            // The debug Activity owns a disposable workspace. Replace only
            // its own CA file, never a real account or the platform trust store.
            Field root=AIAssistantController.class.getDeclaredField("root");
            root.setAccessible(true);
            File directory=(File)root.get(app);
            assertTrue(directory.getName().startsWith("AIAssistantTest-"));
            Files.write(new File(directory,"trusted-roots.pem").toPath(),get("cert"));
            Field sync=AIAssistantController.class.getDeclaredField("sessionSync");
            sync.setAccessible(true);
            assertNull(sync.get(app));
            AndroidSessionSyncCoordinator mobile=new AndroidSessionSyncCoordinator(context,app,auth);
            sync.set(app,mobile);
            // The native session change callback targets the process controller.
            // Bind this isolated Activity for the duration of the test.
            synchronized (AIAssistantController.class) {
                shared = AIAssistantController.class.getDeclaredField("shared");
                shared.setAccessible(true);
                previous = shared.get(null);
                shared.set(null, app);
            }
            mobile.start();
            await("MaiIM catalog",()->room(app)!=null && room(app).optInt("maiim_controls")==1 &&
                room(app).has("invoke_epoch") && room(app).has("session_epoch"));
            JSONObject owner=room(app);
            CompletableFuture<Boolean> selected=new CompletableFuture<>();
            app.selectRemote(owner,selected::complete);
            assertTrue("history",selected.get(20,TimeUnit.SECONDS));
            await("remote view",()->app.state.remoteSession!=null);
            String text="android-maiim-"+System.nanoTime();
            CompletableFuture<Boolean> queued=new CompletableFuture<>();
            app.send(text,queued::complete);
            assertTrue("queued",queued.get(15,TimeUnit.SECONDS));
            await("forwarded once via session.input",()->{
                JSONArray rows=read("status").getJSONArray("receivedInputs");
                return rows.length()>0 && rows.getJSONObject(rows.length()-1).getString("text").equals(text) &&
                    rows.getJSONObject(rows.length()-1).getString("kind").equals("session.input");
            });
            await("published delta",()->read("status").getInt("deltas")>0 && app.state.data.toString().contains(text));
            get("mac-permission");
            await("pending approval",()->app.state.data.optJSONArray("permissions")!=null &&
                app.state.data.optJSONArray("permissions").length()==1);
            app.action("permission",new JSONObject().put("id","permission_delete_remote_session")
                .put("decision","approved"),null);
            await("approval applied",()->read("status").getJSONArray("controlReceipts").length()==1);
            app.action("stop",new JSONObject(),null);
            await("stop applied",()->read("status").getJSONArray("controlReceipts").length()==2);
            JSONArray results=read("status").getJSONArray("controlReceipts");
            assertEquals("applied",results.getJSONObject(0).getString("state"));
            assertEquals("control_turn",results.getJSONObject(1).getString("target"));
            assertEquals("applied",results.getJSONObject(1).getString("state"));
            JSONObject device=app.state.data.getJSONArray("devices").getJSONObject(0);
            CompletableFuture<JSONObject> created=new CompletableFuture<>();
            mobile.sendLifecycle(device,new JSONObject().put("action","session_create"),(r,e)->created.complete(r));
            String createdId=created.get(20,TimeUnit.SECONDS).getString("session_id");
            assertTrue(createdId.startsWith("ses_remote_created_"));
            assertTrue(read("status").getJSONArray("invocations").toString().contains("session_create"));
            // A fresh Android workspace can be empty. Exercise device-bound
            // creation before attempting a room-scoped owner operation.
            JSONObject create=read("phone-lifecycle?action=session_create");
            assertEquals("accepted",create.getString("state"));
            await("phone publishes local room",()->read("status").getJSONArray("phoneSessions").length()>0);
            assertEquals("accepted",read("phone-maiim").getString("state"));
            await("owner recovers the same official ID after lost commit",()->{
                JSONObject data=read("phone-receipt");
                JSONObject prompt=data.getJSONArray("prompts").optJSONObject(0);
                return prompt!=null && data.optBoolean("reconnected") && data.optBoolean("duplicate") &&
                    data.getInt("deliveries")==1 && data.getInt("commitAttempts")>=2 &&
                    data.getInt("genericInputAcks")==0 && data.getInt("calls")==1 &&
                    data.getJSONObject("receipt").getJSONObject("result").getString("user_message_id")
                      .equals(prompt.getString("message_id"));
            });
            // Use the real on-request policy in the disposable workspace.
            // The peer may deny or interrupt the pending patch, never approve it.
            String local = read("status").getJSONArray("phoneSessions").getString(0);
            CompletableFuture<Boolean> opened = new CompletableFuture<>();
            app.select(local, opened::complete);
            assertTrue(opened.get(10, TimeUnit.SECONDS));
            for (String action : new String[]{"permission", "stop"}) {
                await("phone is idle", () -> local.equals(app.state.selected) && !app.state.busy());
                CompletableFuture<Boolean> accepted = new CompletableFuture<>();
                app.send("maiim-approval-fixture " + action, accepted::complete);
                assertTrue(accepted.get(10, TimeUnit.SECONDS));
                await("local approval for " + action, () -> app.state.data.optJSONArray("permissions") != null
                    && app.state.data.getJSONArray("permissions").length() == 1);
                String turn = app.state.runtime(local).getString("turnId");
                assertFalse(turn.isEmpty());
                String id = java.util.UUID.randomUUID().toString();
                await("phone applied " + action, () -> {
                    JSONObject receipt = read("phone-control?action=" + action + "&request=" + id + "&turn=" + turn);
                    if (!"applied".equals(receipt.optString("state"))) return false;
                    assertEquals(id, receipt.getString("request_id"));
                    assertEquals(action, receipt.getJSONObject("result").getString("action"));
                    return true;
                });
                await("phone cleared " + action, () -> !app.state.busy() &&
                    (app.state.data.optJSONArray("permissions") == null
                        || app.state.data.getJSONArray("permissions").length() == 0));
            }
        }
    }
}
