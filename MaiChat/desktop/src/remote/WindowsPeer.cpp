// Native, video-only peer. All PC mutations and observer teardown are serialized
// by signaling. Callbacks must only queue work; they must never re-enter this DLL.
#define MAICHAT_PEER_BUILD
#include "WindowsPeer.h"
#include "api/audio/create_audio_device_module.h"
#include "api/environment/environment_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/create_peerconnection_factory.h"
#include "api/make_ref_counted.h"
#include "api/video_codecs/builtin_video_encoder_factory.h"
#include "api/video_codecs/builtin_video_decoder_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video/video_broadcaster.h"
#include "pc/video_track_source.h"
#include "rtc_base/ssl_adapter.h"
#include "rtc_base/time_utils.h"
#include "libyuv.h"

using namespace webrtc;
using PC = PeerConnectionInterface;
using DC = DataChannelInterface;

namespace {
class Screen : public VideoTrackSource {
public:
    Screen() : VideoTrackSource(false) { SetState(kLive); }
    bool is_screencast() const override { return true; }
    VideoSourceInterface<VideoFrame>* source() override { return &frames; }
    VideoBroadcaster frames;
};

// Validate the parsed candidates, not a substring in the candidate extensions.
// Reject other media/directions even if the peer also provides usable video.
bool valid(const SessionDescriptionInterface* desc, bool offer) {
    if (!desc || desc->number_of_mediasections() != 2) return false;
    const auto sdp = desc->ToString();
    if (sdp.size() > 32768 || !sdp.starts_with("v=0")) return false;
    auto video = sdp.find("\nm=video ");
    auto data = sdp.find("\nm=application ");
    auto direction = sdp.find(offer ? "\na=recvonly\r" : "\na=sendonly\r");
    if (video == sdp.npos || data == sdp.npos || direction == sdp.npos ||
        direction < video || (data > video && direction > data)) return false;
    int count = 0;
    for (int i = 0; i < 2; ++i) {
        const auto* set = desc->candidates(i);
        if (!set) continue;
        for (const auto& item : set->candidates()) {
            if (!item->candidate().is_relay()) return false;
            ++count;
        }
    }
    return count != 0;
}

class Result : public SetLocalDescriptionObserverInterface,
               public SetRemoteDescriptionObserverInterface {
public:
    explicit Result(std::function<void(bool)> cb) : callback(std::move(cb)) {}
    void OnSetLocalDescriptionComplete(RTCError e) override { callback(e.ok()); }
    void OnSetRemoteDescriptionComplete(RTCError e) override { callback(e.ok()); }
    std::function<void(bool)> callback;
};
} // namespace

struct McPeer : PeerConnectionObserver, VideoSinkInterface<VideoFrame> {
    struct Channel : DataChannelObserver {
        McPeer* owner = nullptr;
        scoped_refptr<DC> dc;
        void OnStateChange() override {
            if (dc->state() == DC::kClosing || dc->state() == DC::kClosed) owner->fail();
            else owner->checkReady();
        }
        void OnMessage(const DataBuffer& b) override {
            if (!owner->host || !owner->ready || !b.binary || b.data.empty() ||
                b.data.size() > 65536) return owner->fail();
            owner->emit(dc->id(), b.data.data(), int(b.data.size()));
        }
    };
    bool host, published = false, received = false, grace = false, connected = false, ready = false;
    std::atomic<bool> closed{false};
    McNotify callback;
    void* context;
    std::unique_ptr<Thread> signaling = Thread::Create();
    scoped_refptr<PeerConnectionFactoryInterface> factory;
    scoped_refptr<PC> pc;
    scoped_refptr<Screen> screen;
    scoped_refptr<VideoTrackInterface> remote;
    Channel motion, input;

    McPeer(bool sharing, McNotify cb, void* ctx) : host(sharing), callback(cb), context(ctx) {}
    void emit(int type, const void* data = nullptr, int a = 0, int b = 0) {
        if (!closed) callback(context, type, data, a, b);
    }
    void fail() {
        if (!closed.exchange(true)) callback(context, Failed, nullptr, 0, 0);
    }
    bool init(const McTurn* turns, int count) {
        PC::RTCConfiguration cfg;
        cfg.type = PC::kRelay;
        cfg.bundle_policy = PC::kBundlePolicyMaxBundle;
        cfg.sdp_semantics = SdpSemantics::kUnifiedPlan;
        for (int i = 0; i < count; ++i) {
            PC::IceServer ice;
            ice.username = turns[i].username;
            ice.password = turns[i].password;
            ice.urls.emplace_back(turns[i].url);
            if (ice.username.empty() || ice.password.empty() ||
                !(ice.urls[0].starts_with("turn:") || ice.urls[0].starts_with("turns:"))) return false;
            cfg.servers.push_back(std::move(ice));
        }
        // The voice engine requires factories even with no audio transceiver.
        auto dummy = CreateAudioDeviceModule(CreateEnvironment(), AudioDeviceModule::kDummyAudio);
        if (!dummy) return false;
        factory = CreatePeerConnectionFactory(nullptr, signaling.get(), dummy,
            CreateBuiltinAudioEncoderFactory(), CreateBuiltinAudioDecoderFactory(),
            CreateBuiltinVideoEncoderFactory(), CreateBuiltinVideoDecoderFactory(), nullptr, nullptr);
        if (!factory) return false;
        auto result = factory->CreatePeerConnectionOrError(cfg, PeerConnectionDependencies(this));
        if (!result.ok()) return false;
        pc = result.MoveValue();
        pc->SetAudioPlayout(false);
        pc->SetAudioRecording(false);
        for (int id : {Motion, Input}) {
            DataChannelInit options;
            options.negotiated = true;
            options.id = id;
            options.ordered = id == Input;
            if (!options.ordered) options.maxRetransmits = 0;
            auto ch = pc->CreateDataChannelOrError(id == Motion ? "motion" : "input", &options);
            if (!ch.ok()) return false;
            auto& c = id == Motion ? motion : input;
            c.owner = this;
            c.dc = ch.MoveValue();
            c.dc->RegisterObserver(&c);
        }
        if (!host) {
            RtpTransceiverInit init;
            init.direction = RtpTransceiverDirection::kRecvOnly;
            if (!pc->AddTransceiver(MediaType::VIDEO, init).ok()) return false;
            describe();
        }
        signaling->PostDelayedTask([this] { if (!ready) fail(); }, TimeDelta::Seconds(30));
        return true;
    }
    void describe() {
        pc->SetLocalDescription(make_ref_counted<Result>([this](bool ok) {
            if (!ok) fail();
        }));
        signaling->PostDelayedTask([this] { if (!published) publish(); }, TimeDelta::Seconds(5));
    }
    void accept(const char* sdp) {
        if (closed || received || (!host && !published)) return fail();
        received = true;
        auto desc = CreateSessionDescription(host ? SdpType::kOffer : SdpType::kAnswer, sdp, nullptr);
        if (!valid(desc.get(), host)) return fail();
        pc->SetRemoteDescription(std::move(desc), make_ref_counted<Result>([this](bool ok) {
            if (!ok || closed) return fail();
            if (!host) return;
            // Use the offered m-line; a second transceiver would answer inactive.
            auto list = pc->GetTransceivers();
            if (list.size() != 1) return fail();
            screen = make_ref_counted<Screen>();
            auto track = factory->CreateVideoTrack(screen, "desktop");
            if (!track || !list[0]->sender()->SetTrack(track.get()) ||
                !list[0]->SetDirectionWithError(RtpTransceiverDirection::kSendOnly).ok()) return fail();
            describe();
        }));
    }
    void publish() {
        if (closed || published) return;
        auto* desc = pc->local_description();
        if (!valid(desc, !host)) return fail();
        published = true;
        auto sdp = desc->ToString();
        emit(Description, sdp.data(), int(sdp.size()));
    }
    void checkReady() {
        if (connected && !ready && motion.dc && input.dc &&
            motion.dc->state() == DC::kOpen && input.dc->state() == DC::kOpen) {
            ready = true;
            emit(Ready);
        }
    }
    void OnSignalingChange(PC::SignalingState) override {}
    void OnDataChannel(scoped_refptr<DC>) override { fail(); }
    void OnConnectionChange(PC::PeerConnectionState state) override {
        using State = PC::PeerConnectionState;
        if (state == State::kFailed || state == State::kDisconnected || state == State::kClosed)
            return fail();
        connected = state == State::kConnected;
        checkReady();
    }
    void OnIceGatheringChange(PC::IceGatheringState state) override {
        if (state == PC::kIceGatheringComplete) publish();
    }
    void OnIceCandidate(const IceCandidate* candidate) override {
        if (!candidate->candidate().is_relay()) return fail();
        if (!grace) {
            grace = true;
            signaling->PostDelayedTask([this] { publish(); }, TimeDelta::Millis(800));
        }
    }
    void OnTrack(scoped_refptr<RtpTransceiverInterface> t) override {
        auto track = t->receiver()->track();
        if (host || remote || !track || track->kind() != "video") return fail();
        remote = static_cast<VideoTrackInterface*>(track.get());
        remote->AddOrUpdateSink(this, VideoSinkWants{});
    }
    void OnFrame(const VideoFrame& frame) override {
        if (closed || frame.width() > 4096 || frame.height() > 4096) return;
        auto i = frame.video_frame_buffer()->ToI420();
        if (!i) return fail();
        std::vector<uint8_t> pixels(i->width() * i->height() * 4);
        if (libyuv::I420ToARGB(i->DataY(), i->StrideY(), i->DataU(), i->StrideU(),
                i->DataV(), i->StrideV(), pixels.data(), i->width()*4, i->width(), i->height()))
            return fail();
        emit(Video, pixels.data(), i->width(), i->height());
    }
    void shutdown() {
        closed = true;
        if (remote) remote->RemoveSink(this);
        remote = nullptr;
        for (auto* c : {&motion, &input}) {
            if (c->dc) c->dc->UnregisterObserver();
            c->dc = nullptr;
        }
        if (pc) pc->Close();
        pc = nullptr;
        screen = nullptr;
        factory = nullptr;
    }
};

McPeer* mcStart(int host, const McTurn* servers, int count, McNotify cb, void* ctx) {
    static const bool initialized = [] {
        return InitializeSSL();
    }();
    if (!initialized || !servers || count < 1 || !cb) return nullptr;
    auto peer = std::make_unique<McPeer>(host != 0, cb, ctx);
    if (!peer->signaling->Start()) return nullptr;
    if (!peer->signaling->BlockingCall([&] { return peer->init(servers, count); })) {
        mcStop(peer.release());
        return nullptr;
    }
    return peer.release();
}

void mcStop(McPeer* peer) {
    if (!peer) return;
    peer->signaling->BlockingCall([&] { peer->shutdown(); });
    peer->signaling->Stop();
    delete peer;
}

void mcDescription(McPeer* p, const char* sdp) {
    p->signaling->BlockingCall([&] { p->accept(sdp); });
}

void mcFrame(McPeer* p, const unsigned char* bgra, int w, int h) {
    p->signaling->BlockingCall([&] {
        if (!p->screen || !p->ready || p->closed) return;
        auto i = I420Buffer::Create(w, h);
        if (libyuv::ARGBToI420(bgra, w*4, i->MutableDataY(), i->StrideY(), i->MutableDataU(),
                i->StrideU(), i->MutableDataV(), i->StrideV(), w, h)) return p->fail();
        p->screen->frames.OnFrame(VideoFrame::Builder().set_video_frame_buffer(i)
            .set_timestamp_us(TimeMicros()).build());
    });
}

int mcSend(McPeer* p, int id, const void* data, int len) {
    if ((id != Motion && id != Input) || len <= 0 || len > 65536) return 0;
    return p->signaling->BlockingCall([&] {
        if (p->host || p->closed || !p->ready) return false;
        auto& dc = id == Motion ? p->motion.dc : p->input.dc;
        if (dc->buffered_amount() > 256 * 1024 ||
            !dc->Send(DataBuffer(CopyOnWriteBuffer(std::span(static_cast<const uint8_t*>(data),
                                                            size_t(len))), true))) {
            if (id == Input) p->fail(); // Never silently lose key-up events.
            return false;
        }
        return true;
    });
}
