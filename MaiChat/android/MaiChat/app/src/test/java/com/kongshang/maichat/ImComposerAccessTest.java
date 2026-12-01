// Own in-memory UI state only: typing must not hide or overlap the attachment entry.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.graphics.Rect;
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
@Config(sdk = 34, qualifiers = "mdpi")
public class ImComposerAccessTest {
    @Test public void typingKeepsDistinctSendAndAttachmentTargetsAndTheOriginalDraft() throws Exception {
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
        GrowingMessageEditText editor = ReflectionHelpers.getField(host, "messageInput");
        assertNotNull(editor);
        editor.setText("Owned unsent draft");
        root.measure(View.MeasureSpec.makeMeasureSpec(360, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(700, View.MeasureSpec.AT_MOST));
        root.layout(0, 0, 360, root.getMeasuredHeight());
        View plus = ReflectionHelpers.getField(host, "attachmentButton");
        TextView send = ReflectionHelpers.getField(host, "sendButton");
        assertEquals(View.VISIBLE, plus.getVisibility());
        assertEquals(View.VISIBLE, send.getVisibility());
        assertEquals("添加附件", plus.getContentDescription());
        assertTrue(plus.getWidth() >= 44 && plus.getHeight() >= 44);
        assertTrue(send.getWidth() >= 44 && send.getHeight() >= 44);
        Rect a = new Rect(plus.getLeft(), plus.getTop(), plus.getRight(), plus.getBottom());
        Rect b = new Rect(send.getLeft(), send.getTop(), send.getRight(), send.getBottom());
        assertFalse("Typing must not overlay Send over the attachment target", Rect.intersects(a, b));
        assertEquals("Owned unsent draft", editor.getText().toString());
        assertTrue(plus.hasOnClickListeners());
        editor.setText("");
        assertEquals(View.VISIBLE, plus.getVisibility());
        assertEquals(View.GONE, send.getVisibility());
    }
}
