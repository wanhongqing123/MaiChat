// Production Creator scroll/list behavior with an owned, held history boundary.
// No native session, database, SDK, account credentials or model request is started.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AbsListView;
import android.widget.Button;
import android.widget.ListView;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;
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
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi", shadows = {
    AIAssistantAutoHistoryTest.OwnedController.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class AIAssistantAutoHistoryTest {
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private ListView list;

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        OwnedController.requests.clear();
        controller = new AIAssistantController(activity, "http://owned.invalid");
        panel = new AIAssistantPanel(activity, controller);
        activity.setContentView(panel);
        list = ReflectionHelpers.getField(panel, "list");
        show("owned-local", false, 21, 40, true, false);
        settle();
    }

    @After public void close() {
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
    }

    @Test public void localCreatorRemovesThePagingButtonInsteadOfOnlyHidingIt() throws Exception {
        assertNoPagingControl();
    }

    @Test public void remoteCreatorRemovesTheSamePagingButton() throws Exception {
        show("owned-remote", true, 21, 40, true, false);
        settle();
        assertNoPagingControl();
    }

    @Test public void onlyUpwardNearTopScrollingStartsOneHeldPage() throws Exception {
        assertEquals("Opening at the latest row must not pull old history", 0, OwnedController.requests.size());
        AbsListView.OnScrollListener listener = scrollListener();
        listener.onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        moveToMessage(12, -7);
        assertEquals("Scrolling away from the leading edge must not pull history", 0,
            OwnedController.requests.size());
        moveToMessage(1, -9);
        assertEquals("An upward visit near the oldest loaded message must start history automatically", 1,
            OwnedController.requests.size());
        listener.onScroll(list, list.getFirstVisiblePosition(), list.getChildCount(), list.getCount());
        listener.onScroll(list, list.getFirstVisiblePosition(), list.getChildCount(), list.getCount());
        assertEquals("Repeated near-top callbacks cannot overlap the held request", 1,
            OwnedController.requests.size());
        show("owned-local", false, 21, 40, true, true);
        settle();
        listener.onScroll(list, list.getFirstVisiblePosition(), list.getChildCount(), list.getCount());
        assertEquals("A loading state keeps the same single-flight boundary", 1, OwnedController.requests.size());
    }

    @Test public void prependedCreatorPageRetainsTheVisibleMessageAndPixelOffset() throws Exception {
        scrollListener().onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        moveToMessage(1, -11);
        assertEquals("The real scroll listener must initiate the page", 1, OwnedController.requests.size());
        String anchor = firstMessage();
        int offset = firstOffset();
        panel.composer.setText("Owned unsent draft remains in this conversation");
        show("owned-local", false, 1, 40, false, false);
        OwnedController.requests.get(0).accept(true);
        settle();
        assertEquals("The old visible message remains at the same screen position", anchor, firstMessage());
        assertEquals("A prepended page must retain the row's pixel offset", offset, firstOffset());
        assertEquals("Owned unsent draft remains in this conversation", panel.composer.getText().toString());
        assertEquals("Reaching exhausted history must not schedule another page", 1,
            OwnedController.requests.size());
    }

    @Test public void aLateFailureFromBeforeClearCannotCancelANewSameSessionAnchor() throws Exception {
        scrollListener().onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        moveToMessage(1, -11);
        assertEquals(1, OwnedController.requests.size());
        Consumer<Boolean> obsolete = OwnedController.requests.get(0);
        show("owned-local", false, 1, 0, false, false);
        settle();
        show("owned-local", false, 61, 80, true, false);
        settle();
        scrollListener().onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        moveToMessage(1, -13);
        assertEquals("Clearing invalidates the old in-flight request for the same session", 2,
            OwnedController.requests.size());
        String anchor = firstMessage();
        int offset = firstOffset();
        obsolete.accept(false);
        show("owned-local", false, 41, 80, false, false);
        OwnedController.requests.get(1).accept(true);
        settle();
        assertEquals("The pre-clear completion cannot erase the new request's anchor", anchor, firstMessage());
        assertEquals(offset, firstOffset());
    }

    @Test public void scrollingAgainWhileThePageIsHeldKeepsTheNewReadingAnchor() throws Exception {
        scrollListener().onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        moveToMessage(1, -11);
        assertEquals(1, OwnedController.requests.size());
        moveToMessage(8, -17);
        String anchor = firstMessage();
        int offset = firstOffset();
        show("owned-local", false, 1, 40, false, false);
        OwnedController.requests.get(0).accept(true);
        settle();
        assertEquals("A late page cannot replay the anchor captured before the user's newer scroll", anchor,
            firstMessage());
        assertEquals("The user's newer pixel offset wins over the old request offset", offset, firstOffset());
        assertEquals(1, OwnedController.requests.size());
    }

    private void assertNoPagingControl() {
        assertEquals("Creator history is discovered by scrolling, without a paging header", 0,
            list.getHeaderViewsCount());
        assertFalse("The removed paging action must not remain in the View tree", hasPagingButton(panel));
    }

    private static boolean hasPagingButton(View view) {
        if (view instanceof Button) {
            String text = ((Button) view).getText().toString();
            if (text.contains("更早") || text.toLowerCase(java.util.Locale.ROOT).contains("earlier")) return true;
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++)
                if (hasPagingButton(group.getChildAt(index))) return true;
        }
        return false;
    }

    private void show(String session, boolean remote, int from, int through,
            boolean hasOlder, boolean loading) throws Exception {
        show(session, remote, from, through, hasOlder, loading, true);
    }

    private void show(String session, boolean remote, int from, int through,
            boolean hasOlder, boolean loading, boolean layoutNow) throws Exception {
        JSONArray messages = new JSONArray();
        for (int index = from; index <= through; index++) {
            String id = String.format(java.util.Locale.ROOT, "owned-message-%04d", index);
            messages.put(new JSONObject().put("id", id).put("role", "user").put("created", index)
                .put("parts", new JSONArray().put(new JSONObject().put("id", "part-" + id)
                    .put("kind", "text").put("text", "Owned row " + index + "\n" +
                        "A complete original message is kept while earlier history is loaded.\n" +
                        "The visible row keeps its pixel position and the draft remains unchanged."))));
        }
        JSONObject owner = remote ? new JSONObject().put("id", session).put("device_slot", "owned-desktop")
            .put("device_id", "owned-device").put("login_session_id", "owned-login").put("online", true) : null;
        JSONObject data = new JSONObject().put("sessions", new JSONArray()).put("devices", new JSONArray())
            .put("messages", messages).put("hasOlderMessages", hasOlder).put("loadingOlder", loading);
        panel.onState(new AIAssistantController.State(data, owner, session, "", "deepseek-flash",
            "on-request", "", "", "", 0, false, true));
        if (layoutNow) layout();
    }

    private AbsListView.OnScrollListener scrollListener() {
        AbsListView.OnScrollListener listener = Shadows.shadowOf(list).getOnScrollListener();
        assertNotNull("Exercise the listener installed by the production panel", listener);
        return listener;
    }

    private void moveToMessage(int index, int offset) {
        list.setSelectionFromTop(index + list.getHeaderViewsCount(), offset);
        layout();
        scrollListener().onScroll(list, list.getFirstVisiblePosition(), list.getChildCount(), list.getCount());
    }

    private String firstMessage() {
        Object row = list.getItemAtPosition(list.getFirstVisiblePosition());
        assertTrue("The viewport anchor must be an original message", row instanceof JSONObject);
        return ((JSONObject) row).optString("id");
    }

    private int firstOffset() {
        assertTrue(list.getChildCount() > 0);
        return list.getChildAt(0).getTop() - list.getPaddingTop();
    }

    private void layout() {
        panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        panel.layout(0, 0, 400, 800);
    }

    private void settle() {
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        layout();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
        layout();
    }

    @Implements(value = AIAssistantController.class, isInAndroidSdk = false)
    public static final class OwnedController {
        static final List<Consumer<Boolean>> requests = new ArrayList<>();
        @Implementation protected void initialize() { /* No JNI, credentials, databases or model creation. */ }
        @Implementation protected void setListener(AIAssistantController.Listener listener) { }
        @Implementation protected void clearListener(AIAssistantController.Listener listener) { }
        @Implementation protected boolean modelSettingsReady() { return true; }
        @Implementation protected void loadOlder(Consumer<Boolean> completion) { requests.add(completion); }
    }
    @Test public void anAdapterScrollBeforeItsRestoreLayoutCannotAdmitAnotherCreatorPage() throws Exception {
        scrollListener().onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        moveToMessage(1, -11);
        assertEquals("The initial upward gesture must issue exactly one read", 1, OwnedController.requests.size());
        show("owned-local", false, 21, 40, true, true);
        // Preserve the production order: loading state, published page, completion.
        // Hold only the ordinary next layout; there is no request-time anchor replay.
        show("owned-local", false, 1, 40, true, false, false);
        assertFalse("A real original-message restore must be pending before this callback",
            ((String) ReflectionHelpers.getField(list, "restoreId")).isEmpty());
        OwnedController.requests.get(0).accept(true);
        scrollListener().onScroll(list, 0, list.getChildCount(), list.getCount());
        assertEquals("The adapter's temporary leading row cannot overlap the pending restore", 1,
            OwnedController.requests.size());
    }
}
