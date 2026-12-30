// Owned production chat factory/scroll listener; account chrome and Markdown work are held boundaries.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.view.View;
import android.widget.AbsListView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.function.BooleanSupplier;
import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.shadows.ShadowActivity;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {ImAutomaticHistoryTest.OwnedHeader.class,
    ImAutomaticHistoryTest.HeldMarkdown.class})
public final class ImAutomaticHistoryTest {
    @Rule public final TemporaryFolder files = new TemporaryFolder();
    private MainActivity host;
    private RemoteIMSessionController session;
    private ChatMessageList list;
    private AbsListView.OnScrollListener scroll;

    @Implements(value = MainActivity.class, isInAndroidSdk = false)
    public static final class OwnedHeader extends ShadowActivity {
        @Implementation protected View chatDetailHeader(RemoteIMContact peer) {
            // The history factory/listener is real; its unrelated remote-desktop
            // header must not instantiate an SDK in this owned JVM fixture.
            return new TextView(org.robolectric.RuntimeEnvironment.getApplication());
        }
    }
    @Implements(value = MarkdownRenderer.class, isInAndroidSdk = false)
    public static final class HeldMarkdown {
        static int requests;
        @Implementation protected static void preparePresentations(List<MarkdownRenderer.Presentation> sources,
                BooleanSupplier current, Runnable completion) {
            if (++requests == 1) { if (current.getAsBoolean()) completion.run(); return; }
            // Hold presentation completion so repeated scroll callbacks exercise
            // the ordinary page/presentation single-flight boundary.
        }
    }

    @Before public void setup() throws Exception {
        HeldMarkdown.requests = 0;
        host = Robolectric.buildActivity(MainActivity.class).get();
        File root = files.newFolder("owned-im-scroll-history");
        LocalSettingsStore settings = new LocalSettingsStore(new File(root, "settings"));
        settings.save(new RemoteIMSettings("owned-im-owner"));
        session = new RemoteIMSessionController(settings, new LocalChatHistoryStore(new File(root, "legacy")));
        // The real page factory resolves its peer from contacts(); selecting an
        // ID or merging messages alone does not create that contact.
        session.addContact("owned-im-peer");
        assertTrue("The owned conversation must satisfy the real page-entry guard",
            session.chatState().contacts().stream().anyMatch(peer -> peer.userId().equals("owned-im-peer")));
        for (int index = 0; index < 60; index++) session.chatState().mergeMessages(java.util.Collections.singletonList(
            new RemoteIMMessage("owned-im-" + index, "owned-sdk-" + index, "owned-im-peer", "owned-im-owner",
                "Owned cached row " + index, RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
                index, null, null, null, null, RemoteIMOrigin.HUMAN)));
        ReflectionHelpers.setField(host, "session", session);
        ReflectionHelpers.setField(host, "displayedOwner", "owned-im-owner");
        ReflectionHelpers.setField(host, "activeChatUserId", "owned-im-peer");
        ReflectionHelpers.setField(host, "messageWindowSize", 20);
        LinearLayout content = new LinearLayout(host);
        content.setOrientation(LinearLayout.VERTICAL);
        ReflectionHelpers.setField(host, "content", content);
        ReflectionHelpers.callInstanceMethod(host, "renderChatDetail",
            ReflectionHelpers.ClassParameter.from(String.class, "owned-im-peer"));
        list = ReflectionHelpers.getField(host, "currentMessageList");
        assertNotNull("The real page factory must mount the owned peer's message list", list);
        // ShadowAbsListView intercepts setOnScrollListener and stores the real
        // production listener separately from Android's mOnScrollListener field.
        scroll = Shadows.shadowOf(list).getOnScrollListener();
        assertNotNull("Exercise the private IM page's production scroll listener", scroll);
    }

    @After public void cleanup() {
        if (host != null) ((ExecutorService) ReflectionHelpers.getField(host, "mediaExecutor")).shutdownNow();
    }

    @Test public void typingDoesNotRequestMessagePresentationOnEachKey() {
        android.widget.EditText input = ReflectionHelpers.getField(host, "messageInput");
        int before = HeldMarkdown.requests;
        int[] strokes = {0};
        input.setBackground(new android.graphics.drawable.InsetDrawable(
                new android.graphics.drawable.GradientDrawable() {
                    @Override public void setStroke(int width, int color) {
                        super.setStroke(width, color);
                        strokes[0]++;
                    }
                }, 0));
        android.view.inputmethod.InputConnection ime =
            input.onCreateInputConnection(new android.view.inputmethod.EditorInfo());
        assertTrue(ime.setComposingText("ni", 1));
        assertTrue(ime.commitText("你", 1));
        for (int i = 0; i < 24; i++) assertTrue(ime.commitText("a", 1));
        assertEquals("你" + "a".repeat(24), input.getText().toString());
        assertEquals(before, HeldMarkdown.requests);
        assertEquals(1, strokes[0]);
    }

    @Test public void upwardNearTopDemandRevealsCachedRowsEvenWhenTheDatabaseIsExhausted() {
        assertFalse(session.hasEarlierMessages("owned-im-peer"));
        scroll.onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        scroll.onScroll(list, 10, 6, 20);
        scroll.onScroll(list, 1, 6, 20);
        assertEquals("Cached older rows must remain reachable after the last SQL page", 40,
            (int) ReflectionHelpers.getField(host, "messageWindowSize"));
    }

    @Test public void repeatedDemandCannotExpandAgainWhileTheEarlierPresentationIsHeld() {
        Map<String, Boolean> earlier = ReflectionHelpers.getField(session, "hasEarlierByUserId");
        earlier.put("owned-im-peer", true);
        scroll.onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        scroll.onScroll(list, 8, 6, 20);
        scroll.onScroll(list, 0, 6, 20);
        scroll.onScroll(list, 0, 6, 20);
        assertEquals("One upward visit reveals one page until its presentation is applied", 40,
            (int) ReflectionHelpers.getField(host, "messageWindowSize"));
    }

    @Test public void programmaticNearTopAndDownwardScrollingDoNotRequestHistory() {
        scroll.onScroll(list, 0, 6, 20);
        assertEquals(20, (int) ReflectionHelpers.getField(host, "messageWindowSize"));
        scroll.onScrollStateChanged(list, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        scroll.onScroll(list, 0, 6, 20);
        scroll.onScroll(list, 1, 6, 20);
        assertEquals("A downward visit is not an earlier-history demand", 20,
            (int) ReflectionHelpers.getField(host, "messageWindowSize"));
    }
    @Test public void anAdapterScrollBeforeItsRestoreLayoutCannotAdmitAnotherPrivatePage() throws Exception {
        ChatMessageList viewport = new ChatMessageList(host, message -> {
            TextView row = new TextView(host);
            row.setText(message.text()); row.setHeight(100);
            return row;
        });
        ReflectionHelpers.setField(host, "currentMessageList", viewport);
        ReflectionHelpers.setField(host, "messageWindowSize", 40);
        ReflectionHelpers.setField(host, "messageWindowStartId", null);
        ReflectionHelpers.setField(host, "earlierPresentationPending", false);
        ReflectionHelpers.callInstanceMethod(host, "configureChatHistoryPaging",
            ReflectionHelpers.ClassParameter.from(ChatMessageList.class, viewport),
            ReflectionHelpers.ClassParameter.from(String.class, "owned-im-peer"));
        AbsListView.OnScrollListener listener = Shadows.shadowOf(viewport).getOnScrollListener();
        assertNotNull(listener);
        List<RemoteIMMessage> all = session.chatState().messagesWith("owned-im-peer");
        viewport.update(new java.util.ArrayList<>(all.subList(20, 40)), null, 0);
        layoutPendingRestoreViewport(viewport);
        viewport.setSelectionFromTop(1, -11);
        layoutPendingRestoreViewport(viewport);
        assertNotNull("The live original-message anchor must exist before applying the page", viewport.firstVisibleMessageId());
        listener.onScrollStateChanged(viewport, AbsListView.OnScrollListener.SCROLL_STATE_TOUCH_SCROLL);
        listener.onScroll(viewport, 1, viewport.getChildCount(), viewport.getCount());
        // Adapter publication is complete, but the ordinary next layout has not run.
        // This is precisely the interval between clearing the old preparation gate
        // and ChatMessageList restoring the current original-message anchor.
        viewport.update(new java.util.ArrayList<>(all.subList(0, 40)), null, 0);
        assertEquals("RESTORE", ReflectionHelpers.getField(viewport, "position").toString());
        listener.onScroll(viewport, 0, viewport.getChildCount(), viewport.getCount());
        assertEquals("The adapter's temporary leading row cannot admit a second history page before restore", 40,
            (int) ReflectionHelpers.getField(host, "messageWindowSize"));
    }

    private static void layoutPendingRestoreViewport(ChatMessageList viewport) {
        viewport.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(600, View.MeasureSpec.EXACTLY));
        viewport.layout(0, 0, 400, 600);
    }
}
