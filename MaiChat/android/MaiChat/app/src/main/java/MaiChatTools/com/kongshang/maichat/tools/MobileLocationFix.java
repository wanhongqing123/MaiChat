package com.kongshang.maichat.tools;

import android.annotation.SuppressLint;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Build;
import android.os.Looper;
import android.os.SystemClock;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

// One foreground read. A fast network estimate must not preempt a better
// satellite or fused fix. No last-known positions or persistent tracking.
final class MobileLocationFix implements LocationListener {
    private static final long WINDOW_MS = 10_000;
    private static final float TARGET_METERS = 10f;
    private final boolean precise;
    private final CountDownLatch ready = new CountDownLatch(1);
    private volatile boolean cancelled;
    private boolean started;
    private Location best;

    MobileLocationFix(boolean precise) { this.precise = precise; }

    boolean started() { return started; }
    boolean cancelled() { return cancelled; }
    void cancel() { cancelled = true; ready.countDown(); }

    static String source(Location fix) {
        String name = fix.getProvider();
        if (LocationManager.GPS_PROVIDER.equals(name)) return "gps";
        if (LocationManager.NETWORK_PROVIDER.equals(name)) return "network";
        return "fused".equals(name) ? "fused" : "unknown";
    }

    @SuppressLint("MissingPermission") // Caller checks foreground grants before and after the read.
    private boolean listen(LocationManager manager, String provider) {
        if (cancelled) return false;
        try {
            if (!manager.isProviderEnabled(provider)) return false;
            if (Build.VERSION.SDK_INT >= 31) {
                android.location.LocationRequest request = new android.location.LocationRequest.Builder(1000)
                    .setQuality(precise ? android.location.LocationRequest.QUALITY_HIGH_ACCURACY
                                        : android.location.LocationRequest.QUALITY_BALANCED_POWER_ACCURACY)
                    .setDurationMillis(WINDOW_MS).build();
                android.os.Handler main = new android.os.Handler(Looper.getMainLooper());
                manager.requestLocationUpdates(provider, request, main::post, this);
            } else {
                manager.requestLocationUpdates(provider, 1000L, 0f, this, Looper.getMainLooper());
            }
            return true;
        } catch (IllegalArgumentException | SecurityException unavailable) {
            return false;
        }
    }

    Location read(LocationManager manager) throws InterruptedException {
        long deadline = SystemClock.elapsedRealtime() + WINDOW_MS;
        try {
            if (precise) started = listen(manager, LocationManager.GPS_PROVIDER);
            if (Build.VERSION.SDK_INT >= 31) started |= listen(manager, LocationManager.FUSED_PROVIDER);
            started |= listen(manager, LocationManager.NETWORK_PROVIDER);
            if (started) ready.await(Math.max(0, deadline - SystemClock.elapsedRealtime()), TimeUnit.MILLISECONDS);
            synchronized (this) { return cancelled ? null : best; }
        } finally {
            if (started) manager.removeUpdates(this);
        }
    }

    @Override public synchronized void onLocationChanged(Location fix) {
        if (cancelled || fix == null || !fix.hasAccuracy() || !Float.isFinite(fix.getAccuracy())
                || fix.getAccuracy() <= 0 || !Double.isFinite(fix.getLatitude()) || !Double.isFinite(fix.getLongitude())
                || Math.abs(fix.getLatitude()) > 90 || Math.abs(fix.getLongitude()) > 180) return;
        long age = SystemClock.elapsedRealtimeNanos() - fix.getElapsedRealtimeNanos();
        if (age < 0 || age > TimeUnit.MILLISECONDS.toNanos(WINDOW_MS)) return;
        if (best == null || fix.getAccuracy() < best.getAccuracy()
                || (fix.getAccuracy() == best.getAccuracy() && fix.getElapsedRealtimeNanos() > best.getElapsedRealtimeNanos()))
            best = new Location(fix);
        if (!precise || best.getAccuracy() <= TARGET_METERS) ready.countDown();
    }

    // Required on pre-Android 11 devices.
    @Override public void onStatusChanged(String provider, int status, android.os.Bundle extras) {}
    @Override public void onProviderEnabled(String provider) {}
    @Override public void onProviderDisabled(String provider) {}
}
