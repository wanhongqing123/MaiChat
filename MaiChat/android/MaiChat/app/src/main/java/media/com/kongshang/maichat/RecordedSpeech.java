package com.kongshang.maichat;

import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import java.io.File;
import java.io.IOException;
import java.net.URLEncoder;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.function.BooleanSupplier;
import org.json.JSONObject;

// Only the explicit right-swipe action reaches this decoder. The normal voice
// send keeps the original AAC. Keep at most a minute plus two seconds of PCM.
final class RecordedSpeech {
    static final int LIMIT = 60 * 32000;
    static final String ENDPOINT = "https://nls-gateway-cn-shanghai.aliyuncs.com/stream/v1/asr?appkey=";
    interface Post { String send(byte[] pcm) throws Exception; }

    // Search backwards in 20 ms frames and retain at least two seconds for
    // the final request. A tie picks the latest cut, as on iOS.
    static int cut(byte[] pcm, int length) throws IOException {
        if (length <= 0 || length > pcm.length || (length & 1) != 0) throw new IOException("录音数据不完整");
        if (length <= LIMIT) return length;
        int end = Math.min(LIMIT, length - 64000), best = end, minimum = Integer.MAX_VALUE;
        for (int at = end; at >= end - 64000; at -= 640) {
            int energy = 0;
            for (int i = at - 640; i < at; i += 2)
                energy += Math.abs((pcm[i] & 255) | (pcm[i + 1] << 8));
            if (energy < minimum) { minimum = energy; best = at; }
            if (minimum == 0) break;
        }
        return best;
    }

    static final class Chunks {
        private final Post post;
        private final byte[] buffer = new byte[LIMIT + 64000];
        private final StringBuilder text = new StringBuilder();
        private int size;
        Chunks(Post post) { this.post = post; }
        void append(ByteBuffer pcm) throws Exception {
            while (pcm.hasRemaining()) {
                int count = Math.min(buffer.length - size, pcm.remaining());
                pcm.get(buffer, size, count);
                size += count;
                if (size == buffer.length) flush();
            }
        }
        private void flush() throws Exception {
            int count = cut(buffer, size);
            String part = post.send(Arrays.copyOf(buffer, count)).trim();
            if (!part.isEmpty()) {
                if (text.length() > 0) text.append('\n');
                text.append(part);
            }
            System.arraycopy(buffer, count, buffer, 0, size - count);
            size -= count;
        }
        String finish() throws Exception {
            if (size == 0) throw new IOException("录音为空");
            while (size > 0) flush();
            return text.toString();
        }
    }

    static String result(int status, byte[] data) throws Exception {
        if (status != 200 || data == null) throw new IOException("语音识别服务不可用");
        JSONObject json = new JSONObject(new String(data, StandardCharsets.UTF_8));
        if (json.optInt("status") != 20000000 || !(json.opt("result") instanceof String))
            throw new IOException("语音识别失败");
        return json.getString("result");
    }

    static String recognize(File file, VoiceRecordingController.AliyunCredentialProvider credentials,
                            BooleanSupplier current) throws Exception {
        return decode(file, current, pcm -> {
            if (!current.getAsBoolean()) throw new IOException("录音已取消");
            AliyunAsrCredential auth = credentials.issue();
            if (auth.expiresAt <= System.currentTimeMillis() / 1000L + 30) throw new IOException("凭据已到期");
            String url = ENDPOINT + URLEncoder.encode(auth.appKey, "UTF-8")
                + "&format=pcm&sample_rate=16000&enable_punctuation_prediction=true&enable_inverse_text_normalization=true";
            MaiChatBinaryHttpTransport.Result response = MaiChatBinaryHttpTransport.perform(
                url, "POST", pcm, auth.token, "application/octet-stream", current);
            return result(response.status, response.body);
        });
    }

    // Instrumented tests exercise the real Android AAC decoder offline.
    static String decode(File file, BooleanSupplier current, Post post) throws Exception {
        Chunks chunks = new Chunks(post);
        MediaExtractor extractor = new MediaExtractor();
        MediaCodec decoder = null;
        try {
            extractor.setDataSource(file.getAbsolutePath());
            extractor.selectTrack(0);
            MediaFormat format = extractor.getTrackFormat(0);
            checkFormat(format);
            decoder = MediaCodec.createDecoderByType(format.getString(MediaFormat.KEY_MIME));
            decoder.configure(format, null, null, 0);
            decoder.start();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            boolean inputDone = false;
            int stalled = 0;
            while (current.getAsBoolean()) {
                if (!inputDone) {
                    int slot = decoder.dequeueInputBuffer(10000);
                    if (slot >= 0) {
                        ByteBuffer input = decoder.getInputBuffer(slot);
                        int count = extractor.readSampleData(input, 0);
                        inputDone = count < 0;
                        decoder.queueInputBuffer(slot, 0, Math.max(count, 0), inputDone ? 0 : extractor.getSampleTime(),
                            inputDone ? MediaCodec.BUFFER_FLAG_END_OF_STREAM : 0);
                        if (!inputDone) extractor.advance();
                        stalled = 0;
                    }
                }
                int index = decoder.dequeueOutputBuffer(info, 10000);
                if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) checkFormat(decoder.getOutputFormat());
                if (index < 0) {
                    if (++stalled > 500) throw new IOException("录音解码超时");
                    continue;
                }
                stalled = 0;
                try {
                    if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        ByteBuffer output = decoder.getOutputBuffer(index);
                        output.limit(info.offset + info.size);
                        output.position(info.offset);
                        chunks.append(output);
                    }
                } finally { decoder.releaseOutputBuffer(index, false); }
                if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) return chunks.finish();
            }
            throw new IOException("录音已取消");
        } finally {
            if (decoder != null) decoder.release();
            extractor.release();
        }
    }

    private static void checkFormat(MediaFormat format) throws IOException {
        if (format.getInteger(MediaFormat.KEY_SAMPLE_RATE) != 16000 || format.getInteger(MediaFormat.KEY_CHANNEL_COUNT) != 1
                || format.containsKey(MediaFormat.KEY_PCM_ENCODING)
                && format.getInteger(MediaFormat.KEY_PCM_ENCODING) != android.media.AudioFormat.ENCODING_PCM_16BIT)
            throw new IOException("录音格式不符合要求");
    }
}
