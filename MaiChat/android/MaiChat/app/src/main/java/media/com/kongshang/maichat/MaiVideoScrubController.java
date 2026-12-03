// Main-thread seek gesture orchestration; decoding/playback state stay in the ordinary ffplay core.
package com.kongshang.maichat;

import java.util.function.LongSupplier;

final class MaiVideoScrubController {
    interface Playback {
        long[] status();
        boolean seek(double fraction);
    }
    interface Scheduler {
        void postDelayed(Runnable runnable, long delayMillis);
        void removeCallbacks(Runnable runnable);
    }
    private static final long PREVIEW_INTERVAL_MS = 150;
    private final Playback playback;
    private final Scheduler scheduler;
    private final LongSupplier clock;
    private boolean dragging, pending, hasTarget;
    private double target;
    private long generation, lastDispatch = -1;
    private Runnable scheduled;

    MaiVideoScrubController(Playback playback, Scheduler scheduler, LongSupplier clock) {
        this.playback = playback; this.scheduler = scheduler; this.clock = clock;
    }

    void begin() { cancel(); dragging = true; }
    boolean isDragging() { return dragging; }

    void moveTo(double fraction) {
        if (!dragging || !Double.isFinite(fraction)) return;
        target = Math.max(0, Math.min(1, fraction)); hasTarget = true; pending = true;
        if (scheduled == null) preview();
    }

    private void preview() {
        if (!dragging || !pending) return;
        long[] status = playback.status();
        if (status == null || status.length < 2 || status[1] <= 0 || isSeeking(status)) {
            schedule(PREVIEW_INTERVAL_MS); return;
        }
        long delay = lastDispatch < 0 ? 0 : PREVIEW_INTERVAL_MS - (clock.getAsLong() - lastDispatch);
        if (delay > 0) { schedule(delay); return; }
        lastDispatch = clock.getAsLong();
        pending = !playback.seek(target);
        if (pending) schedule(PREVIEW_INTERVAL_MS);
    }

    private void schedule(long delay) {
        if (scheduled != null) return;
        final long expectedGeneration = generation;
        scheduled = new Runnable() {
            @Override public void run() {
                if (expectedGeneration != generation || scheduled != this) return;
                scheduled = null; preview();
            }
        };
        scheduler.postDelayed(scheduled, delay);
    }

    boolean finish(double fraction) {
        cancel();
        if (!Double.isFinite(fraction)) return false;
        long[] status = playback.status();
        return status != null && status.length >= 2 && status[1] > 0
            && playback.seek(Math.max(0, Math.min(1, fraction)));
    }

    // Invalidate before stop, clip/handle replacement or cancel; even an already-dequeued
    // old callback cannot submit its target through the singleton native player later.
    void cancel() {
        ++generation;
        if (scheduled != null) scheduler.removeCallbacks(scheduled);
        scheduled = null; dragging = pending = hasTarget = false; lastDispatch = -1;
    }

    static boolean isSeeking(long[] status) { return status != null && status.length >= 7 && status[5] != 0; }
    long displayPositionUs(long[] status) {
        if (status == null || status.length < 2 || status[1] <= 0) return 0;
        long position = dragging && hasTarget ? Math.round(target * status[1])
            : isSeeking(status) ? status[6] : status[0];
        return Math.max(0, Math.min(status[1], position));
    }
}
