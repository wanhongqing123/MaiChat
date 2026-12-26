// Own in-memory UI state only: typing must not hide or overlap the attachment entry.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.view.View;
import android.widget.TextView;
import java.io.File;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, qualifiers = "w430dp-h932dp-mdpi")
@org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)
public class ImComposerAccessTest {
    @Test public void typingKeepsKeyboardSendAndAttachmentTargetAndTheOriginalDraft() throws Exception {
        MainActivity host = Robolectric.buildActivity(MainActivity.class).get();
        File owned = new File(host.getCacheDir(), "composer-access-" + System.nanoTime());
        assertTrue(owned.mkdirs());
        LocalSettingsStore settings = new LocalSettingsStore(new File(owned, "settings"));
        settings.save(new RemoteIMSettings("owned-composer"));
        RemoteIMSessionController session = new RemoteIMSessionController(settings,
            new LocalChatHistoryStore(new File(owned, "history")));
        ReflectionHelpers.setField(host, "session", session);
        ReflectionHelpers.setField(host, "displayedOwner", "owned-composer");
        ReflectionHelpers.setField(host, "activeChatUserId", "owned-peer");
        View root = ReflectionHelpers.callInstanceMethod(host, "composer");
        android.app.Activity window = Robolectric.buildActivity(android.app.Activity.class).setup().get();
        window.setContentView(root);
        GrowingMessageEditText editor = ReflectionHelpers.getField(host, "messageInput");
        assertNotNull(editor);
        editor.setText("Owned unsent draft");
        root.measure(View.MeasureSpec.makeMeasureSpec(360, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(700, View.MeasureSpec.AT_MOST));
        root.layout(0, 0, 360, root.getMeasuredHeight());
        View plus = ReflectionHelpers.getField(host, "attachmentButton");
        TextView send = ReflectionHelpers.getField(host, "sendButton");
        assertEquals(View.VISIBLE, plus.getVisibility());
        assertEquals(View.GONE, send.getVisibility());
        assertEquals("添加附件", plus.getContentDescription());
        assertTrue(plus.getWidth() >= 44 && plus.getHeight() >= 44);
        assertEquals(android.view.inputmethod.EditorInfo.IME_ACTION_SEND,
            editor.getImeOptions() & android.view.inputmethod.EditorInfo.IME_MASK_ACTION);
        assertTrue(GrowingMessageEditText.needsSendButton(host, true));
        assertEquals("Owned unsent draft", editor.getText().toString());
        assertTrue(plus.hasOnClickListeners());
        editor.setText("Please review the draft");
        MobilePageReturnTest.capture(root, "chat-ime", 430, 800);
        assertTrue(plus.performClick());
        org.robolectric.shadows.ShadowLooper.idleMainLooper();
        MobilePageReturnTest.capture(root, "chat-plus", 430, 800);
        View tile = root.findViewWithTag(MaiIMAttachmentPanel.Action.ALBUM);
        TextView caption = tile.findViewWithTag("caption");
        assertEquals("相册", caption.getText().toString());
        assertTrue(caption.getHeight() > 0 && caption.getBottom() <= tile.getHeight());
        assertEquals("Please review the draft", editor.getText().toString());
        assertEquals(View.VISIBLE, root.findViewWithTag("im-attachment-panel").getVisibility());
        editor.setText("");
        assertEquals(View.VISIBLE, plus.getVisibility());
        assertEquals(View.GONE, send.getVisibility());
        window.finish();
    }
}
