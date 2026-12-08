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
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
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
        TextView before = text(rows, "Owned group message 40");
        assertNotNull(before);
        View beforeRow = before;
        while (beforeRow.getParent() != rows) beforeRow = (View) beforeRow.getParent();
        int top = beforeRow.getTop() - scroll.getScrollY();
        retained.add(new RemoteIMGroupMessage("owned-group-row-60", "owned-sdk-60", "owned-group",
            "owned-group-peer", "Owned group message 60", 1_060, RemoteIMGroupMessage.Status.RECEIVED));
        ReflectionHelpers.callInstanceMethod(host, "renderGroupRows");
        settle();
        TextView after = text(rows, "Owned group message 40");
        assertNotNull("Live traffic must not drop the row the user is currently reading", after);
        View afterRow = after;
        while (afterRow.getParent() != rows) afterRow = (View) afterRow.getParent();
        assertEquals("The live append keeps the same original message/pixel anchor", top,
            afterRow.getTop() - scroll.getScrollY());
    }

    private void settle() {
        for (int pass = 0; pass < 3; pass++) {
            Shadows.shadowOf(Looper.getMainLooper()).idle();
            content.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(720, View.MeasureSpec.EXACTLY));
            content.layout(0, 0, 400, 720);
        }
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
