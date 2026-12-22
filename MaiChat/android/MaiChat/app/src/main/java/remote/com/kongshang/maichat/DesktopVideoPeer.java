package com.kongshang.maichat;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.widget.FrameLayout;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import org.json.JSONArray;
import org.json.JSONObject;
import org.webrtc.DataChannel;
import org.webrtc.DefaultVideoDecoderFactory;
import org.webrtc.EglBase;
import org.webrtc.IceCandidate;
import org.webrtc.MediaConstraints;
import org.webrtc.MediaStream;
import org.webrtc.MediaStreamTrack;
import org.webrtc.PeerConnection;
import org.webrtc.PeerConnectionFactory;
import org.webrtc.RendererCommon;
import org.webrtc.RtpReceiver;
import org.webrtc.RtpTransceiver;
import org.webrtc.SdpObserver;
import org.webrtc.SessionDescription;
import org.webrtc.SurfaceViewRenderer;
import org.webrtc.VideoTrack;

// One receive-only peer per accepted device. All native observer events are
// marshalled before disposing JNI objects or updating the Activity.
final class DesktopVideoPeer implements PeerConnection.Observer {
    interface Listener {
        void offer(String sdp);
        void frame(int width, int height);
        void failure();
    }
    private final Listener listener;
    private final Handler main = new Handler(Looper.getMainLooper());
    private PeerConnectionFactory factory;
    private PeerConnection pc;
    private DataChannel motion, input;
    private VideoTrack track;
    private EglBase egl;
    private SurfaceViewRenderer surface;
    private boolean hasRelay, sent, answered, closed;
    private int surfaceGeneration;

    DesktopVideoPeer(Listener listener) { this.listener = listener; }

    private void later(Runnable action, long delay) {
        main.postDelayed(() -> {
            if (closed) return;
            try { action.run(); }
            catch (RuntimeException badState) { listener.failure(); }
        }, delay);
    }

    void start(Context context, JSONArray nodes) throws Exception {
        ArrayList<PeerConnection.IceServer> servers = new ArrayList<>();
        for (int i = 0; i < nodes.length(); ++i) {
            JSONObject obj = nodes.getJSONObject(i);
            JSONArray urls = DesktopRelayPolicy.urls(obj);
            for (int j = 0; j < urls.length(); ++j)
                servers.add(PeerConnection.IceServer.builder(urls.getString(j))
                    .setUsername(obj.getString("username")).setPassword(obj.getString("credential"))
                    .createIceServer());
        }
        PeerConnectionFactory.initialize(PeerConnectionFactory.InitializationOptions.builder(
            context.getApplicationContext()).createInitializationOptions());
        egl = EglBase.create();
        factory = PeerConnectionFactory.builder()
            .setVideoDecoderFactory(new DefaultVideoDecoderFactory(egl.getEglBaseContext()))
            .createPeerConnectionFactory();
        PeerConnection.RTCConfiguration cfg = new PeerConnection.RTCConfiguration(servers);
        cfg.iceTransportsType = PeerConnection.IceTransportsType.RELAY;
        cfg.bundlePolicy = PeerConnection.BundlePolicy.MAXBUNDLE;
        cfg.sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN;
        pc = factory.createPeerConnection(cfg, this);
        if (pc == null) throw new IllegalStateException();
        pc.setAudioPlayout(false);
        pc.setAudioRecording(false);
        pc.addTransceiver(MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO,
            new RtpTransceiver.RtpTransceiverInit(RtpTransceiver.RtpTransceiverDirection.RECV_ONLY));
        motion = channel(2);
        input = channel(3);
        pc.createOffer(new DescriptionObserver(false), new MediaConstraints());
        later(this::publish, 5000);
    }

    private DataChannel channel(int id) {
        DataChannel.Init init = new DataChannel.Init();
        init.id = id;
        init.negotiated = true;
        init.ordered = id == 3;
        if (id == 2) init.maxRetransmits = 0;
        DataChannel result = pc.createDataChannel(id == 2 ? "motion" : "input", init);
        result.registerObserver(new DataChannel.Observer() {
            public void onBufferedAmountChange(long previous) {}
            public void onMessage(DataChannel.Buffer ignored) { later(listener::failure, 0); }
            public void onStateChange() {
                later(() -> {
                    if (result.state() == DataChannel.State.CLOSED ||
                            result.state() == DataChannel.State.CLOSING) listener.failure();
                }, 0);
            }
        });
        return result;
    }

    private class DescriptionObserver implements SdpObserver {
        final boolean remote;
        DescriptionObserver(boolean remote) { this.remote = remote; }
        public void onCreateSuccess(SessionDescription offer) {
            later(() -> pc.setLocalDescription(this, offer), 0);
        }
        public void onSetSuccess() {
            if (!remote) return;
            later(() -> {
                for (RtpReceiver receiver : pc.getReceivers()) {
                    if (receiver.track() instanceof VideoTrack) {
                        track = (VideoTrack) receiver.track();
                        if (surface != null) track.addSink(surface);
                        return;
                    }
                }
                listener.failure();
            }, 0);
        }
        public void onCreateFailure(String error) { later(listener::failure, 0); }
        public void onSetFailure(String error) { later(listener::failure, 0); }
    }

    private void publish() {
        if (sent) return;
        SessionDescription local = pc.getLocalDescription();
        if (local == null || !DesktopRelayPolicy.validSdp(local.description, true)) {
            listener.failure();
            return;
        }
        sent = true;
        listener.offer(local.description);
    }

    void answer(String sdp) {
        if (!sent || answered || !DesktopRelayPolicy.validSdp(sdp, false)) {
            listener.failure();
            return;
        }
        answered = true;
        pc.setRemoteDescription(new DescriptionObserver(true),
            new SessionDescription(SessionDescription.Type.ANSWER, sdp));
    }

    void render(Context context, FrameLayout parent) {
        releaseSurface();
        int generation = surfaceGeneration;
        surface = new SurfaceViewRenderer(context);
        surface.init(egl.getEglBaseContext(), new RendererCommon.RendererEvents() {
            public void onFirstFrameRendered() {}
            public void onFrameResolutionChanged(int w, int h, int rotation) {
                later(() -> {
                    if (generation != surfaceGeneration || w <= 0 || h <= 0) return;
                    if (rotation % 180 == 0) listener.frame(w,h);
                    else listener.frame(h,w);
                }, 0);
            }
        });
        surface.setScalingType(RendererCommon.ScalingType.SCALE_ASPECT_FIT);
        parent.addView(surface, new FrameLayout.LayoutParams(-1, -1, android.view.Gravity.CENTER));
        if (track != null) track.addSink(surface);
    }

    private void releaseSurface() {
        ++surfaceGeneration;
        if (surface == null) return;
        if (track != null) track.removeSink(surface);
        surface.release();
        surface = null;
    }

    boolean send(byte[] bytes, boolean reliable) {
        DataChannel channel = reliable ? input : motion;
        return !closed && channel != null && channel.state() == DataChannel.State.OPEN
            && channel.bufferedAmount() < 262144
            && channel.send(new DataChannel.Buffer(ByteBuffer.wrap(bytes), true));
    }

    void close() {
        if (closed) return;
        closed = true;
        main.removeCallbacksAndMessages(null);
        releaseSurface();
        for (DataChannel channel : new DataChannel[]{motion,input}) {
            if (channel == null) continue;
            channel.unregisterObserver();
            channel.close();
            channel.dispose();
        }
        if (pc != null) pc.dispose();
        if (factory != null) factory.dispose();
        if (egl != null) egl.release();
    }

    public void onIceCandidate(IceCandidate c) {
        later(() -> {
            if (!DesktopRelayPolicy.relay(c.sdp)) { listener.failure(); return; }
            if (!hasRelay) {
                hasRelay = true;
                later(this::publish, 800);
            }
        }, 0);
    }
    public void onIceGatheringChange(PeerConnection.IceGatheringState state) {
        // Android can complete an empty round before NetworkMonitor reports
        // the first interface. Leave the original five-second deadline armed.
        if (state == PeerConnection.IceGatheringState.COMPLETE) {
            later(() -> { if (hasRelay) publish(); }, 0);
        }
    }
    public void onIceConnectionChange(PeerConnection.IceConnectionState state) {
        if (state == PeerConnection.IceConnectionState.FAILED ||
            state == PeerConnection.IceConnectionState.DISCONNECTED ||
            state == PeerConnection.IceConnectionState.CLOSED) later(listener::failure, 0);
    }
    public void onDataChannel(DataChannel channel) { later(listener::failure, 0); }
    public void onIceCandidatesRemoved(IceCandidate[] candidates) {}
    public void onIceConnectionReceivingChange(boolean receiving) {}
    public void onSignalingChange(PeerConnection.SignalingState state) {}
    public void onAddStream(MediaStream stream) {}
    public void onRemoveStream(MediaStream stream) {}
    public void onRenegotiationNeeded() {}
}
