#include "voice/DesktopVoiceAudio.h"

#include <QScopeGuard>
#include <QtEndian>
#include <algorithm>

#ifdef MAICHAT_FFMPEG_IMAGE_DECODE
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}
#endif

QByteArray DesktopVoiceAudio::encode(const QByteArray& pcm, const std::atomic_bool& cancelled) {
#ifdef MAICHAT_FFMPEG_IMAGE_DECODE
    if (cancelled || pcm.size() % 2 || pcm.size() < minimumBytes || pcm.size() > maxSeconds * bytesPerSecond)
        return {};
    // The bundled AAC encoder accepts planar floats. Mono has one plane,
    // so no resampling or temporary uncompressed file is needed here.
    auto* encoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!encoder) return {};
    auto* codec = avcodec_alloc_context3(encoder);
    AVFormatContext* mux = nullptr;
    auto* frame = av_frame_alloc();
    auto* packet = av_packet_alloc();
    uint8_t* bytes = nullptr;
    const auto release = qScopeGuard([&] {
        if (mux && mux->pb) avio_close_dyn_buf(mux->pb, &bytes);
        av_free(bytes);
        avformat_free_context(mux);
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
    });
    if (!codec || !frame || !packet ||
        avformat_alloc_output_context2(&mux, nullptr, "ipod", "voice.m4a") < 0 || !mux)
        return {};
    codec->sample_rate = rate;
    codec->sample_fmt = AV_SAMPLE_FMT_FLTP;
    codec->time_base = {1, rate};
    codec->bit_rate = 32000;
    codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    av_channel_layout_default(&codec->ch_layout, 1);
    if (avcodec_open2(codec, encoder, nullptr) < 0 || codec->frame_size <= 0) return {};
    auto* stream = avformat_new_stream(mux, nullptr);
    if (!stream || avcodec_parameters_from_context(stream->codecpar, codec) < 0) return {};
    stream->time_base = codec->time_base;
    if (avio_open_dyn_buf(&mux->pb) < 0 || avformat_write_header(mux, nullptr) < 0) return {};
    frame->format = codec->sample_fmt;
    frame->sample_rate = rate;
    frame->nb_samples = codec->frame_size;
    if (av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout) < 0 || av_frame_get_buffer(frame, 0) < 0)
        return {};
    const auto drain = [&](AVFrame* input) {
        if (avcodec_send_frame(codec, input) < 0) return false;
        while (!cancelled) {
            const int status = avcodec_receive_packet(codec, packet);
            if (status == AVERROR(EAGAIN)) return input != nullptr;
            if (status == AVERROR_EOF) return input == nullptr;
            if (status < 0) return false;
            av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
            packet->stream_index = stream->index;
            if (av_interleaved_write_frame(mux, packet) < 0) return false;
        }
        return false;
    };
    const int samples = int(pcm.size() / 2);
    for (int start = 0; start < samples; start += codec->frame_size) {
        if (cancelled || av_frame_make_writable(frame) < 0) return {};
        frame->pts = start;
        frame->nb_samples = std::min(codec->frame_size, samples - start);
        auto* out = reinterpret_cast<float*>(frame->data[0]);
        for (int i = 0; i < frame->nb_samples; ++i)
            out[i] = qFromLittleEndian<qint16>(pcm.constData() + 2 * (start + i)) / 32768.0f;
        if (!drain(frame)) return {};
    }
    if (!drain(nullptr) || av_write_trailer(mux) < 0 || mux->pb->error < 0) return {};
    const int size = avio_close_dyn_buf(mux->pb, &bytes);
    mux->pb = nullptr;
    if (!cancelled && size > 0 && size <= 28 * 1024 * 1024)
        return QByteArray(reinterpret_cast<const char*>(bytes), size);
#else
    Q_UNUSED(pcm);
    Q_UNUSED(cancelled);
#endif
    return {};
}
