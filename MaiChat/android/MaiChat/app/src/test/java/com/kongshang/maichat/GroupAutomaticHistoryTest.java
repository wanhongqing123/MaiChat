// Real group page factories with owned in-memory rows; no Activity SDK lifecycle or network.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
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
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi")
public final class GroupAutomaticHistoryTest {
    @Rule public final TemporaryFolder files = new TemporaryFolder();
    private Activity surface;
    private MainActivity host;
    private RemoteIMSessionController session;
    private LinearLayout content;
    private ScrollView scroll;

    @Before public void setup() throws Exception {
        surface = Robolectric.buildActivity(Activity.class).setup().get();
        host = Robolectric.buildActivity(MainActivity.class).get();
        File root = files.newFolder("owned-group-history");
        LocalSettingsStore settings = new LocalSettingsStore(new File(root, "settings"));
        settings.save(new RemoteIMSettings("owned-group-owner"));
        session = new RemoteIMSessionController(settings,
            new LocalChatHistoryStore(new File(root, "legacy")));
        Map<String, RemoteIMGroup> groups = ReflectionHelpers.getField(session, "groupsById");
        groups.put("owned-group", new RemoteIMGroup("owned-group", "Owned history group", 2));
        Map<String, List<RemoteIMGroupMessage>> histories = ReflectionHelpers.getField(session, "groupMessagesById");
        List<RemoteIMGroupMessage> messages = new ArrayList<>();
        for (int index = 0; index < 60; index++) messages.add(new RemoteIMGroupMessage(
            "owned-group-row-" + index, "owned-sdk-" + index, "owned-group", "owned-group-peer",
            "Owned group message " + index, 1_000 + index, RemoteIMGroupMessage.Status.RECEIVED));
        histories.put("owned-group", messages);
        ReflectionHelpers.setField(host, "session", session);
        ReflectionHelpers.setField(host, "displayedOwner", "owned-group-owner");
        ReflectionHelpers.setField(host, "activeGroupId", "owned-group");
        ReflectionHelpers.setField(host, "groupWindowSize", 20);
        content = new LinearLayout(host);
        content.setOrientation(LinearLayout.VERTICAL);
        ReflectionHelpers.setField(host, "content", content);
        MaiChatTheme.configure(host);
        MaiChatTypography.configure(host);
        // This owned host intentionally skips onCreate/SDK initialization, but
        // its ordinary shared rows still use the production Markdown renderer.
        MarkdownRenderer.initialize(host);
        ReflectionHelpers.callInstanceMethod(host, "renderGroupDetail",
            ReflectionHelpers.ClassParameter.from(String.class, "owned-group"));
        surface.setContentView(content);
        scroll = ReflectionHelpers.getField(host, "groupScroll");
        settle();
    }

    @After public void cleanup() {
        ((ExecutorService) ReflectionHelpers.getField(host, "mediaExecutor")).shutdownNow();
        surface.finish();
    }

    @Test public void groupHistoryHasNoLoadEarlierControl() {
        assertNull("Earlier group history is discovered by scrolling, without a load button",
            named(content, "加载更早群消息"));
        assertNull("The retired load-earlier text must not remain as a different clickable row",
            text(content, "加载更早消息"));
    }

    @Test public void upwardNearTopScrollRevealsOneCachedPageAndKeepsTheVisibleRowOffset() {
        LinearLayout rows = ReflectionHelpers.getField(host, "groupRows");
        assertTrue(rows.getHeight() > scroll.getHeight());
        scroll.scrollTo(0, 600);
        settle();
        final int nextY = 64;
        View expectedRow = null;
        String expectedText = null;
        for (int index = 0; index < rows.getChildCount(); index++) {
            View candidate = rows.getChildAt(index);
            TextView body = messageText(candidate);
            if (body != null && candidate.getBottom() > nextY) {
                expectedRow = candidate; expectedText = body.getText().toString(); break;
            }
        }
        assertNotNull(expectedRow);
        int expectedTop = expectedRow.getTop() - nextY;
        scroll.scrollTo(0, nextY);
        settle();
        assertEquals("One upward near-top demand must reveal one bounded cached page", 40,
            (int) ReflectionHelpers.getField(host, "groupWindowSize"));
        TextView retained = text(rows, expectedText);
        assertNotNull("The reader's message remains mounted after prepending", retained);
        View retainedRow = retained;
        while (retainedRow.getParent() != rows) retainedRow = (View) retainedRow.getParent();
        assertEquals("Prepending keeps the current message at the same pixel offset", expectedTop,
            retainedRow.getTop() - scroll.getScrollY());
        assertNull(named(content, "加载更早群消息"));
    }

    @Test public void aLiveAppendCannotEvictTheOldestVisibleRowFromTheLoadedWindow() {
        Map<String, List<RemoteIMGroupMessage>> histories = ReflectionHelpers.getField(session, "groupMessagesById");
        List<RemoteIMGroupMessage> retained = new ArrayList<>(histories.get("owned-group").subList(40, 60));
        histories.put("owned-group", retained);
        ReflectionHelpers.callInstanceMethod(host, "renderGroupRows");
        settle();
        scroll.scrollTo(0, 0);
        settle();
        LinearLayout rows = ReflectionHelpers.getField(host, "groupRows");
        View beforeRow = groupMessageRow(rows, "owned-group-row-40", "Owned group message 40");
        assertNotNull(beforeRow);
        int top = beforeRow.getTop() - scroll.getScrollY();
        retained.add(new RemoteIMGroupMessage("owned-group-row-60", "owned-sdk-60", "owned-group",
            "owned-group-peer", "Owned group message 60", 1_060, RemoteIMGroupMessage.Status.RECEIVED));
        ReflectionHelpers.callInstanceMethod(host, "renderGroupRows");
        settle();
        View afterRow = groupMessageRow(rows, "owned-group-row-40", "Owned group message 40");
        assertNotNull("Live traffic must not drop the row the user is currently reading", afterRow);
        assertEquals("The live append keeps the same original message/pixel anchor", top,
            afterRow.getTop() - scroll.getScrollY());
    }

    private void settle() {
        for (int pass = 0; pass < 3; pass++) {
            awaitMarkdownWorker();
            content.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(720, View.MeasureSpec.EXACTLY));
            content.layout(0, 0, 400, 720);
        }
    }
    private void awaitMarkdownWorker() {
        CountDownLatch ready = new CountDownLatch(1);
        // Queue a barrier through the ordinary worker after the real page's
        // preparation. This does not replace parsing or any group UI callback.
        MarkdownRenderer.preparePresentations(Collections.emptyList(), () -> true, ready::countDown);
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(5);
        while (ready.getCount() != 0 && System.nanoTime() < deadline) {
            Shadows.shadowOf(Looper.getMainLooper()).idle();
            try { ready.await(2, TimeUnit.MILLISECONDS); }
            catch (InterruptedException error) {
                Thread.currentThread().interrupt();
                throw new AssertionError("Interrupted waiting for the ordinary Markdown worker", error);
            }
        }
        assertEquals("The real page's Markdown preparation must complete before inspecting its rows", 0, ready.getCount());
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }
    private static View groupMessageRow(LinearLayout rows, String originalId, String originalMarkdown) {
        StringBuilder mounted = new StringBuilder();
        for (int index = 0; index < rows.getChildCount(); index++) {
            View row = rows.getChildAt(index);
            if (!(row instanceof MessageRowView)) continue;
            MessagePresentation value = ReflectionHelpers.getField(row, "value");
            if (mounted.length() > 0) mounted.append(',');
            mounted.append(value.source.messageId);
            if (!originalId.equals(value.source.messageId)) continue;
            assertEquals("The actual shared row keeps the original display identity", originalId, value.displayRowId);
            assertEquals("The message belongs to the owned group", "owned-group", value.visibleScope.conversationId);
            assertEquals("Copy source remains the exact original message", originalMarkdown, value.copyBody);
            MarkdownContentView markdown = markdown(row);
            assertNotNull("The actual source row must contain its production Markdown view", markdown);
            assertEquals("Locate the original message without normalizing its source", originalMarkdown, markdown.getMarkdown());
            assertTrue("The original body remains visibly rendered", markdown.getText().toString().startsWith(originalMarkdown));
            // Only this fixture's short owned message is recorded. Inline date
            // metadata may change visible text while the original source stays exact.
            System.out.println("Owned group anchor source=" + value.source.messageId + " display=" + value.displayRowId
                + " markdown=" + markdown.getMarkdown() + " visible=" + markdown.getText().toString().replace("\n", "\\n"));
            return row;
        }
        System.out.println("Owned group anchor not mounted: expected=" + originalId + " actual=" + mounted);
        return null;
    }
    private static MarkdownContentView markdown(View root) {
        if (root instanceof MarkdownContentView) return (MarkdownContentView) root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            MarkdownContentView found = markdown(((ViewGroup) root).getChildAt(index));
            if (found != null) return found;
        }
        return null;
    }
    private static View named(View root, String description) {
        if (description.equals(String.valueOf(root.getContentDescription()))) return root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            View found = named(((ViewGroup) root).getChildAt(index), description);
            if (found != null) return found;
        }
        return null;
    }
    private static TextView text(View root, String expected) {
        if (root instanceof TextView && expected.contentEquals(((TextView) root).getText())) return (TextView) root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            TextView found = text(((ViewGroup) root).getChildAt(index), expected);
            if (found != null) return found;
        }
        return null;
    }
    private static TextView messageText(View root) {
        if (root instanceof TextView && ((TextView) root).getText().toString().startsWith("Owned group message "))
            return (TextView) root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            TextView found = messageText(((ViewGroup) root).getChildAt(index));
            if (found != null) return found;
        }
        return null;
    }
}
