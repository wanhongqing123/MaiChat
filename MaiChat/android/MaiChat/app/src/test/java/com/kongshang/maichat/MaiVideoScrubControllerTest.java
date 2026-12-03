package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.util.ArrayList;
import java.util.List;
import org.junit.Test;

public final class MaiVideoScrubControllerTest {
    private static final class Fixture implements MaiVideoScrubController.Playback, MaiVideoScrubController.Scheduler {
        long now;
        long[] state = {0, 8_000_000, 1, 1, 100, 0, 0};
        boolean accepted = true;
        final List<Double> seeks = new ArrayList<>();
        final List<Task> tasks = new ArrayList<>();
        final MaiVideoScrubController controller = new MaiVideoScrubController(this, this, () -> now);
        public long[] status() { return state; }
        public boolean seek(double fraction) { seeks.add(fraction); return accepted; }
        public void postDelayed(Runnable runnable, long delay) { tasks.add(new Task(now + delay, runnable)); }
        public void removeCallbacks(Runnable runnable) { tasks.removeIf(task -> task.runnable == runnable); }
        void advance(long millis) {
            long until = now + millis;
            for (int guard = 0; guard < 100; ++guard) {
                Task next = tasks.stream().filter(task -> task.at <= until)
                    .min(java.util.Comparator.comparingLong(task -> task.at)).orElse(null);
                if (next == null) { now = until; return; }
                tasks.remove(next); now = next.at; next.runnable.run();
            }
            fail("bounded scheduling must not spin");
        }
    }
    private static final class Task {
        final long at; final Runnable runnable;
        Task(long at, Runnable runnable) { this.at = at; this.runnable = runnable; }
    }

    @Test public void previewOccursBeforeReleaseAndCoalescesRapidReverse() {
        Fixture f = new Fixture(); f.controller.begin(); f.controller.moveTo(.25);
        assertEquals(java.util.Arrays.asList(.25), f.seeks);
        f.advance(40); f.controller.moveTo(.9); f.controller.moveTo(.1);
        assertEquals(1, f.seeks.size()); assertEquals(1, f.tasks.size());
        assertEquals(800_000, f.controller.displayPositionUs(f.state));
        f.advance(110); assertEquals(java.util.Arrays.asList(.25, .1), f.seeks);
        assertTrue(f.controller.isDragging()); assertEquals(1, f.state[3]);
    }

    @Test public void busyNativeSeekRetainsOnlyLatestUntilItSettles() {
        Fixture f = new Fixture(); f.state[5] = 1;
        f.controller.begin(); f.controller.moveTo(.8); f.controller.moveTo(.2);
        f.advance(450); assertTrue(f.seeks.isEmpty()); assertEquals(1, f.tasks.size());
        f.state[5] = 0; f.advance(150);
        assertEquals(java.util.Arrays.asList(.2), f.seeks);
    }

    @Test public void releaseOverridesPendingPreviewWithExactFinalTargetOnce() {
        Fixture f = new Fixture(); f.controller.begin(); f.controller.moveTo(.2);
        f.state[5] = 1; f.controller.moveTo(.7);
        assertTrue(f.controller.finish(.9));
        assertEquals(java.util.Arrays.asList(.2, .9), f.seeks);
        f.advance(1000); assertEquals(2, f.seeks.size()); assertFalse(f.controller.isDragging());
    }

    @Test public void canceledOldRunnableCannotAffectReplacementPlayback() {
        Fixture f = new Fixture(); f.controller.begin(); f.controller.moveTo(.2);
        f.controller.moveTo(.8); Runnable stale = f.tasks.get(0).runnable;
        f.controller.cancel(); f.controller.begin(); f.controller.moveTo(.4);
        stale.run(); f.advance(1000);
        assertEquals(java.util.Arrays.asList(.2, .4), f.seeks);
    }

    @Test public void cancelDoesNotCommitLastFingerTarget() {
        Fixture f = new Fixture(); f.controller.begin(); f.controller.moveTo(.2);
        f.controller.moveTo(.8); f.controller.cancel(); f.advance(1000);
        assertEquals(java.util.Arrays.asList(.2), f.seeks); assertFalse(f.controller.isDragging());
    }

    @Test public void unknownDurationWaitsAndReleaseFailureDoesNotLoop() {
        Fixture f = new Fixture(); f.state[1] = 0;
        f.controller.begin(); f.controller.moveTo(.6); f.advance(300); assertTrue(f.seeks.isEmpty());
        f.state[1] = 8_000_000; f.advance(150); assertEquals(java.util.Arrays.asList(.6), f.seeks);
        f.accepted = false; assertFalse(f.controller.finish(.8)); f.advance(1000);
        assertEquals(2, f.seeks.size()); assertTrue(f.tasks.isEmpty());
    }

    @Test public void pendingTargetBeatsOldClockButActualPositionIsUsedAfterSettle() {
        Fixture f = new Fixture(); f.state[5] = 1; f.state[6] = 6_000_000;
        assertEquals(6_000_000, f.controller.displayPositionUs(f.state));
        f.state[5] = 0; f.state[0] = 5_990_000;
        assertEquals(5_990_000, f.controller.displayPositionUs(f.state));
        assertEquals(20, f.controller.displayPositionUs(new long[]{20, 100, 1, 0, 100}));
    }
}
