package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.Gravity;
import android.view.MotionEvent;
import android.widget.TextView;

// A single gesture surface for private and workstation conversations. Recheck
// UP itself: Android can coalesce the last movement when the finger leaves.
final class VoiceHoldView extends TextView {
    enum Action { SEND, CANCEL, DRAFT }
    interface Listener {
        boolean start(VoiceHoldView view);
        void release(Action action);
    }
    private final Listener listener;
    private final int[] samples = new int[23];
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float density;
    private boolean recording;
    private float downX;
    private Action action;

    VoiceHoldView(Context context, Listener listener) {
        super(context);
        this.listener = listener;
        density = getResources().getDisplayMetrics().density;
        setGravity(Gravity.CENTER);
        MaiChatTypography.apply(this, MaiChatTypographyTokens.Role.DETAIL);
        setTextColor(MaiChatTheme.TEXT);
        setBackground(ChatComposerStyle.field(context, MaiChatTheme.PANEL));
        paint.setStrokeWidth(2 * density);
        paint.setStrokeCap(Paint.Cap.ROUND);
        reset();
    }
    static Action resolve(float dx, float density) {
        return dx <= -56 * density ? Action.CANCEL : dx >= 56 * density ? Action.DRAFT : Action.SEND;
    }
    void amplitude(int peak) {
        if (!recording) return;
        System.arraycopy(samples, 1, samples, 0, samples.length - 1);
        samples[samples.length - 1] = Math.min(32767, Math.max(0, peak));
        invalidate();
    }
    void reset() {
        recording = false;
        if (getParent() != null) getParent().requestDisallowInterceptTouchEvent(false);
        setPadding(0, 0, 0, 0);
        setText("按住说话");
        invalidate();
    }
    private void update(float dx) {
        Action next = resolve(dx, density);
        if (next == action) return;
        action = next;
        setText(next == Action.CANCEL ? "松开取消" : next == Action.DRAFT ? "松开转文字" : "左滑取消 · 右滑转文字");
        paint.setColor(next == Action.CANCEL ? MaiChatTheme.DANGER : MaiChatTheme.ACCENT);
        invalidate();
    }
    @Override public boolean onTouchEvent(MotionEvent event) {
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            if (!isEnabled() || !listener.start(this)) return false;
            getParent().requestDisallowInterceptTouchEvent(true);
            recording = true;
            java.util.Arrays.fill(samples, 0);
            downX = event.getRawX();
            action = null;
            setPadding(0, (int)(17 * density), 0, 0);
            update(0);
            return true;
        }
        if (!recording) return false;
        update(event.getRawX() - downX);
        if (event.getActionMasked() == MotionEvent.ACTION_CANCEL || event.getActionMasked() == MotionEvent.ACTION_UP) {
            Action result = event.getActionMasked() == MotionEvent.ACTION_CANCEL ? Action.CANCEL : action;
            reset();
            listener.release(result);
        }
        return true;
    }
    @Override protected void onDetachedFromWindow() {
        if (recording) { reset(); listener.release(Action.CANCEL); }
        super.onDetachedFromWindow();
    }
    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (!recording) return;
        for (int i = 0; i < samples.length; i++) {
            float x = getWidth() / 2f + (i - 11) * 4 * density;
            float h = (float)(1 + 6 * Math.sqrt(samples[i] / 32767d)) * density;
            canvas.drawLine(x, 11 * density - h, x, 11 * density + h, paint);
        }
    }
}
