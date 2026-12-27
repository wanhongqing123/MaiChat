// Actual navigation/cloud factories with owned state; no SDK lifecycle, auth or network.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.app.Activity;
import android.content.res.Configuration;
import android.graphics.PorterDuffColorFilter;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.widget.TextView;
import java.util.HashSet;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.ProgressBar;
import java.io.File;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34)
public final class MobileSkyStyleTest {
    @Test @org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)
    @Config(sdk = 34, qualifiers = "mdpi")
    public void cloudQuotaPresentation() throws Exception {
        MainActivity host = Robolectric.buildActivity(MainActivity.class).get();
        MaiCloudDriveDirectory directory = new MaiCloudDriveDirectory();
        directory.activate("owned-sky");
        MaiCloudDriveDialog cloud = new MaiCloudDriveDialog(host, directory);
        View quota = ReflectionHelpers.callInstanceMethod(cloud, "quotaCard");
        MobilePageReturnTest.capture(quota, "cloud", 394, 300);
    }

    @Test public void lightNavigationAndCloudUseScopedSkyRoles() throws Exception { check(false); }
    @Test public void darkNavigationAndCloudUseScopedSkyRoles() throws Exception { check(true); }

    private void check(boolean dark) throws Exception {
        MainActivity host = Robolectric.buildActivity(MainActivity.class).get();
        Configuration configuration = new Configuration(host.getResources().getConfiguration());
        configuration.uiMode = (configuration.uiMode & ~Configuration.UI_MODE_NIGHT_MASK)
            | (dark ? Configuration.UI_MODE_NIGHT_YES : Configuration.UI_MODE_NIGHT_NO);
        host.getResources().updateConfiguration(configuration, host.getResources().getDisplayMetrics());
        MaiChatTheme.configure(host);
        int originalAccent = MaiChatTheme.ACCENT, originalPanel = MaiChatTheme.PANEL;
        try {
            LocalSettingsStore settings = new LocalSettingsStore(new File(host.getCacheDir(), "owned-sky-settings"));
            settings.save(new RemoteIMSettings("owned-sky"));
            RemoteIMSessionController session = new RemoteIMSessionController(settings,
                new LocalChatHistoryStore(new File(host.getCacheDir(), "owned-sky-history")));
            ReflectionHelpers.setField(host, "session", session);
            ReflectionHelpers.setField(host, "activeTab", RemoteIMTab.CLOUD);
            View header = ReflectionHelpers.callInstanceMethod(host, "pageNavigation",
                ReflectionHelpers.ClassParameter.from(String.class, "Owned page"),
                ReflectionHelpers.ClassParameter.from(Runnable.class, () -> {}));
            View bar = ReflectionHelpers.callInstanceMethod(host, "bottomTabBar");
            int expectedPage = MaiChatTheme.PANEL;
            int expectedAction = dark ? MaiChatTypographyTokens.CLOUDACTION_DARK_COLOR
                : MaiChatTypographyTokens.CLOUDACTION_COLOR;
            assertEquals("Navigation background must remain at its accepted baseline", expectedPage,
                ((ColorDrawable) header.getBackground()).getColor());
            // ChatChrome paints the top separator over a separate page surface.
            android.graphics.drawable.LayerDrawable surface =
                (android.graphics.drawable.LayerDrawable) bar.getBackground();
            assertEquals(MaiChatTheme.PAGE, ((ColorDrawable) surface.getDrawable(0)).getColor());
            assertEquals(2, surface.getNumberOfLayers());
            assertTrue(surface.getLayerHeight(1) >= 1);
            View cloudTab = named(bar, "云盘");
            assertNotNull(cloudTab); assertTrue(cloudTab.isSelected());
            ImageView selected = (ImageView) ((ViewGroup) cloudTab).getChildAt(0);
            assertEquals(MaiChatTheme.TEXT, ((TextView) ((ViewGroup) header).getChildAt(0)).getCurrentTextColor());
            assertGradient(selected);
            View back = named(header, "返回"); assertNotNull(back); assertGradient(back);
            View inactive = named(bar, "消息");
            ImageView inactiveIcon = (ImageView) ((ViewGroup) inactive).getChildAt(0);
            assertEquals(MaiChatTheme.SECONDARY, Shadows.shadowOf((PorterDuffColorFilter) inactiveIcon.getColorFilter()).getColor());

            MaiCloudDriveDirectory directory = new MaiCloudDriveDirectory(); directory.activate("owned-sky");
            MaiCloudDriveDialog cloud = new MaiCloudDriveDialog(host, directory);
            View quota = ReflectionHelpers.callInstanceMethod(cloud, "quotaCard");
            ProgressBar meter = ReflectionHelpers.getField(cloud, "quotaProgress");
            assertEquals("Cloud progress must use its dedicated blue role",
                dark ? MaiChatTypographyTokens.CLOUDPROGRESS_DARK_COLOR : MaiChatTypographyTokens.CLOUDPROGRESS_COLOR,
                meter.getProgressTintList().getDefaultColor());
            assertEquals("The list background follows the ordinary grouped page, not the sky wash",
                MaiChatTheme.GROUPED_PAGE, MaiCloudColors.page());
            assertArrayEquals(new int[]{MaiCloudColors.soft(), MaiCloudColors.card()},
                ((GradientDrawable) quota.getBackground()).getColors());
            AtomicInteger actions = new AtomicInteger();
            Button resume = ReflectionHelpers.callInstanceMethod(cloud, "button",
                ReflectionHelpers.ClassParameter.from(String.class, "继续上传"),
                ReflectionHelpers.ClassParameter.from(Runnable.class, actions::incrementAndGet));
            assertEquals(expectedAction, ((GradientDrawable) resume.getBackground()).getColor().getDefaultColor());
            resume.performClick(); assertEquals(1, actions.get());
            Button discard = ReflectionHelpers.callInstanceMethod(cloud, "button",
                ReflectionHelpers.ClassParameter.from(String.class, "放弃"),
                ReflectionHelpers.ClassParameter.from(Runnable.class, () -> {}));
            assertEquals("Destructive actions retain their original meaning", MaiChatTheme.DANGER,
                discard.getCurrentTextColor());
            assertEquals(originalAccent, MaiChatTheme.ACCENT); assertEquals(originalPanel, MaiChatTheme.PANEL);
        } finally {
            configuration.uiMode = (configuration.uiMode & ~Configuration.UI_MODE_NIGHT_MASK) | Configuration.UI_MODE_NIGHT_NO;
            host.getResources().updateConfiguration(configuration, host.getResources().getDisplayMetrics());
            MaiChatTheme.configure(host);
        }
    }

    private static void assertGradient(View icon) {
        icon.measure(View.MeasureSpec.makeMeasureSpec(48, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(48, View.MeasureSpec.EXACTLY));
        icon.layout(0, 0, 48, 48);
        Bitmap pixels = Bitmap.createBitmap(48, 48, Bitmap.Config.ARGB_8888);
        icon.draw(new Canvas(pixels));
        HashSet<Integer> colors = new HashSet<>();
        for (int y = 0; y < 48; ++y) for (int x = 0; x < 48; ++x) {
            int color = pixels.getPixel(x, y);
            if (Color.alpha(color) > 220 && Color.blue(color) > Color.red(color) + 30) colors.add(color);
        }
        pixels.recycle();
        assertTrue("An active navigation glyph must contain a real blue ramp, not flat black/gray", colors.size() > 8);
    }

    private static View named(View root, String name) {
        if (name.contentEquals(root.getContentDescription() == null ? "" : root.getContentDescription())) return root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); ++index) {
            View found = named(((ViewGroup) root).getChildAt(index), name); if (found != null) return found;
        }
        return null;
    }
}
