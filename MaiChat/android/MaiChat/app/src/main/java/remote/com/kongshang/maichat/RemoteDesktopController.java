package com.kongshang.maichat;

import android.content.Context;
import android.view.View;

// 由 Android 的 WebRTC 适配器拥有视频渲染和输入通道。未装配引擎时不提供入口。
// 接口不接收普通聊天的凭据；设备发现和授权信令共用 MaiIM。
public interface RemoteDesktopController {
    enum State { IDLE, INVITING, CONNECTING, VIEWING, FAILED }

    void requestView(String peerId);
    View createRenderView(Context context);
    State state();
    String peerUserId();
    String error();
    String notice();
    boolean isControlEnabled();
    boolean isLeftButtonHeld();
    boolean isActive();
    String statusText();
    void setControlEnabled(boolean enabled);
    void move(double x, double y);
    void click(int button, double x, double y);
    void toggleLeftButtonHeld();
    void scroll(int delta, double x, double y);
    void sendText(String text);
    void sendKey(int keyCode);
    double[] mapPoint(float x, float y, int viewWidth, int viewHeight);
    void stop();
    void destroy();
}
