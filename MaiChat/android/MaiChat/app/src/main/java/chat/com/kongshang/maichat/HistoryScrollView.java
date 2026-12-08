// A passive history reflow keeps its existing reading anchor. Only the same
// focused body's unchanged framework layout-caret reveal is deferred through
// the first successful stable draw. Explicit interaction always wins.
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewParent;
import android.view.ViewTreeObserver;
import android.view.accessibility.AccessibilityEvent;
import android.widget.ScrollView;
import java.util.Objects;
import java.util.function.BooleanSupplier;

final class HistoryScrollView extends ScrollView {
    private PassiveLayout passive;

    private final class PassiveLayout {
        final MarkdownBodyTextView body;
        final int start, end;
        final long textRevision;
        final BooleanSupplier current;
        final Runnable onSuperseded;
        final ViewTreeObserver observer;
        boolean preDrawSeen;
        final ViewTreeObserver.OnPreDrawListener preDraw;
        final ViewTreeObserver.OnGlobalFocusChangeListener focus;

        PassiveLayout(MarkdownBodyTextView body, BooleanSupplier current, Runnable onSuperseded) {
            this.body = body; start = body.getSelectionStart(); end = body.getSelectionEnd();
            textRevision = body.getTextRevision(); this.current = current; this.onSuperseded = onSuperseded;
            observer = getViewTreeObserver();
            preDraw = () -> {
                if (live() == this) preDrawSeen = true;
                return true;
            };
            focus = (oldFocus, newFocus) -> {
                if (passive == this && newFocus != body) finish(this, true);
            };
        }
        boolean currentSource() {
            return current.getAsBoolean() && body.isAttachedToWindow() && body.getTextRevision() == textRevision;
        }
        boolean unchangedFocusAndSelection() {
            return findFocus() == body && body.isFocused()
                && body.getSelectionStart() == start && body.getSelectionEnd() == end;
        }
    }

    HistoryScrollView(Context context) { super(context); }

    void beginPassiveLayout(BooleanSupplier current, Runnable onSuperseded) {
        Objects.requireNonNull(current); Objects.requireNonNull(onSuperseded);
        // Replacing a passive batch is not a new user intent. The caller's
        // render/owner epoch separately invalidates its earlier restoration.
        if (passive != null) finish(passive, false);
        View focused = findFocus();
        // Initial entry and unfocused content have no existing layout caret to
        // suppress. Keep their normal focus, size and follow-latest behavior.
        if (!isAttachedToWindow() || !isLaidOut() || !(focused instanceof MarkdownBodyTextView)
            || !current.getAsBoolean()) return;
        PassiveLayout next = new PassiveLayout((MarkdownBodyTextView) focused, current, onSuperseded);
        passive = next;
        next.observer.addOnPreDrawListener(next.preDraw);
        next.observer.addOnGlobalFocusChangeListener(next.focus);
        postInvalidateOnAnimation();
    }

    private PassiveLayout live() {
        PassiveLayout value = passive;
        // Source/owner lifetime expiry is not a new user scroll intent. The
        // caller's existing epoch still rejects an obsolete owner/render.
        if (value != null && !value.currentSource()) { finish(value, false); return null; }
        if (value != null && !value.unchangedFocusAndSelection()) { finish(value, true); return null; }
        return value;
    }
    private void finish(PassiveLayout value, boolean superseded) {
        if (passive != value) return;
        passive = null;
        if (value.observer.isAlive()) {
            value.observer.removeOnPreDrawListener(value.preDraw);
            value.observer.removeOnGlobalFocusChangeListener(value.focus);
        }
        if (superseded) value.onSuperseded.run();
    }
    private void newIntent() { if (passive != null) finish(passive, true); }

    @Override public boolean requestChildRectangleOnScreen(View child, Rect rectangle, boolean immediate) {
        PassiveLayout value = live();
        MarkdownBodyTextView source = MarkdownBodyTextView.layoutCaretSource();
        if (value != null && source == value.body && contains(child, source)) return false;
        // This includes explicit requests from the very same body. They are
        // unmarked outside super.onPreDraw and must keep normal native behavior.
        newIntent();
        return super.requestChildRectangleOnScreen(child, rectangle, immediate);
    }
    private static boolean contains(View ancestor, View view) {
        for (View current = view; current != null;) {
            if (current == ancestor) return true;
            ViewParent parent = current.getParent(); current = parent instanceof View ? (View) parent : null;
        }
        return false;
    }

    @Override public void requestChildFocus(View child, View focused) {
        if (passive != null && focused != passive.body) newIntent();
        super.requestChildFocus(child, focused);
    }
    @Override public void clearChildFocus(View child) {
        if (passive != null && contains(child, passive.body)) newIntent();
        super.clearChildFocus(child);
    }
    @Override public boolean dispatchTouchEvent(MotionEvent event) { newIntent(); return super.dispatchTouchEvent(event); }
    @Override public boolean dispatchKeyEvent(KeyEvent event) { newIntent(); return super.dispatchKeyEvent(event); }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent event) { newIntent(); return super.dispatchGenericMotionEvent(event); }
    @Override public boolean performAccessibilityAction(int action, Bundle arguments) {
        newIntent(); return super.performAccessibilityAction(action, arguments);
    }
    @Override public boolean requestSendAccessibilityEvent(View child, AccessibilityEvent event) {
        int type = event.getEventType();
        if (type == AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED
            || type == AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED) newIntent();
        return super.requestSendAccessibilityEvent(child, event);
    }
    @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        if (w != oldw || h != oldh) newIntent();
        super.onSizeChanged(w, h, oldw, oldh);
    }
    @Override protected void onDetachedFromWindow() { newIntent(); super.onDetachedFromWindow(); }

    @Override protected void dispatchDraw(Canvas canvas) {
        PassiveLayout value = live();
        boolean sawPreDraw = value != null && value.preDrawSeen;
        if (value != null) value.preDrawSeen = false;
        int width = getWidth(), height = getHeight();
        View content = getChildCount() == 0 ? null : getChildAt(0);
        int contentHeight = content == null ? 0 : content.getHeight();
        // Reaching dispatchDraw means the entire tree's preDraw phase allowed
        // this frame. A canceled preDraw never reaches this natural close.
        super.dispatchDraw(canvas);
        if (value != null && passive == value && live() == value && sawPreDraw
            && width == getWidth() && height == getHeight()
            && (content == null || content == getChildAt(0) && contentHeight == content.getHeight() && !content.isLayoutRequested())
            && !isLayoutRequested()) finish(value, false);
    }
}
