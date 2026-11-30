// Native themes must resolve the same compiled palette as custom views in both appearances.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.util.TypedValue;
import android.view.ContextThemeWrapper;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, qualifiers = "mdpi")
@GraphicsMode(GraphicsMode.Mode.NATIVE)
public final class MaiChatStyleResourcesTest {
    @Test public void lightNativeControlsAndDialogsUseTheCompiledPalette() {
        verify(false);
    }

    @Test public void darkNativeControlsAndDialogsUseTheCompiledPalette() {
        verify(true);
    }

    private static void verify(boolean dark) {
        Context base = RuntimeEnvironment.getApplication();
        Configuration configuration = new Configuration(base.getResources().getConfiguration());
        configuration.uiMode = (configuration.uiMode & ~Configuration.UI_MODE_NIGHT_MASK)
            | (dark ? Configuration.UI_MODE_NIGHT_YES : Configuration.UI_MODE_NIGHT_NO);
        Context context = new ContextThemeWrapper(base.createConfigurationContext(configuration),
            dark ? R.style.AppThemeDark : R.style.AppTheme);
        MaiChatTheme.configure(context);
        assertEquals(MaiChatTheme.PANEL, attribute(context, android.R.attr.colorBackground));
        assertEquals(MaiChatTheme.TEXT, attribute(context, android.R.attr.textColorPrimary));
        assertEquals(MaiChatTheme.LINK, attribute(context, android.R.attr.textColorLink));
        assertEquals(MaiChatTheme.SELECTION, attribute(context, android.R.attr.textColorHighlight));
        TypedValue dialogTheme = new TypedValue();
        assertTrue(context.getTheme().resolveAttribute(android.R.attr.alertDialogTheme, dialogTheme, true));
        Context dialog = new ContextThemeWrapper(context, dialogTheme.resourceId);
        assertEquals(MaiChatTheme.PANEL, attribute(dialog, android.R.attr.colorBackground));
        assertEquals(MaiChatTheme.LINK, attribute(dialog, android.R.attr.textColorLink));
        android.graphics.drawable.Drawable background = dialog.getDrawable(R.drawable.popup_surface);
        assertNotNull(background);
        Bitmap pixels = Bitmap.createBitmap(120, 120, Bitmap.Config.ARGB_8888);
        try {
            background.setBounds(0, 0, 120, 120);
            background.draw(new Canvas(pixels));
            assertEquals(MaiChatTheme.PANEL, pixels.getPixel(60, 60));
            assertEquals("Native dialog contour must use the popup role", MaiChatTheme.POPUP_BORDER,
                pixels.getPixel(60, 1));
        } finally {
            pixels.recycle();
        }
    }

    private static int attribute(Context context, int id) {
        android.content.res.TypedArray values = context.obtainStyledAttributes(new int[]{id});
        try { return values.getColor(0, 0); }
        finally { values.recycle(); }
    }
}
