// 文件作用：Android 聊天会话的消息呈现与输入；ActivityBubbleView 负责界面呈现、交互与状态更新，本文件给出其实现。
// 类型关系：ActivityBubbleView extends View；审阅时可据此追踪父类、接口或回调契约。
// 主要入口：updateAnimation、statusText。
package com.kongshang.maichat;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;

/** Only this small row animates; message history and composer stay untouched. */
final class ActivityBubbleView extends View {
    private final android.text.TextPaint paint = new android.text.TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final ValueAnimator animation = ValueAnimator.ofFloat(0, 1);
    private MessageActivityPresentation activity;
    private final float scale;
    private float phase;
    private final boolean creator;
    private long observedAt = System.currentTimeMillis();
    ActivityBubbleView(Context context, MessageActivityPresentation activity) {
        super(context);
        this.activity = activity;
        creator = activity.scope.channel == MessagePresentation.Channel.LOCAL_AGENT
            || activity.scope.channel == MessagePresentation.Channel.REMOTE_AGENT;
        scale = getResources().getDisplayMetrics().density;
        setContentDescription(statusText());
        animation.setDuration(1200);
        animation.setRepeatCount(ValueAnimator.INFINITE);
        animation.addUpdateListener(value -> { phase = (float) value.getAnimatedValue(); invalidate(); });
    }
    @Override protected void onMeasure(int width, int height) {
        setMeasuredDimension(MeasureSpec.getSize(width), Math.round((creator ? 42 : 48) * scale));
    }
    @Override protected void onAttachedToWindow() { super.onAttachedToWindow(); updateAnimation(); }
    @Override protected void onDetachedFromWindow() { animation.cancel(); super.onDetachedFromWindow(); }
    @Override
    protected void onWindowVisibilityChanged(int visibility) {
        super.onWindowVisibilityChanged(visibility);
        updateAnimation();
    }
    private void updateAnimation() {
        if (animation == null) return;
        if (isAttachedToWindow() && getWindowVisibility() == VISIBLE && ValueAnimator.areAnimatorsEnabled()) {
            if (!animation.isStarted()) animation.start();
        } else animation.cancel();
    }
    @Override protected void onDraw(Canvas canvas) {
        paint.setStyle(Paint.Style.FILL);
        paint.setTextSize(MaiChatTypography.pixels(getContext(), MaiChatTypographyTokens.Role.METADATA));
        String status = statusText();
        if (!status.contentEquals(getContentDescription())) setContentDescription(status);
        if (creator) {
            drawExecutionLine(canvas, status);
            return;
        }
        String display = android.text.TextUtils.ellipsize(status, paint, Math.max(0, getWidth() - 48 * scale),
            android.text.TextUtils.TruncateAt.END).toString();
        float width = activity.kind == MessageActivityPresentation.Kind.HUMAN_TYPING
            ? 60 * scale : Math.min(getWidth(), 48 * scale + paint.measureText(display));
        paint.setColor(MaiChatTheme.GROUPED_PAGE);
        canvas.drawRoundRect(new RectF(0, 3 * scale, width, 45 * scale), 21 * scale, 21 * scale, paint);
        paint.setColor(MaiChatTheme.ACCENT);
        if (activity.kind == MessageActivityPresentation.Kind.HUMAN_TYPING) {
            for (int i = 0; i < 3; i++) {
                double wave = (1 + Math.sin((phase - i * .16) * 2 * Math.PI)) / 2;
                paint.setAlpha((int) (80 + 175 * wave));
                canvas.drawCircle((18 + i * 12) * scale, (24 - (float) wave * 2) * scale, 3.5f * scale, paint);
            }
            paint.setAlpha(255);
        } else {
            paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(1.8f * scale);
            canvas.drawArc(new RectF(13 * scale, 16 * scale, 27 * scale, 30 * scale), phase * 360, 260, false, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(MaiChatTheme.SECONDARY);
            canvas.drawText(display, 36 * scale, 23 * scale - (paint.ascent() + paint.descent()) / 2, paint);
        }
    }
    // Creation uses a leading activity line rather than an IM typing bubble.
    // Keep the row stable when the timer advances or the retry label changes.
    private void drawExecutionLine(Canvas canvas, String status) {
        float center = getHeight() / 2f;
        boolean retry = activity.kind == MessageActivityPresentation.Kind.RETRYING
            || activity.kind == MessageActivityPresentation.Kind.WAITING_FOR_CONNECTION;
        int ink = retry ? MaiChatTheme.SECONDARY : MaiChatTheme.ACCENT;
        if (retry) paint.setTextSize(MaiChatTypography.pixels(getContext(), MaiChatTypographyTokens.Role.DETAIL));
        paint.setColor(ink);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeWidth(1.65f * scale);
        int step = (int) (phase * 8);
        canvas.save();
        canvas.translate(10 * scale, center);
        for (int i = 0; i < 8; i++) {
            paint.setAlpha(255 - ((step - i) & 7) * 27);
            canvas.drawLine(0, -4 * scale, 0, -7 * scale, paint);
            canvas.rotate(45);
        }
        canvas.restore();
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(ink);
        paint.setTypeface(retry ? android.graphics.Typeface.DEFAULT : MaiChatTypography.semibold());
        float start = 29 * scale;
        float available = Math.max(0, getWidth() - start);
        float measured = paint.measureText(status);
        if (measured > available)
            paint.setTextSize(paint.getTextSize() * Math.max(.8f, available / measured));
        CharSequence display = android.text.TextUtils.ellipsize(status, paint, available,
            android.text.TextUtils.TruncateAt.END);
        canvas.drawText(display, 0, display.length(), start, center - (paint.ascent() + paint.descent()) / 2, paint);
    }

    void update(MessageActivityPresentation next) {
        if (!activity.activityId.equals(next.activityId) || !activity.scope.equals(next.scope))
            observedAt = System.currentTimeMillis();
        activity = next; refreshMetadata();
    }
    void refreshMetadata() {
        setContentDescription(statusText()); invalidate();
    }
    private String statusText() {
        if (activity.kind == MessageActivityPresentation.Kind.HUMAN_TYPING) return "对方正在输入";
        if (activity.kind == MessageActivityPresentation.Kind.RETRYING || activity.kind == MessageActivityPresentation.Kind.WAITING_FOR_CONNECTION)
            return activity.label;
        long now = System.currentTimeMillis();
        if (creator) {
            long start = activity.phaseStartedAtMillis > 0 ? activity.phaseStartedAtMillis : observedAt;
            long task = activity.taskStartedAtMillis > 0 ? Math.min(start, activity.taskStartedAtMillis) : start;
            return activity.label + RemoteIMActivityDurationFormatter.text(Math.max(0, (now - start) / 1000))
                + "，任务总耗时" + RemoteIMActivityDurationFormatter.text(Math.max(0, (now - task) / 1000));
        }
        String text = activity.label;
        if (activity.phaseStartedAtMillis > 0)
            text += RemoteIMActivityDurationFormatter.text(Math.max(0, (now - activity.phaseStartedAtMillis) / 1000));
        if (activity.taskStartedAtMillis > 0)
            text += "，任务总耗时" + RemoteIMActivityDurationFormatter.text(Math.max(0, (now - activity.taskStartedAtMillis) / 1000));
        return text;
    }
}
