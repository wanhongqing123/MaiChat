package com.kongshang.maichat;

import android.content.Context;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.util.ArrayList;
import org.junit.Test;
import org.junit.runner.RunWith;
import static org.junit.Assert.*;

// No microphone, credentials or network. Exercise the same AAC decoder and
// workstation remuxer that run after a real gesture, on the device's codecs.
@RunWith(AndroidJUnit4.class)
public class VoiceParityInstrumentedTest {
    private static File silence(Context context, int frames) throws Exception {
        File file = File.createTempFile("voice-test-", ".aac", context.getCacheDir());
        // One ADTS frame of synthetic mono AAC-LC silence, 16 kHz.
        byte[] frame = {(byte)0xff, (byte)0xf1, 0x60, 0x40, 0x01, 0x7f, (byte)0xfc, 1, 24, 32, 7};
        try (FileOutputStream stream = new FileOutputStream(file)) {
            for (int i = 0; i < frames; ++i) stream.write(frame);
        }
        return file;
    }
    @Test public void offlineShortAndLongAac() throws Exception {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        for (int count : new int[]{32, 1000}) {
            File file = silence(context, count);
            try {
                ArrayList<Integer> sizes = new ArrayList<>();
                String result = RecordedSpeech.decode(file, () -> true, pcm -> {
                    sizes.add(pcm.length);
                    assertTrue(pcm.length > 0 && pcm.length <= RecordedSpeech.LIMIT);
                    return String.valueOf(sizes.size());
                });
                assertEquals(count == 32 ? "1" : "1\n2", result);
                int total = 0;
                for (int size : sizes) total += size;
                assertEquals(count * 2048, total);
            } finally { file.delete(); }
        }
    }
    @Test public void tapAgainPausesAndResumesTheSameClip() throws Exception {
        File source = silence(InstrumentationRegistry.getInstrumentation().getTargetContext(), 180);
        VoicePlaybackController playback = new VoicePlaybackController();
        try {
            for (boolean playing : new boolean[] {true, false, true}) {
                java.util.concurrent.CountDownLatch ready = new java.util.concurrent.CountDownLatch(1);
                playback.toggle("row", source.getAbsolutePath(), () -> true, state -> {
                    if (state == playing) ready.countDown();
                }, () -> { });
                assertTrue(ready.await(4, java.util.concurrent.TimeUnit.SECONDS));
                assertEquals(playing, playback.isPlaying("row"));
                assertTrue(playback.isActive("row"));
            }
        } finally { playback.close(); source.delete(); }
    }

    @Test public void workstationM4aContainsOriginalSamples() throws Exception {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        File source = silence(context, 32);
        StudioFiles sent = null;
        MediaExtractor media = new MediaExtractor();
        try {
            sent = StudioFiles.voice(context.getCacheDir(), source, 2);
            assertEquals("studio-voice-2s.m4a", sent.info.name);
            // The duration travels with the original, independently of the empty caption.
            StudioFrame input = StudioFrame.input("pc", "work", "", sent.info);
            StudioFrame copy = StudioFrame.decode(input.outgoing(), StudioFrame.metadata(input.attachment()), true);
            assertEquals("", copy.text);
            assertEquals(2, StudioRecent.seconds(copy));
            assertEquals(sent.original.length(), copy.file.size);
            media.setDataSource(sent.original.getAbsolutePath());
            media.selectTrack(0);
            MediaFormat format = media.getTrackFormat(0);
            assertEquals(16000, format.getInteger(MediaFormat.KEY_SAMPLE_RATE));
            assertEquals(1, format.getInteger(MediaFormat.KEY_CHANNEL_COUNT));
            int frames = 0;
            while (media.getSampleTime() >= 0) {
                frames++;
                if (!media.advance()) break;
            }
            assertEquals(32, frames);
        } finally {
            media.release();
            if (sent != null) sent.remove();
            source.delete();
        }
    }
}
