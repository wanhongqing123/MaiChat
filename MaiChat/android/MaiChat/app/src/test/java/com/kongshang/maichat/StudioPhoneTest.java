package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.Proxy;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.Base64;
import java.util.Scanner;
import java.util.UUID;
import org.json.JSONObject;
import org.junit.Assume;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class StudioPhoneTest {
    @Test public void sixDigitsRemainAStringAndMustBeRecheckedBeforeApproval() throws Exception {
        String id = UUID.randomUUID().toString();
        StudioPhone phone = new StudioPhone((path, method, data) -> {
            if (method.equals("GET")) {
                assertEquals("auth/studio/request/" + id, path);
                return new JSONObject().put("app_id","maistudio").put("platform","linux")
                    .put("device_name","Owned").put("device_id","device-a")
                    .put("status","scanned").put("expires_in",60).put("display_code","000017");
            }
            assertEquals("auth/studio/approve", path);
            assertEquals(2,data.length());
            assertEquals(id,data.getString("request_id"));
            assertEquals("000017",data.get("display_code"));
            return new JSONObject().put("status","approved");
        });
        assertThrows(java.io.IOException.class, () -> phone.decide(id,"000018",true));
        phone.decide(id,"000017",true);
    }

    @Test public void nativePhoneNegotiatesMaiIMAndRevokesOnlyOriginalLogin() throws Exception {
        String id = UUID.randomUUID().toString();
        StudioPhone phone = new StudioPhone((path,method,data) -> {
            if ("GET".equals(method)) return new JSONObject().put("app_id","maistudio").put("platform","mac")
                .put("device_name","Mock").put("device_id","desk").put("display_code","001234")
                .put("status","scanned").put("expires_in",60);
            if ("auth/studio/approve".equals(path)) {
                assertEquals(1,data.getInt("maiim_version"));
                return new JSONObject().put("status","approved");
            }
            assertEquals("auth/studio/revoke",path);
            assertEquals("owner1",data.getString("owner_id"));
            assertEquals("desk",data.getString("device_id"));
            assertEquals("generation",data.getString("grant_id"));
            return new JSONObject().put("ok",true);
        },(operation,body)->{throw new AssertionError();});
        phone.decide(id,"001234",true);
        phone.revoke("owner1","desk","generation");
    }

    // Explicitly opt in only when studio-local.js is listening on this host.
    // No device, production client, preferences, IM SDK or real account is involved.
    @Test public void localPhoneDeniesThenApprovesAndReadsTheMockRoster() throws Exception {
        Assume.assumeTrue("1".equals(System.getenv("MAICHAT_STUDIO_LOOPBACK")));
        JSONObject phone = http("/__test/phone", new JSONObject(), null);
        assertTrue(phone.getBoolean("mock"));
        String bearer = phone.getString("access_token");
        StudioPhone client = new StudioPhone((path, method, body) -> {
            assertTrue(path.startsWith("auth/studio/"));
            assertEquals(body == null ? "GET" : "POST",method);
            return http("/v1/" + path, body, bearer);
        });
        String device = UUID.randomUUID().toString();
        for (boolean approve : new boolean[]{false,true}) {
            byte[] nonce = new byte[32];
            new SecureRandom().nextBytes(nonce);
            Base64.Encoder encoder = Base64.getUrlEncoder().withoutPadding();
            JSONObject start = new JSONObject().put("app_id","maistudio").put("device_id",device)
                .put("device_name","Android loopback").put("platform","windows")
                .put("code_challenge",encoder.encodeToString(MessageDigest.getInstance("SHA-256").digest(nonce)));
            JSONObject response = http("/v1/auth/studio/request",start,null);
            String id = response.getString("request_id");
            String code = response.getString("display_code");
            // The QR contents enter through the real scanner callback. No camera is opened.
            org.robolectric.android.controller.ActivityController<DesktopLoginApprovalActivity> host =
                org.robolectric.Robolectric.buildActivity(DesktopLoginApprovalActivity.class).create().start();
            try {
                DesktopLoginApprovalActivity screen = host.get();
                org.robolectric.util.ReflectionHelpers.setField(screen, "studioPhone",client);
                org.robolectric.util.ReflectionHelpers.setField(screen, "active",true);
                assertTrue(screen.acceptQrUri("maichat://auth/studio?request_id="+id));
                awaitState(screen,"CONFIRM");
                String shown = org.robolectric.util.ReflectionHelpers.getField(screen,"displayCode");
                assertTrue(code.equals(shown));
                assertEquals("Android loopback",org.robolectric.util.ReflectionHelpers.getField(screen,"deviceName"));
                android.view.View button = action(screen.getWindow().getDecorView(),
                    approve ? "数字一致，批准登录" : "拒绝登录");
                assertNotNull(button);
                assertTrue(button.performClick());
                awaitState(screen,"RESULT");
            } finally { host.stop().destroy(); }
            if (!approve) {
                assertEquals("denied",client.scan(id).status);
                continue;
            }
            JSONObject claim = http("/v1/auth/studio/claim",new JSONObject().put("app_id","maistudio")
                .put("device_id",device).put("request_id",id).put("verifier",encoder.encodeToString(nonce)),null);
            JSONObject im = claim.getJSONObject("im");
            assertTrue(im.getBoolean("mock"));
            JSONObject roster = client.devices();
            StudioInbox inbox = new StudioInbox();
            inbox.install(roster,phone.getJSONObject("user").getString("id"),im.getString("human"));
            assertTrue(inbox.mock);
            assertEquals(im.getString("self"),inbox.devices.get(device).peer);
        }
    }

    private static void awaitState(DesktopLoginApprovalActivity activity, String expected) throws Exception {
        for (int i=0; i<200; ++i) {
            org.robolectric.Shadows.shadowOf(android.os.Looper.getMainLooper()).idle();
            Object value = org.robolectric.util.ReflectionHelpers.getField(activity,"state");
            if (expected.equals(value.toString())) return;
            Thread.sleep(20);
        }
        fail("Studio approval did not reach " + expected);
    }

    private static android.view.View action(android.view.View view,String name) {
        if (view instanceof android.widget.TextView && name.contentEquals(((android.widget.TextView)view).getText()))
            return view;
        if (view instanceof android.view.ViewGroup) {
            android.view.ViewGroup group = (android.view.ViewGroup)view;
            for (int i=0;i<group.getChildCount();++i) {
                android.view.View match = action(group.getChildAt(i),name);
                if (match!=null) return match;
            }
        }
        return null;
    }

    private static JSONObject http(String path, JSONObject body, String bearer) throws Exception {
        HttpURLConnection c = (HttpURLConnection)new URL("http://127.0.0.1:19111" + path).openConnection(Proxy.NO_PROXY);
        c.setInstanceFollowRedirects(false);
        c.setReadTimeout(5000);
        c.setConnectTimeout(3000);
        if (bearer != null) c.setRequestProperty("Authorization","Bearer " + bearer);
        try {
            if (body != null) {
                c.setDoOutput(true);
                c.setRequestProperty("Content-Type","application/json");
                try (OutputStream out = c.getOutputStream()) { out.write(body.toString().getBytes(StandardCharsets.UTF_8)); }
            }
            assertEquals(200, c.getResponseCode());
            try (InputStream stream = c.getInputStream(); Scanner scanner = new Scanner(stream,"UTF-8")) {
                return new JSONObject(scanner.useDelimiter("\\A").next());
            }
        } finally { c.disconnect(); }
    }
}
