// 文件作用：Android 媒体播放、预览和编辑；VoicePlaybackController 负责流程编排、异步回调和状态转换，本文件给出其实现。
// 主要入口：finish、release。
package com.kongshang.maichat;

import android.media.MediaPlayer;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import java.util.concurrent.atomic.AtomicLong;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;

/** Media data-source setup, decoding and teardown never execute on the UI thread. */
final class VoicePlaybackController {
    private final HandlerThread thread = new HandlerThread("MaiChat-playback");
    private final Handler worker;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final AtomicLong generation = new AtomicLong();
    private final AtomicLong intentRevision = new AtomicLong();
    private long processedIntent;
    private volatile boolean closed;
    private MediaPlayer player;
    private volatile String owner = "";
    private volatile String requestedOwner = "";
    private String path = "";
    private volatile boolean prepared, desiredPlaying;
    private Consumer<Boolean> playingChanged;
    VoicePlaybackController() { thread.start(); worker = new Handler(thread.getLooper()); }
    void play(String path, Runnable completed) {
        long intent = intentRevision.incrementAndGet(); requestedOwner = "";
        long request = generation.incrementAndGet();
        worker.post(() -> {
            if (closed || request != generation.get() || intent != intentRevision.get()) return;
            processedIntent = intent;
            release();
            try {
                MediaPlayer next = new MediaPlayer(); player = next;
                next.setDataSource(path);
                next.setOnPreparedListener(value -> { if (!closed && request == generation.get()) value.start(); });
                next.setOnCompletionListener(value -> finish(request, completed));
                next.setOnErrorListener((value, what, extra) -> { finish(request, completed); return true; });
                next.prepareAsync();
            } catch (Exception error) { finish(request, completed); }
        });
    }
    // The same ordinary playback core supports inline media from either model.
    // Setup, pause/resume and disposal remain on its existing worker; a stale
    // source owner cannot pause or stop a replacement row's playback.
    void toggle(String owner, String path, BooleanSupplier current, Consumer<Boolean> changed, Runnable completed) {
        toggle(owner, path, current, changed, completed, error -> { });
    }
    void toggle(String owner, String path, BooleanSupplier current, Consumer<Boolean> changed, Runnable completed, Consumer<String> failed) {
        long intent = intentRevision.incrementAndGet();
        requestedOwner = owner;
        worker.post(() -> {
            if (closed || !requestedOwner.equals(owner) || !current.getAsBoolean()) return;
            if (player != null && this.owner.equals(owner) && this.path.equals(path)) {
                // The row can be rebound while paused. Keep the prepared player
                // and seek position but notify the current tap's observer.
                processedIntent = intent;
                playingChanged = changed;
                desiredPlaying = !desiredPlaying;
                if (prepared) {
                    try { if (desiredPlaying) player.start(); else player.pause(); }
                    catch (IllegalStateException failure) { failed(generation.get(), completed, failed); return; }
                }
                notifyPlaying(generation.get(), desiredPlaying); return;
            }
            long request = generation.incrementAndGet(); release();
            processedIntent = intent;
            this.owner = owner; this.path = path; playingChanged = changed; desiredPlaying = true;
            try {
                MediaPlayer next = new MediaPlayer(); player = next;
                next.setDataSource(path);
                next.setOnPreparedListener(value -> {
                    if (closed || request != generation.get()) return;
                    if (!requestedOwner.equals(owner) || !current.getAsBoolean()) { release(); return; }
                    prepared = true; if (desiredPlaying) value.start(); notifyPlaying(request, desiredPlaying);
                });
                next.setOnCompletionListener(value -> finish(request, completed));
                next.setOnErrorListener((value, what, extra) -> { failed(request, completed, failed); return true; });
                next.prepareAsync();
            } catch (Exception failure) { failed(request, completed, failed); }
        });
    }
    void stopOwner(String expectedOwner) {
        long intent;
        if (requestedOwner.equals(expectedOwner)) { intent = intentRevision.incrementAndGet(); requestedOwner = ""; }
        else intent = intentRevision.get();
        worker.post(() -> {
            if (!owner.equals(expectedOwner)) return;
            processedIntent = intent;
            long request = generation.incrementAndGet(); notifyPlaying(request, false); release();
        });
    }
    boolean isPlaying(String expectedOwner) { return !closed && owner.equals(expectedOwner) && prepared && desiredPlaying; }
    boolean isActive(String expectedOwner) { return !closed && requestedOwner.equals(expectedOwner); }
    private void notifyPlaying(long request, boolean playing) {
        Consumer<Boolean> listener = playingChanged;
        if (listener != null) main.post(() -> { if (!closed && request == generation.get()) listener.accept(playing); });
    }
    private void finish(long request, Runnable completed) {
        if (request != generation.get()) return;
        notifyPlaying(request, false);
        release(); main.post(() -> { if (!closed && request == generation.get()) completed.run(); });
    }
    private void failed(long request, Runnable completed, Consumer<String> failed) {
        if (request != generation.get()) return;
        finish(request, completed);
        main.post(() -> { if (!closed && request == generation.get()) failed.accept("音频无法播放"); });
    }
    void stop() {
        generation.incrementAndGet(); long intent = intentRevision.incrementAndGet(); requestedOwner = "";
        worker.post(() -> { processedIntent = intent; release(); });
    }
    private void release() {
        if (player != null) {
            try { player.stop(); } catch (IllegalStateException ignored) { }
            player.release(); player = null;
        }
        // A completion/teardown must not erase a newer queued play intent for
        // this same source; rapid stop/play remains ordered on the one worker.
        if (requestedOwner.equals(owner) && processedIntent == intentRevision.get()) requestedOwner = "";
        owner = ""; path = ""; prepared = false; desiredPlaying = false; playingChanged = null;
    }
    void close() {
        closed = true;
        requestedOwner = ""; intentRevision.incrementAndGet();
        generation.incrementAndGet();
        worker.post(() -> {
            release();
            thread.quitSafely();
        });
    }
}
