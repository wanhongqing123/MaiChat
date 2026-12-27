package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.nio.ByteBuffer;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.Arrays;
import java.util.ArrayList;
import org.junit.Test;

public class VoiceParityTest {
    @Test public void swipeZonesAndDurationWidth() {
        assertEquals(VoiceHoldView.Action.SEND, VoiceHoldView.resolve(111, 2));
        assertEquals(VoiceHoldView.Action.DRAFT, VoiceHoldView.resolve(112, 2));
        assertEquals(VoiceHoldView.Action.CANCEL, VoiceHoldView.resolve(-112, 2));
        assertTrue(MessageRowView.voiceWidth(15) > MessageRowView.voiceWidth(2));
        assertEquals(MessageRowView.voiceWidth(60), MessageRowView.voiceWidth(600));
    }

    @Test public void minuteBoundaryQuietCutAndLosslessOrder() throws Exception {
        for (int len : new int[] {2, RecordedSpeech.LIMIT, RecordedSpeech.LIMIT + 2, 3 * RecordedSpeech.LIMIT + 32}) {
            byte[] pcm = new byte[len];
            Arrays.fill(pcm, (byte) 0x80);
            int quiet = RecordedSpeech.LIMIT - 32000;
            if (len > RecordedSpeech.LIMIT * 2) Arrays.fill(pcm, quiet - 640, quiet, (byte) 0);
            ByteArrayOutputStream copy = new ByteArrayOutputStream();
            ArrayList<Integer> sizes = new ArrayList<>();
            RecordedSpeech.Chunks chunks = new RecordedSpeech.Chunks(bytes -> {
                copy.write(bytes);
                sizes.add(bytes.length);
                return Integer.toString(sizes.size());
            });
            for (int pos = 0; pos < len; pos += 4096)
                chunks.append(ByteBuffer.wrap(pcm, pos, Math.min(4096, len - pos)));
            String text = chunks.finish();
            assertArrayEquals(pcm, copy.toByteArray());
            assertEquals(len <= RecordedSpeech.LIMIT ? "1" : len < RecordedSpeech.LIMIT * 2 ? "1\n2" : "1\n2\n3\n4", text);
            if (len > RecordedSpeech.LIMIT * 2) assertEquals(quiet, sizes.get(0).intValue());
            for (int size : sizes) assertTrue(size <= RecordedSpeech.LIMIT && (size & 1) == 0);
            if (sizes.size() > 1) assertTrue(sizes.get(sizes.size() - 1) >= 64000);
        }
    }

    @Test public void malformedSamplesAndServiceFailureNeverReturnPartialText() throws Exception {
        try { RecordedSpeech.cut(new byte[3], 3); fail(); } catch (IOException expected) { }
        RecordedSpeech.Chunks chunks = new RecordedSpeech.Chunks(bytes -> {
            if (bytes.length < RecordedSpeech.LIMIT) throw new IOException();
            return "partial";
        });
        chunks.append(ByteBuffer.wrap(new byte[RecordedSpeech.LIMIT + 64000]));
        try { chunks.finish(); fail(); } catch (IOException expected) { }
    }
}
