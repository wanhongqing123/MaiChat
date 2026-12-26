package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Intent;
import java.io.File;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

// Both callers keep ownership of a pre-allocated file. Never accept a result-supplied path.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class ComposerCaptureTest {
    @Test public void videoResultUsesOnlyTheOriginalCaptureLocation() {
        File file = new File("owned/shot.jpg");
        assertEquals(file, ComposerCaptureActivity.result(file, null));
        Intent result = new Intent().putExtra("video", true).putExtra("path", "other.mp4");
        assertEquals(new File("owned/shot.jpg.mp4"), ComposerCaptureActivity.result(file, result));
    }
    @Test public void releaseAfterLongPressOrCancelCannotTakeAPhoto() {
        ComposerCaptureActivity.Shutter press = new ComposerCaptureActivity.Shutter();
        press.down();
        assertTrue(press.photoOnRelease());
        assertFalse(press.photoOnRelease());
        press.down();
        assertTrue(press.beginVideo());
        assertFalse(press.photoOnRelease());
        press.down();
        press.cancel();
        assertFalse(press.beginVideo());
        assertFalse(press.photoOnRelease());
    }
}
