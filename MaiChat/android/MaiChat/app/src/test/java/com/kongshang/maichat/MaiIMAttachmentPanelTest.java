// 文件作用：验证 IM 附件面板真实布局、动作分派及禁用状态，不打开系统或网络功能。
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.view.View;
import android.view.ViewGroup;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, qualifiers = "mdpi")
public class MaiIMAttachmentPanelTest {
    private static final MaiIMAttachmentPanel.Action[] IM = {
        MaiIMAttachmentPanel.Action.ALBUM, MaiIMAttachmentPanel.Action.CAMERA,
        MaiIMAttachmentPanel.Action.FILE, MaiIMAttachmentPanel.Action.VOICE_INPUT
    };
    @Test public void onlyOrdinaryActionsRemainInOneRow() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        List<MaiIMAttachmentPanel.Action> actions = new ArrayList<>();
        View panel = MaiIMAttachmentPanel.create(activity, actions::add);
        panel.measure(View.MeasureSpec.makeMeasureSpec(360, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        panel.layout(0, 0, 360, panel.getMeasuredHeight());
        ViewGroup rows = (ViewGroup) panel;
        assertEquals(1, rows.getChildCount());
        ViewGroup first = (ViewGroup) rows.getChildAt(0);
        assertEquals(4, first.getChildCount());
        MaiIMAttachmentPanel.Action[] order = IM;
        for (int index = 0; index < 4; index++) {
            View tile = first.getChildAt(index);
            assertEquals(order[index], tile.getTag());
            assertTrue(tile.isClickable());
            android.widget.TextView title = (android.widget.TextView) ((ViewGroup) tile).getChildAt(1);
            assertTrue(title.getText().length() > 0);
            assertEquals(tile.getContentDescription(), title.getText());
            assertTrue(tile.getWidth() >= 44 && tile.getHeight() >= 44);
            assertEquals(first.getChildAt(0).getWidth(), tile.getWidth());
        }
        assertTrue(first.getBottom() <= panel.getHeight() - panel.getPaddingBottom());
        panel.measure(View.MeasureSpec.makeMeasureSpec(360, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(700, View.MeasureSpec.AT_MOST));
        assertTrue("Attachment panel must leave the conversation visible", panel.getMeasuredHeight() < 350);
        assertTrue(actions.isEmpty());
    }

    @Test public void noFriendBindingOrAutomaticReplyHooksRemain() {
        assertThrows(IllegalArgumentException.class, () -> MaiIMAttachmentPanel.Action.valueOf("SESSION_BINDING"));
        assertThrows(IllegalArgumentException.class, () -> MaiIMAttachmentPanel.Action.valueOf("AI_REPLY"));
        for (Class<?> type : Arrays.asList(MainActivity.class, AIAssistantController.class,
                TencentIMClient.class, RemoteIMSessionController.class)) {
            for (java.lang.reflect.Method method : type.getDeclaredMethods())
                assertFalse(method.getName(), Arrays.asList("showSessionIMBindingDialog", "setSessionIMBindings",
                    "sessionIMBackend", "nativeSessionIMControl", "pumpSessionIM", "sendSessionIM",
                    "sendSessionIMActivity").contains(method.getName()));
        }
    }

    @Test public void independentReplyBackendAndSuggestionStateAreRemoved() {
        assertFalse(Arrays.stream(AIAssistantController.class.getDeclaredMethods())
            .anyMatch(method -> method.getName().equals("suggestReplies")));
        assertFalse(Arrays.stream(MainActivity.class.getDeclaredMethods())
            .anyMatch(method -> method.getName().equals("requestAiReplySuggestions")
                || method.getName().equals("renderAiReplySuggestions")));
        assertFalse(Arrays.stream(MainActivity.class.getDeclaredFields())
            .anyMatch(field -> field.getName().startsWith("aiReplySuggestions")));
    }

    @Test public void creatorWrapsScreenSharingBelowTheFirstColumn() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        List<MaiIMAttachmentPanel.Action> actions = new ArrayList<>();
        MaiIMAttachmentPanel panel = MaiIMAttachmentPanel.creator(activity, actions::add);
        assertEquals(2, panel.getChildCount());
        assertNull(panel.findViewWithTag(MaiIMAttachmentPanel.Action.VOICE_INPUT));
        ViewGroup first = (ViewGroup) panel.getChildAt(0);
        ViewGroup last = (ViewGroup) panel.getChildAt(1);
        ViewGroup screen = (ViewGroup) last.getChildAt(0);
        for (int width : new int[]{320, 400}) {
            panel.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
            panel.layout(0, 0, width, panel.getMeasuredHeight());
            assertEquals(14, last.getTop() - first.getBottom());
            assertEquals(18, screen.getLeft() + last.getLeft());
            assertEquals(first.getChildAt(0).getWidth(), screen.getWidth());
            View box = screen.getChildAt(0);
            assertEquals(Math.min(64, screen.getWidth()), box.getWidth());
            assertEquals(box.getWidth(), box.getHeight());
        }
        for (int i = 0; i < 4; i++) first.getChildAt(i).performClick();
        screen.performClick();
        assertEquals(Arrays.asList(MaiIMAttachmentPanel.Action.ALBUM, MaiIMAttachmentPanel.Action.CAMERA,
            MaiIMAttachmentPanel.Action.FILE, MaiIMAttachmentPanel.Action.MUSIC, MaiIMAttachmentPanel.Action.SCREEN), actions);
        panel.setScreenSharing(true);
        assertEquals("停止共享", ((android.widget.TextView) screen.getChildAt(1)).getText().toString());
    }

    @Test public void everyTileDispatchesItsOwnActionOnceAndDisabledPanelDispatchesNothing() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        List<MaiIMAttachmentPanel.Action> actions = new ArrayList<>();
        View panel = MaiIMAttachmentPanel.create(activity, actions::add);
        for (MaiIMAttachmentPanel.Action action : IM)
            panel.findViewWithTag(action).performClick();
        assertEquals(Arrays.asList(IM), actions);
        panel.setEnabled(false);
        for (MaiIMAttachmentPanel.Action action : IM) {
            View tile = panel.findViewWithTag(action);
            assertFalse(tile.isEnabled());
            tile.performClick();
        }
        assertEquals(4, actions.size());
        panel.setEnabled(true);
        assertTrue(panel.findViewWithTag(MaiIMAttachmentPanel.Action.VOICE_INPUT).isEnabled());
    }
}
