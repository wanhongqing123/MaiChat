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
        assertArrayEquals(new MaiIMAttachmentPanel.Action[] {
            MaiIMAttachmentPanel.Action.ALBUM, MaiIMAttachmentPanel.Action.CAMERA,
            MaiIMAttachmentPanel.Action.FILE, MaiIMAttachmentPanel.Action.VOICE_INPUT
        }, MaiIMAttachmentPanel.Action.values());
        MaiIMAttachmentPanel.Action[] order = MaiIMAttachmentPanel.Action.values();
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

    @Test public void everyTileDispatchesItsOwnActionOnceAndDisabledPanelDispatchesNothing() {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        List<MaiIMAttachmentPanel.Action> actions = new ArrayList<>();
        View panel = MaiIMAttachmentPanel.create(activity, actions::add);
        for (MaiIMAttachmentPanel.Action action : MaiIMAttachmentPanel.Action.values())
            panel.findViewWithTag(action).performClick();
        assertEquals(Arrays.asList(MaiIMAttachmentPanel.Action.values()), actions);
        panel.setEnabled(false);
        for (MaiIMAttachmentPanel.Action action : MaiIMAttachmentPanel.Action.values()) {
            View tile = panel.findViewWithTag(action);
            assertFalse(tile.isEnabled());
            tile.performClick();
        }
        assertEquals(4, actions.size());
        panel.setEnabled(true);
        assertTrue(panel.findViewWithTag(MaiIMAttachmentPanel.Action.VOICE_INPUT).isEnabled());
    }
}
