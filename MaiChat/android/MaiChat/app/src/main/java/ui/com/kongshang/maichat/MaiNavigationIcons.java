// Instance-local navigation glyph color; containers, text and shared theme remain unchanged.
package com.kongshang.maichat;

import android.content.res.ColorStateList;
import android.graphics.*;
import android.graphics.drawable.Drawable;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.widget.ImageView;
import android.widget.TextView;

final class MaiNavigationIcons {
    private MaiNavigationIcons() { }
    static Shader shader(float top, float bottom) {
        return new LinearGradient(0, top, 0, Math.max(top + 1, bottom),
            MaiChatTheme.isDark() ? 0xff67d4f5 : 0xff1597d4,
            MaiChatTheme.isDark() ? 0xff79a9f7 : 0xff2563db, Shader.TileMode.CLAMP);
    }

    static void apply(View glyph) {
        if (glyph instanceof MaiChatSymbolView) {
            ((MaiChatSymbolView) glyph).setNavigationGradient(true);
        } else if (glyph instanceof ImageView) {
            ImageView image = (ImageView) glyph;
            Drawable source = image.getDrawable();
            if (source != null && !(source instanceof GradientIcon)) {
                GradientIcon wrapper = new GradientIcon(source.mutate(), image.isEnabled());
                image.setImageDrawable(wrapper);
                // ImageView detaches its previous drawable during replacement.
                source.setCallback(wrapper);
            }
        } else if (glyph instanceof TextView) {
            // Only caller-selected icon characters use this path, never labels.
            TextView text = (TextView) glyph;
            class GlyphShader implements ViewTreeObserver.OnPreDrawListener, View.OnAttachStateChangeListener {
                private ViewTreeObserver observer;
                private Shader cached;
                private float size;
                private boolean dark;
                public boolean onPreDraw() {
                    if (cached == null || size != text.getTextSize() || dark != MaiChatTheme.isDark()) {
                        size = text.getTextSize(); dark = MaiChatTheme.isDark(); cached = shader(0, size);
                    }
                    text.getPaint().setShader(text.isEnabled() ? cached : null);
                    return true;
                }
                public void onViewAttachedToWindow(View view) {
                    observer = view.getViewTreeObserver(); observer.addOnPreDrawListener(this);
                }
                public void onViewDetachedFromWindow(View view) {
                    if (observer != null && observer.isAlive()) observer.removeOnPreDrawListener(this);
                    observer = null;
                }
            }
            GlyphShader refresh = new GlyphShader();
            text.addOnAttachStateChangeListener(refresh);
            if (text.isAttachedToWindow()) refresh.onViewAttachedToWindow(text);
        } else if (glyph instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) glyph;
            for (int index = 0; index < group.getChildCount(); ++index) apply(group.getChildAt(index));
        }
    }

    static void clear(ImageView image) {
        if (image.getDrawable() instanceof GradientIcon)
            image.setImageDrawable(((GradientIcon) image.getDrawable()).source);
    }

    /** Recolor only the existing drawable's alpha mask, preserving dimensions/state/opacity. */
    private static final class GradientIcon extends Drawable implements Drawable.Callback {
        private final Drawable source;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean enabled;
        private Shader cached;
        private boolean dark;
        GradientIcon(Drawable source, boolean enabled) {
            this.source = source; this.enabled = enabled; source.setCallback(this);
            paint.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.SRC_IN));
        }
        public void draw(Canvas canvas) {
            if (!enabled) { source.draw(canvas); return; }
            Rect bounds = getBounds();
            int layer = canvas.saveLayer(bounds.left, bounds.top, bounds.right, bounds.bottom, null);
            source.draw(canvas);
            if (cached == null || dark != MaiChatTheme.isDark()) {
                dark = MaiChatTheme.isDark(); cached = shader(bounds.top, bounds.bottom);
            }
            paint.setShader(cached);
            canvas.drawRect(bounds, paint); canvas.restoreToCount(layer);
        }
        protected void onBoundsChange(Rect bounds) { source.setBounds(bounds); cached = null; }
        public int getIntrinsicWidth() { return source.getIntrinsicWidth(); }
        public int getIntrinsicHeight() { return source.getIntrinsicHeight(); }
        public void setAlpha(int alpha) { source.setAlpha(alpha); }
        public void setColorFilter(ColorFilter filter) { source.setColorFilter(filter); }
        public void setTintList(ColorStateList colors) { source.setTintList(colors); }
        public void setTintMode(PorterDuff.Mode mode) { source.setTintMode(mode); }
        public int getOpacity() { return PixelFormat.TRANSLUCENT; }
        public boolean isStateful() { return true; }
        protected boolean onStateChange(int[] state) {
            boolean next = false;
            for (int item : state) if (item == android.R.attr.state_enabled) next = true;
            boolean changed = enabled != next; enabled = next;
            return source.setState(state) || changed;
        }
        public void invalidateDrawable(Drawable who) { invalidateSelf(); }
        public void scheduleDrawable(Drawable who, Runnable task, long when) { scheduleSelf(task, when); }
        public void unscheduleDrawable(Drawable who, Runnable task) { unscheduleSelf(task); }
    }
}
