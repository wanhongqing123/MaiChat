package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import androidx.test.core.app.ApplicationProvider;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

// Exercise the merged manifest so a debug overlay cannot reintroduce a second icon.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class LauncherIdentityTest {
    @Test public void launcherReturnsToTheExistingLoginScreen() throws Exception {
        Context context = ApplicationProvider.getApplicationContext();
        assertEquals(android.content.pm.ActivityInfo.LAUNCH_SINGLE_TOP, context.getPackageManager()
            .getActivityInfo(new ComponentName(context, MainActivity.class), 0).launchMode);
    }

    @Test public void onlyNormalPackageAppearsOnHomeScreen() throws Exception {
        Context context = ApplicationProvider.getApplicationContext();
        PackageManager pm = context.getPackageManager();
        String id = context.getPackageName();
        boolean isolated = id.endsWith(".isolated");
        Intent home = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
            .setPackage(id);
        assertEquals(isolated ? 0 : 1, pm.queryIntentActivities(home, 0).size());
        assertEquals(isolated ? "MaiChat 隔离测试" : "麦作",
            pm.getApplicationLabel(context.getApplicationInfo()).toString());
        // Robolectric's package manager can return its default bitmap.
        // Verify the merged manifest resource and inflate the actual launcher.
        assertEquals(R.mipmap.ic_launcher, context.getApplicationInfo().icon);
        assertTrue(context.getDrawable(context.getApplicationInfo().icon)
            instanceof android.graphics.drawable.AdaptiveIconDrawable);
        // UI instrumentation still launches the real MainActivity explicitly.
        assertTrue(pm.getActivityInfo(new ComponentName(context, MainActivity.class), 0).enabled);
    }
}
