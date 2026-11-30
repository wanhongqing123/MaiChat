// Opaque neutral action-menu surface; the existing PopupWindow still owns positioning and lifetime.
package com.kongshang.maichat;

import android.app.Activity;
import android.content.res.Resources;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Outline;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.view.View;

final class AIAssistantMenuBackdrop extends Drawable {
    private final Paint surfacePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF shape = new RectF();
    private final float radius, stroke;
    private int alpha = 255;

    private AIAssistantMenuBackdrop(float density) {
        radius = MaiChatTheme.popupRadius(14f) * density;
        stroke = MaiChatTypographyTokens.POPUP_BORDER_WIDTH * .75f * density;
        surfacePaint.setColor(MaiChatTheme.PANEL);
        borderPaint.setColor(MaiChatTheme.POPUP_BORDER);
        borderPaint.setStyle(Paint.Style.STROKE);
        borderPaint.setStrokeWidth(stroke);
    }

    /** Keep the popup call contract and expansion geometry without sampling private decor pixels.
     * Opaque panel colors prevent photographs or remote screens from recoloring menu controls. */
    static Drawable capture(Activity activity, View anchor, int widthPx,
                            int horizontalOffsetPx, int verticalOffsetPx) {
        Resources resources = activity != null ? activity.getResources()
            : anchor != null ? anchor.getResources() : Resources.getSystem();
        return new AIAssistantMenuBackdrop(resources.getDisplayMetrics().density);
    }

    @Override public void draw(Canvas canvas) {
        if (getBounds().isEmpty() || alpha == 0) return;
        shape.set(getBounds());
        int layer = alpha < 255 ? canvas.saveLayerAlpha(shape, alpha) : canvas.save();
        canvas.drawRoundRect(shape, radius, radius, surfacePaint);
        shape.inset(stroke / 2f, stroke / 2f);
        canvas.drawRoundRect(shape, Math.max(0, radius - stroke / 2f),
            Math.max(0, radius - stroke / 2f), borderPaint);
        canvas.restoreToCount(layer);
    }

    @Override public void setAlpha(int alpha) {
        this.alpha = Math.max(0, Math.min(255, alpha));
        invalidateSelf();
    }
    @Override public int getAlpha() { return alpha; }
    @Override public void setColorFilter(ColorFilter filter) {
        surfacePaint.setColorFilter(filter);
        borderPaint.setColorFilter(filter);
        invalidateSelf();
    }
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    @Override public void getOutline(Outline outline) {
        outline.setRoundRect(getBounds(), radius);
        outline.setAlpha(alpha / 255f);
    }
}
