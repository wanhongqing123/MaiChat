package com.kongshang.maichat.tools;

import android.location.Location;
import android.location.LocationManager;
import android.os.SystemClock;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

import static org.junit.Assert.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class MobileLocationFixTest {
    private static Location sample(String provider, float meters) {
        Location location = new Location(provider);
        location.setAccuracy(meters);
        location.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos());
        return location;
    }

    @Test public void networkDoesNotMaskBetterSatelliteOrFusedFix() {
        MobileLocationFix read = new MobileLocationFix(true);
        CountDownLatch ready = ReflectionHelpers.getField(read, "ready");
        read.onLocationChanged(sample(LocationManager.NETWORK_PROVIDER, 2000));
        assertEquals(1, ready.getCount());
        read.onLocationChanged(sample(LocationManager.GPS_PROVIDER, 22));
        read.onLocationChanged(sample(LocationManager.NETWORK_PROVIDER, 46));
        Location best = ReflectionHelpers.getField(read, "best");
        assertEquals("gps", MobileLocationFix.source(best));
        read.onLocationChanged(sample("fused", 9));
        assertEquals(0, ready.getCount());
        best = ReflectionHelpers.getField(read, "best");
        assertEquals(9f, best.getAccuracy(), 0f);
        assertEquals("fused", MobileLocationFix.source(best));
    }

    @Test public void staleInvalidAndLateSamplesCannotWin() {
        MobileLocationFix read = new MobileLocationFix(true);
        Location stale = sample("gps", 1);
        stale.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos() - TimeUnit.MINUTES.toNanos(1));
        read.onLocationChanged(stale);
        read.onLocationChanged(sample("network", Float.NaN));
        read.onLocationChanged(sample("gps", 0));
        read.cancel();
        read.onLocationChanged(sample("gps", 5));
        assertTrue(read.cancelled());
        assertNull(ReflectionHelpers.getField(read, "best"));
    }

    @Test public void approximateGrantDoesNotWaitForUnavailableGps() {
        MobileLocationFix read = new MobileLocationFix(false);
        read.onLocationChanged(sample("network", 2000));
        CountDownLatch ready = ReflectionHelpers.getField(read, "ready");
        Location best = ReflectionHelpers.getField(read, "best");
        assertEquals(0, ready.getCount());
        assertEquals("network", MobileLocationFix.source(best));
        assertEquals(2000f, best.getAccuracy(), 0f);
    }
}
