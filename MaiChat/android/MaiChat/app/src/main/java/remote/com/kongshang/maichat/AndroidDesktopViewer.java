package com.kongshang.maichat;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Supplier;
import org.json.JSONArray;
import org.json.JSONObject;

// Android is a viewer. Discovery never grants input or starts screen sharing.
// The selected desktop must accept this exact call before we request TURN.
final class AndroidDesktopViewer implements RemoteDesktopController {
    private final Context context;
    private final MaiChatAuthClient auth;
    private final Supplier<String> user;
    private final Runnable changed;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private final Map<String, String> choices = new LinkedHashMap<>();
    private State state = State.IDLE;
    private String error = "", notice = "", peer = "", sessionId = "", target = "";
    private Call call;
    private DesktopVideoPeer video;
    private int remoteVideoWidth, remoteVideoHeight;
    private boolean controlEnabled, leftButtonHeld;
    private long reliableSequence, unreliableSequence;
    private double lastPointerX = 0.5, lastPointerY = 0.5;
    private RemoteDesktopSignal.CaptureGeometry captureGeometry;

    AndroidDesktopViewer(Context context, MaiChatAuthClient auth, Supplier<String> user, Runnable changed) {
        this.context = context;
        this.auth = auth;
        this.user = user;
        this.changed = changed;
    }

    public State state() { return state; }
    public String peerUserId() { return peer; }
    public String error() { return error; }
    public String notice() { return notice; }
    public boolean isControlEnabled() { return controlEnabled; }
    public boolean isLeftButtonHeld() { return leftButtonHeld; }
    public boolean isActive() { return call != null; }
    public String statusText() {
        if (state == State.VIEWING) return "正在查看";
        if (state == State.CONNECTING) return "正在建立中继连接";
        if (target.isEmpty()) return choices.isEmpty() ? "正在查找在线设备" : "请选择要查看的设备";
        return "等待对方确认";
    }

    public void requestView(String peerId) {
        if (isActive() || peerId == null || peerId.isEmpty()) return;
        error = "";
        peer = peerId;
        sessionId = UUID.randomUUID().toString();
        Call current = new Call();
        if (!current.valid()) { fail("请等待设备同步连接就绪后重试"); return; }
        call = current;
        state = State.INVITING;
        current.sync.attachDesktop(current);
        current.signal("discover", "");
        main.postDelayed(() -> {
            if (call == current && target.isEmpty() && choices.isEmpty()) fail("对方没有可共享的在线桌面");
        }, 5000);
        main.postDelayed(() -> {
            if (call == current && state == State.INVITING) fail("远程查看请求已超时");
        }, 60000);
        notifyChanged();
    }

    private final class Call implements AndroidSessionSyncCoordinator.DesktopReceiver, DesktopVideoPeer.Listener {
        final long generation = auth.accountSessionGeneration();
        final String owner = user.get();
        final String account = auth.accountId();
        final AndroidSessionSyncCoordinator sync = AIAssistantController.desktopConnection(owner, generation);
        final String local = sync == null ? "" : sync.desktopDevice();
        final String login = sync == null ? "" : sync.desktopLogin();
        final String room = "mc-" + UUID.randomUUID();

        boolean valid() {
            return sync != null && !owner.isEmpty() && owner.equals(user.get()) && !login.isEmpty()
                && login.equals(sync.desktopLogin()) && generation == auth.accountSessionGeneration()
                && account.equals(auth.accountId()) && DesktopRelayPolicy.device(local);
        }

        public void disconnected() {
            main.post(() -> { if (call == this) fail("远程桌面连接已断开"); });
        }
        void signal(String kind, String sdp) {
            if (call != this || !valid()) { disconnected(); return; }
            try {
                JSONObject body = new JSONObject().put("v", 2).put("type", kind)
                    .put("sessionId", sessionId).put("sourceDeviceId", local).put("targetDeviceId", target);
                if ("invite".equals(kind)) body.put("roomId", room);
                if (!sdp.isEmpty()) body.put("noticeCode", "webrtc-offer").put("sdp", sdp);
                sync.sendDesktop(this, login, peer, body);
            } catch (Exception invalid) { disconnected(); }
        }
        public void receive(String from, JSONObject body) {
            main.post(() -> {
                if (call != this) return;
                if (!valid()) { disconnected(); return; }
                if (!DesktopRelayPolicy.matches(owner, peer, local, target, sessionId, from, body)) return;
                String kind = body.optString("type");
                if ("device".equals(kind) && target.isEmpty()) {
                    String source = body.optString("sourceDeviceId");
                    if (body.optBoolean("canShareScreen") && body.optBoolean("available") && choices.size() < 64) {
                        choices.put(source, body.optString("deviceName", "桌面") + " · " +
                            source.substring(source.length()-6));
                        notifyChanged();
                    }
                } else if ("accept".equals(kind) && state == State.INVITING && !target.isEmpty()) {
                    if (!room.equals(body.optString("roomId", room))) return;
                    JSONObject geometry = body.optJSONObject("captureGeometry");
                    if (geometry != null) {
                        captureGeometry = new RemoteDesktopSignal.CaptureGeometry(geometry);
                        if (!captureGeometry.isValid()) { failure(); return; }
                    }
                    state = State.CONNECTING;
                    notifyChanged();
                    main.postDelayed(() -> {
                        if (call == this && state == State.CONNECTING) failure();
                    }, 30000);
                    io.execute(this::loadIce);
                } else if ("notice".equals(kind)) {
                    String code = body.optString("noticeCode");
                    if ("webrtc-answer".equals(code) && video != null && state == State.CONNECTING)
                        video.answer(body.optString("sdp"));
                    else if ("secure-desktop-entered".equals(code) || "secure-desktop-left".equals(code)) {
                        notice = code.endsWith("entered") ? "对方已进入安全桌面" : "";
                        if (!notice.isEmpty()) setControlEnabled(false);
                        notifyChanged();
                    }
                } else if ("stop".equals(kind)) stopLocal();
                else if ("reject".equals(kind)) fail("对方未接受远程查看");
            });
        }

        private void loadIce() {
            try {
                if (!auth.currentAccountProfile(account, generation).imUserId.equals(owner))
                    throw new IllegalStateException();
                JSONObject response = auth.desktopIce(account, generation, local);
                main.post(() -> {
                    if (call != this) return;
                    try {
                        if (!valid()) { failure(); return; }
                        JSONArray nodes = DesktopRelayPolicy.servers(response, owner, local,
                            System.currentTimeMillis()/1000);
                        video = new DesktopVideoPeer(this);
                        video.start(context, nodes);
                        notifyChanged();
                    } catch (Exception | LinkageError unavailable) { failure(); }
                });
            } catch (Exception unavailable) { disconnected(); }
        }

        public void offer(String sdp) { signal("notice", sdp); }
        public void frame(int width, int height) {
            if (call != this) return;
            if (!valid()) { failure(); return; }
            remoteVideoWidth = width;
            remoteVideoHeight = height;
            if (state != State.VIEWING) {
                state = State.VIEWING;
                notifyChanged();
            }
        }
        public void failure() { if (call == this) fail("无法建立或保持安全中继连接"); }
    }

    public View createRenderView(Context context) {
        FrameLayout frame = new FrameLayout(context);
        if (video != null) {
            try { video.render(context, frame); }
            catch (RuntimeException | LinkageError failure) { fail("视频显示初始化失败"); }
        }
        else if (target.isEmpty() && !choices.isEmpty()) {
            ScrollView scroll = new ScrollView(context);
            LinearLayout buttons = new LinearLayout(context);
            buttons.setOrientation(LinearLayout.VERTICAL);
            Call selected = call;
            for (Map.Entry<String,String> item : choices.entrySet()) {
                Button button = new Button(context);
                button.setText(item.getValue());
                button.setOnClickListener(v -> {
                    if (call != selected || !target.isEmpty() || !selected.valid()) return;
                    target = item.getKey();
                    choices.clear();
                    selected.signal("invite", "");
                    notifyChanged();
                });
                buttons.addView(button);
            }
            scroll.addView(buttons);
            FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(-1, -2);
            params.topMargin = Math.round(72 * context.getResources().getDisplayMetrics().density);
            frame.addView(scroll, params);
        }
        return frame;
    }

    public void setControlEnabled(boolean enabled) {
        if (state != State.VIEWING || (enabled && !notice.isEmpty())) return;
        if (!call.valid()) { fail("登录状态已变化"); return; }
        if (controlEnabled && !enabled) sendReliable(RemoteInputPacket.releaseAll());
        controlEnabled = enabled;
        if (!enabled) leftButtonHeld = false;
        notifyChanged();
    }

    public void move(double x, double y) {
        if (!controlEnabled) return;
        lastPointerX = clamp(x);
        lastPointerY = clamp(y);
        sendUnreliable(RemoteInputPacket.move(x, y));
    }

    public void click(int button, double x, double y) {
        if (!controlEnabled) return;
        lastPointerX = clamp(x);
        lastPointerY = clamp(y);
        sendReliable(RemoteInputPacket.button(button, true, x, y));
        sendReliable(RemoteInputPacket.button(button, false, x, y));
    }

    public void toggleLeftButtonHeld() {
        if (!controlEnabled) return;
        leftButtonHeld = !leftButtonHeld;
        sendReliable(RemoteInputPacket.button(0, leftButtonHeld, lastPointerX, lastPointerY));
        notifyChanged();
    }

    public void scroll(int delta, double x, double y) {
        if (controlEnabled) sendReliable(RemoteInputPacket.wheel(delta, x, y));
    }

    public void sendText(String text) {
        if (!controlEnabled || text == null || text.isEmpty()) return;
        StringBuilder chunk = new StringBuilder();
        int bytes = 0;
        for (int offset = 0; offset < text.length();) {
            int codePoint = text.codePointAt(offset);
            String value = new String(Character.toChars(codePoint));
            int nextBytes = value.getBytes(java.nio.charset.StandardCharsets.UTF_8).length;
            if (bytes + nextBytes > 700 && chunk.length() > 0) {
                sendReliable(RemoteInputPacket.text(chunk.toString()));
                chunk.setLength(0);
                bytes = 0;
            }
            chunk.append(value);
            bytes += nextBytes;
            offset += Character.charCount(codePoint);
        }
        if (chunk.length() > 0) sendReliable(RemoteInputPacket.text(chunk.toString()));
    }

    public void sendKey(int keyCode) {
        if (!controlEnabled) return;
        sendReliable(RemoteInputPacket.key(keyCode, true));
        sendReliable(RemoteInputPacket.key(keyCode, false));
    }

    public double[] mapPoint(float x, float y, int viewWidth, int viewHeight) {
        if (viewWidth <= 0 || viewHeight <= 0) return null;
        double contentWidth = remoteVideoWidth > 0 ? remoteVideoWidth : viewWidth;
        double contentHeight = remoteVideoHeight > 0 ? remoteVideoHeight : viewHeight;
        // Fit the decoded frame first, then map its content into the owner's
        // physical geometry. Letterbox bars must never generate input.
        double scale = Math.min(viewWidth / contentWidth, viewHeight / contentHeight);
        double renderedWidth = contentWidth * scale;
        double renderedHeight = contentHeight * scale;
        double left = (viewWidth - renderedWidth) / 2.0;
        double top = (viewHeight - renderedHeight) / 2.0;
        if (x < left || x > left + renderedWidth || y < top || y > top + renderedHeight) {
            return null;
        }
        double localX = clamp((x - left) / renderedWidth);
        double localY = clamp((y - top) / renderedHeight);
        if (captureGeometry == null) return new double[]{localX, localY};
        return new double[]{
            clamp((captureGeometry.captureX + localX * captureGeometry.captureWidth)
                / captureGeometry.sourceWidth),
            clamp((captureGeometry.captureY + localY * captureGeometry.captureHeight)
                / captureGeometry.sourceHeight)
        };
    }

    private boolean sendReliable(JSONObject event) { return sendEvent(event, true); }
    private boolean sendUnreliable(JSONObject event) { return sendEvent(event, false); }
    private boolean sendEvent(JSONObject event, boolean reliable) {
        if (call == null || state != State.VIEWING || !controlEnabled) return false;
        if (!call.valid()) { fail("登录状态已变化"); return false; }
        byte[] bytes = RemoteInputPacket.encode(sessionId,
            reliable ? ++reliableSequence : ++unreliableSequence, event);
        boolean sent = bytes.length <= RemoteInputPacket.MAXIMUM_PACKET_BYTES && video.send(bytes, reliable);
        if (!sent && reliable) fail("远程输入通道已断开");
        return sent;
    }

    private void notifyChanged() { changed.run(); }
    private static double clamp(double v) { return Math.max(0.0, Math.min(1.0, v)); }

    private void finish(boolean notifyPeer) {
        main.removeCallbacksAndMessages(null);
        if (call != null) {
            if (controlEnabled && video != null && call.valid())
                video.send(RemoteInputPacket.encode(sessionId, ++reliableSequence, RemoteInputPacket.releaseAll()), true);
            if (notifyPeer && !target.isEmpty() && call.valid()) call.signal("stop", "");
            call.sync.detachDesktop(call);
            call = null;
        }
        if (video != null) { video.close(); video = null; }
        choices.clear();
        peer = target = sessionId = notice = "";
        controlEnabled = leftButtonHeld = false;
        lastPointerX = lastPointerY = 0.5;
        reliableSequence = unreliableSequence = 0;
        captureGeometry = null;
        remoteVideoWidth = remoteVideoHeight = 0;
    }
    private void fail(String message) {
        finish(true);
        state = State.FAILED;
        error = message;
        notifyChanged();
    }
    private void stopLocal() { finish(false); state = State.IDLE; notifyChanged(); }
    public void stop() { finish(true); state = State.IDLE; notifyChanged(); }
    public void destroy() { finish(true); io.shutdownNow(); }
}
