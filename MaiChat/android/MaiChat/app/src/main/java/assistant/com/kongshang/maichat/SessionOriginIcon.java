// 创作中心抽屉的会话来源图标。与桌面及 iOS 共用 24 单位坐标，形状表示来源，颜色表示状态。
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.View;

final class SessionOriginIcon extends View {
    enum Source { LOCAL, COMPUTER, PHONE, TABLET }

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path body = new Path();
    private final Path detail = new Path();
    private final Source source;
    private final boolean online;

    // Only local drafts and local sessions omit the slot. Unknown remote clients use the laptop.
    static Source sourceFor(String slot) {
        if (slot == null) return Source.LOCAL;
        if ("ios_phone".equals(slot) || "android_phone".equals(slot)) return Source.PHONE;
        if ("tablet".equals(slot)) return Source.TABLET;
        return Source.COMPUTER;
    }

    SessionOriginIcon(Context context, String slot, boolean online) {
        super(context);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        this.online = online;
        source = sourceFor(slot);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
        if (source == Source.LOCAL) {
            body.moveTo(8, 19);
            body.lineTo(3, 21);
            body.lineTo(4.3f, 16.6f);
            body.cubicTo(-1, 10.4f, 4.2f, 3, 12, 3);
            body.cubicTo(17.7f, 3, 22, 6.7f, 22, 11.5f);
            body.cubicTo(22, 17.6f, 15.2f, 21.7f, 8, 19);
            body.close();
            detail.moveTo(8, 9.5f);
            detail.lineTo(16, 9.5f);
            detail.moveTo(8, 13.5f);
            detail.lineTo(10, 13.5f);
        } else if (source == Source.COMPUTER) {
            body.addRoundRect(4, 4, 20, 17, 2.5f, 2.5f, Path.Direction.CW);
            detail.moveTo(10, 17);
            detail.lineTo(14, 17);
        } else {
            int side = source == Source.PHONE ? 6 : 4;
            body.addRoundRect(side, 2, 24 - side, 22, 3, 3, Path.Direction.CW);
            detail.moveTo(10, 18);
            detail.lineTo(14, 18);
        }
    }

    @Override protected void onDraw(Canvas canvas) {
        // Selection is inherited from the row. An offline owner stays muted even when selected.
        boolean filled = online && isSelected();
        canvas.save();
        canvas.scale(getWidth() / 24f, getHeight() / 24f);
        paint.setColor(!online ? MaiChatTheme.DISABLED : filled ? 0xff0984e3 : MaiChatTheme.SECONDARY);
        paint.setStrokeWidth(2);
        paint.setStyle(filled ? Paint.Style.FILL_AND_STROKE : Paint.Style.STROKE);
        canvas.drawPath(body, paint);
        if (source == Source.COMPUTER) {
            paint.setStyle(Paint.Style.FILL);
            canvas.drawRoundRect(1, 17, 23, 20, 1.5f, 1.5f, paint);
        }
        if (filled) paint.setColor(MaiChatTheme.ACCENT_SOFT);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(1.8f);
        canvas.drawPath(detail, paint);
        canvas.restore();
    }
}
