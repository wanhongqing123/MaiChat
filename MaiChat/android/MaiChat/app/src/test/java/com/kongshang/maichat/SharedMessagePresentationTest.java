// Stage-0 shared-row assertions call the existing production factory/adapter.
// Owned UI state only: no JNI, SDK, account, network, model or system clipboard.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ListView;
import android.widget.TextView;
import java.util.concurrent.ExecutorService;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi", shadows = {
    SharedMessagePresentationTest.OwnedController.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class SharedMessagePresentationTest {
    private Activity activity;
    private MainActivity imHost;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private ListView list;
    private static final String BODY = "Owned body with a literal tab\tand Unicode \ud83d\ude42.\nSecond line.";

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        // Do not execute MainActivity.onCreate: no SDK/account initialization.
        imHost = Robolectric.buildActivity(MainActivity.class).get();
        controller = new AIAssistantController(activity, "http://owned.invalid");
        panel = new AIAssistantPanel(activity, controller);
        activity.setContentView(panel);
        list = ReflectionHelpers.getField(panel, "list");
        JSONArray messages = new JSONArray().put(message("owned-user", "user"))
            .put(message("owned-assistant", "assistant"));
        JSONObject data = new JSONObject().put("sessions", new JSONArray())
            .put("devices", new JSONArray()).put("messages", messages)
            .put("hasOlderMessages", false).put("loadingOlder", false);
        panel.onState(new AIAssistantController.State(data, null, "owned-session", "", "deepseek-flash",
            "on-request", "", "", "", 0, false, true));
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        panel.layout(0, 0, 400, 800);
        assertEquals("Fixture must render two original production rows", 2, list.getCount());
    }

    @After public void close() {
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
        if (imHost != null)
            ((ExecutorService) ReflectionHelpers.getField(imHost, "mediaExecutor")).shutdownNow();
    }

    @Test public void creatorUserHasNoPerRowQuoteControl() {
        View row = creatorRow(0, "owned-user");
        assertTrue("Source body must be present; empty rows cannot satisfy removal", text(row).contains("Owned body"));
        assertEquals("Quote is a common long-press action, without a per-row control", 0, quoteControls(row));
    }

    @Test public void creatorAssistantHasNoPerRowQuoteControl() {
        View row = creatorRow(1, "owned-assistant");
        assertTrue("Source body must be present; empty rows cannot satisfy removal", text(row).contains("Owned body"));
        assertEquals("Assistant quoting uses the same long-press menu as IM", 0, quoteControls(row));
    }

    @Test public void creatorCompletedAssistantHasNoClickableElapsedCopyFooter() {
        View row = creatorRow(1, "owned-assistant");
        assertTrue("The completed assistant source is mounted", text(row).contains("Owned body"));
        assertEquals("Completed message metadata follows IM, without a second copy footer", 0,
            elapsedCopyFooters(row));
    }

    @Test public void simpleImAndCreatorUseTheSameConcreteRowRenderer() {
        RemoteIMMessage message = new RemoteIMMessage("owned-im", "owned-sdk", "owned-peer", "owned-owner",
            BODY, RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1000,
            null, null, null, null, RemoteIMOrigin.HUMAN);
        View im = ReflectionHelpers.callInstanceMethod(imHost, "messageBubble",
            ReflectionHelpers.ClassParameter.from(RemoteIMMessage.class, message),
            ReflectionHelpers.ClassParameter.from(RemoteIMContact.class, null),
            ReflectionHelpers.ClassParameter.from(RemoteIMApprovalDisplayPolicy.State.class,
                RemoteIMApprovalDisplayPolicy.State.AVAILABLE));
        assertNotNull("Exercise IM's existing production factory", im);
        View creator = creatorRow(1, "owned-assistant");
        assertEquals("Both model adapters must render through the same concrete row class",
            im.getClass(), creator.getClass());
        // Green follow-up also asserts actual body widgets, geometry and common menu.
        // Equal generic LinearLayout wrappers alone do not complete this requirement.
    }

    private static JSONObject message(String id, String role) throws Exception {
        return new JSONObject().put("id", id).put("role", role).put("created", role.equals("user") ? 1000 : 2000)
            .put("completed", role.equals("user") ? 2000 : 3000).put("active", false).put("parts", new JSONArray().put(
                new JSONObject().put("id", id + "-text").put("kind", "text").put("text", BODY)));
    }

    private View creatorRow(int position, String id) {
        Object item = list.getItemAtPosition(position);
        assertTrue("Production adapter must retain original JSON message identity", item instanceof JSONObject);
        assertEquals(id, ((JSONObject) item).optString("id"));
        return list.getAdapter().getView(position, null, list);
    }

    private static int quoteControls(View view) {
        int count = "引用这条消息".contentEquals(view.getContentDescription() == null
            ? "" : view.getContentDescription()) && view.isClickable() ? 1 : 0;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) count += quoteControls(group.getChildAt(index));
        }
        return count;
    }

    private static int elapsedCopyFooters(View view) {
        int count = 0;
        if (view instanceof TextView && view.isClickable()) {
            String value = ((TextView) view).getText().toString();
            if ((value.startsWith("用时 ") && value.endsWith(" 秒 · 复制")) || value.equals("已中断 · 复制")) count++;
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) count += elapsedCopyFooters(group.getChildAt(index));
        }
        return count;
    }

    private static String text(View view) {
        StringBuilder source = new StringBuilder();
        if (view instanceof TextView) source.append(((TextView) view).getText());
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) source.append(text(group.getChildAt(index)));
        }
        return source.toString();
    }

    @Implements(value = AIAssistantController.class, isInAndroidSdk = false)
    public static final class OwnedController {
        @Implementation protected void initialize() { }
        @Implementation protected void setListener(AIAssistantController.Listener listener) { }
        @Implementation protected void clearListener(AIAssistantController.Listener listener) { }
        @Implementation protected boolean modelSettingsReady() { return true; }
    }
}
