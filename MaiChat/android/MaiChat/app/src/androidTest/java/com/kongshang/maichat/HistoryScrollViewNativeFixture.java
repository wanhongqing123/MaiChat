// Shared owned native fixture for explicit non-IME system input and default-IME diagnostics.
// Actual production Markdown/body/focus/scrolling; no Agent/account/SDK or global IME changes.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import static org.junit.Assume.assumeTrue;

import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Selection;
import android.text.Spannable;
import android.text.Spanned;
import android.text.style.ClickableSpan;
import android.view.KeyEvent;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.PixelCopy;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Proxy;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;

public abstract class HistoryScrollViewNativeFixture {
    private static final String SOURCE = "Owned **selectable** first line 0123456789.\n\n"
        + "Second native paragraph, 中文.\n\nThird ordinary paragraph.\n\nLast owned body line.";
    private static final String KEY_SOURCE = "[Owned first](https://example.invalid/one) first line 0123456789.\n\n"
        + "[Owned next](https://example.invalid/two) second paragraph.\n\nThird ordinary paragraph.\n\nLast owned body line.";
    private String expectedMarkdown = SOURCE;
    private ClickableSpan firstKeyLink;
    private int firstKeyStart, firstKeyEnd;
    private Instrumentation instrumentation;
    private Context target;
    private MarkdownPresentationTestActivity activity;
    private HistoryScrollView scroll;
    private MarkdownContentView markdown;
    private TextView body;
    private File evidence;
    private Window.Callback previousKeyCallback;
    private boolean keyboardViaBroker = true, armNextDeliveredKey;
    private boolean ownedNonImeWindow;
    private String keyInputPhase = "none";
    private final AtomicBoolean keyGuardArmed = new AtomicBoolean();
    private final AtomicInteger deliveredDowns = new AtomicInteger(), deliveredUps = new AtomicInteger();
    private final JSONArray deliveredKeyEvents = new JSONArray();
    private final JSONArray keyLayers = new JSONArray(), touchModeTransitions = new JSONArray();
    private FrameLayout keyLayerRoot;
    private ViewTreeObserver.OnTouchModeChangeListener touchModeObserver;
    private String caseName = "setup";
    private String originalRendered;
    private int initialScrollY;
    private final AtomicBoolean current = new AtomicBoolean(true);
    private final AtomicInteger superseded = new AtomicInteger();
    private final JSONArray phases = new JSONArray();
    private final JSONObject result = new JSONObject();

    protected boolean requiresDefaultImeOptIn() { return false; }

    @Before public void setup() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        assumeTrue("Owned native controls require the isolated debug application; normal app is not a test host",
            BuildConfig.DEBUG && "com.kongshang.maichat.isolated".equals(target.getPackageName()));
        if (requiresDefaultImeOptIn()) assumeTrue("Default IME keyboard diagnostic requires explicit runDefaultImeKeyboardDiagnostic=true",
            "true".equals(InstrumentationRegistry.getArguments().getString("runDefaultImeKeyboardDiagnostic")));
        assertTrue("Only the owned isolated debug application may host these controls", BuildConfig.DEBUG
            && "com.kongshang.maichat.isolated".equals(target.getPackageName()));
        File external = target.getExternalFilesDir("history-scroll-controls"); assertNotNull(external);
        evidence = new File(external, "owned-history-scroll-" + UUID.randomUUID()); assertTrue(evidence.mkdirs());
        result.put("applicationId", target.getPackageName()).put("versionCode", BuildConfig.VERSION_CODE)
            .put("assertionsPassed", false).put("normalAccountChatClipboardRead", false)
            .put("agentSdkModelUsed", false).put("evidenceDirectory", evidence.getAbsolutePath());
        activity = (MarkdownPresentationTestActivity) instrumentation.startActivitySync(new Intent(target,
            MarkdownPresentationTestActivity.class).putExtra("markdown_fixture", "Owned native scroll control")
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        await("Owned debug window focus", () -> activity.hasWindowFocus(), 15_000);
        onMain(() -> {
            assertOwnedWindow(); MaiChatTheme.configure(activity); MaiChatTypography.configure(activity); MarkdownRenderer.initialize(activity);
            scroll = new HistoryScrollView(activity); scroll.setFillViewport(false);
            LinearLayout column = new LinearLayout(activity); column.setOrientation(LinearLayout.VERTICAL);
            View header = new View(activity); column.addView(header, new LinearLayout.LayoutParams(-1, dp(160)));
            markdown = new MarkdownContentView(activity); column.addView(markdown, new LinearLayout.LayoutParams(-1, -2));
            View tail = new View(activity); column.addView(tail, new LinearLayout.LayoutParams(-1, dp(2400)));
            scroll.addView(column, new ViewGroup.LayoutParams(-1, -2));
            // Observe the owned pre-IME stage without consuming or rewriting a
            // key. Keep the same production body, viewport and movement method.
            keyLayerRoot = new FrameLayout(activity) {
                @Override public boolean dispatchKeyEventPreIme(KeyEvent event) {
                    recordKeyLayer("pre-ime-before", event, null);
                    boolean handled = super.dispatchKeyEventPreIme(event);
                    recordKeyLayer("pre-ime-after", event, handled);
                    return handled;
                }
                @Override public boolean dispatchKeyEvent(KeyEvent event) {
                    recordKeyLayer("view-tree-before", event, null);
                    boolean handled = super.dispatchKeyEvent(event);
                    recordKeyLayer("view-tree-after", event, handled);
                    return handled;
                }
            };
            keyLayerRoot.addView(scroll, new FrameLayout.LayoutParams(-1, -1));
            activity.setContentView(keyLayerRoot);
            touchModeObserver = inTouchMode -> {
                try {
                    touchModeTransitions.put(new JSONObject().put("phase", keyInputPhase)
                        .put("touchMode", inTouchMode).put("uptime", SystemClock.uptimeMillis()));
                } catch (Exception failure) { throw new AssertionError(failure); }
            };
            keyLayerRoot.getViewTreeObserver().addOnTouchModeChangeListener(touchModeObserver);
            MarkdownRenderer.bind(markdown, SOURCE); // Actual shared parser and ordinary body projection.
        });
        await("Real selectable Markdown child/layout", () -> {
            if (markdown.getChildCount() != 1 || !(markdown.getChildAt(0) instanceof TextView)) return false;
            body = (TextView) markdown.getChildAt(0);
            return body.isAttachedToWindow() && body.getLayout() != null && body.getHeight() > dp(90)
                && body.getText().toString().startsWith("Owned selectable first line");
        }, 20_000);
        onMain(() -> {
            assertOwnedWindow();
            assertEquals("The real production Markdown body supplies the preDraw marker", "MarkdownBodyTextView", body.getClass().getSimpleName());
            assertTrue(body.isTextSelectable()); assertTrue(body.getText() instanceof Spannable);
            assertEquals(expectedMarkdown, markdown.getMarkdown()); assertFalse(body.getText().toString().contains("**"));
            assertTrue("The body must fit vertically so SHOW_ON_SCREEN can reveal the whole target", body.getHeight() < scroll.getHeight());
            assertTrue(body.requestFocus()); Selection.setSelection((Spannable) body.getText(), 0, 0);
            originalRendered = body.getText().toString();
        });
        settle(); // Initial native focus/caret reveal completes BEFORE ordinary fixture scrolling.
        onMain(() -> {
            assertFocusedRange(0, 0);
            int firstLineHeight = firstLineLocal().height();
            int offTop = Math.max(firstLineHeight + dp(8), dp(48));
            assertTrue("The body remains partially visible", offTop < body.getHeight());
            // Fixture positioning only: no prepend, restoration or history-generation arithmetic.
            initialScrollY = markdown.getTop() + body.getTop() + offTop;
            scroll.scrollTo(0, initialScrollY);
        });
        settle(); assertInitialOffTop(); record("initial-off-top"); capture("before");
    }

    protected final void runPassiveRemeasureControl() throws Exception {
        caseName = "passive-remeasure"; State before = state();
        onMain(() -> { begin(); remeasureBody(); });
        settle(); State after = state(); record("after-passive-layout"); capture("after");
        assertEquals("Passive reflow must not supersede the reading owner", 0, superseded.get());
        assertNear("Passive viewport", before.scrollY, after.scrollY);
        assertEquals("The real body rectangle stays fixed", before.body, after.body);
        assertEquals("The actual first line stays off top at its original pixel", before.firstLine, after.firstLine);
        assertEquals(before.viewport, after.viewport); onMain(() -> assertFocusedRange(0, 0));
        assertTrue(after.firstLine.bottom < after.viewport.top); passed();
    }

    protected final void runExplicitRectangleControl() throws Exception {
        caseName = "explicit-rectangle"; State before = state(); AtomicBoolean accepted = new AtomicBoolean();
        onMain(() -> { begin(); accepted.set(body.requestRectangleOnScreen(firstLineLocal(), true)); });
        settle(); State after = state(); record("after-explicit-rectangle"); capture("after");
        assertTrue("The actual unmarked rectangle request must scroll its ancestor", accepted.get());
        assertTrue("The real viewport moves toward the offscreen target", after.scrollY < before.scrollY);
        assertLineRevealed(after); onMain(() -> assertFocusedRange(0, 0));
        assertEquals("An explicit request supersedes once", 1, superseded.get()); passed();
    }

    protected final void runSelectionRangeControl() throws Exception {
        caseName = "changed-selection"; State before = state();
        onMain(() -> { begin(); Selection.setSelection((Spannable) body.getText(), 0, 9); remeasureBody(); });
        settle(); State after = state(); record("after-selection-layout"); capture("after");
        onMain(() -> assertFocusedRange(0, 9));
        assertTrue("Native caret/range reveal remains functional", after.scrollY < before.scrollY);
        assertLineRevealed(after);
        assertEquals("A changed actual selection supersedes once", 1, superseded.get()); passed();
    }

    protected final void runDefaultImeKeyboardDiagnostic() throws Exception {
        onMain(() -> assertTrue(WindowManager.LayoutParams.mayUseInputMethod(activity.getWindow().getAttributes().flags)));
        exerciseKeyboard(true);
    }

    protected final void runWindowComponentControl() throws Exception { exerciseKeyboard(false); }

    protected final void runOwnedNonImeBrokerControl() throws Exception {
        final int[] previous = new int[1];
        onMain(() -> {
            assertOwnedWindow(); previous[0] = activity.getWindow().getAttributes().flags;
            assertEquals(0, previous[0] & WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
            // Single-variable counterfactual, owned non-editor window only.
            // Do not change the device IME, touch mode, body or movement method.
            activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
        });
        try {
            settle(); ownedNonImeWindow = true;
            onMain(() -> assertFalse(WindowManager.LayoutParams.mayUseInputMethod(activity.getWindow().getAttributes().flags)));
            exerciseKeyboard(true);
        } finally {
            onMain(() -> activity.getWindow().setFlags(previous[0], WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM));
        }
    }

    private void exerciseKeyboard(boolean viaBroker) throws Exception {
        keyboardViaBroker = viaBroker;
        caseName = ownedNonImeWindow ? "owned-non-ime-system-broker"
            : viaBroker ? "default-ime-window-system-broker-diagnostic" : "public-window-component-dpad-not-broker";
        installKeyDeliveryObserver(); prepareKeyboardLinks(); State before = state();
        deliverOwnedKey("baseline");
        settle(); State baseline = state(); record("unrestricted-native-dpad");
        assertTrue("The unrestricted key must provide an actual navigation control",
            baseline.scrollY != before.scrollY || baseline.start != before.start || baseline.end != before.end);
        ClickableSpan baselineLink = selectedKeyboardLink(baseline);
        assertSame("Unrestricted DOWN selects the real first ClickableSpan", firstKeyLink, baselineLink);
        assertEquals("Native link selection starts at the actual span", firstKeyStart, baseline.start);
        assertEquals("Native link selection ends at the actual span", firstKeyEnd, baseline.end);
        assertTrue("Unrestricted keyboard selection reveals its actual off-top target", baseline.scrollY < before.scrollY);
        assertLineRevealed(baseline);
        resetKeyboardInitial(); State guardedInitial = state();
        assertEquals("The measured key trials begin in the same native key mode", before.inTouchMode, guardedInitial.inTouchMode);
        if (keyboardViaBroker) assertFalse("Both measured key trials use actual native keyboard mode", guardedInitial.inTouchMode);
        assertSame(before.focusView, guardedInitial.focusView); assertEquals(before.body, guardedInitial.body);
        assertEquals(before.firstLine, guardedInitial.firstLine); assertEquals(before.viewport, guardedInitial.viewport);
        result.put("keyboardGuardInitial", guardedInitial.json());
        assertEquals(0, superseded.get());
        onMain(() -> armNextDeliveredKey = true);
        try {
            deliverOwnedKey("guarded"); settle();
        } finally { onMain(() -> { activity.getWindow().setCallback(previousKeyCallback); previousKeyCallback = null; }); }
        State after = state(); record("guarded-real-native-dpad"); capture("after");
        assertTrue("The actual native DOWN entered the guarded owned view tree", keyGuardArmed.get());
        assertSame("Guarded DOWN selects the same actual ClickableSpan", baselineLink, selectedKeyboardLink(after));
        assertLineRevealed(after);
        assertEquals("Same actual key retains native selection start", baseline.start, after.start);
        assertEquals("Same actual key retains native selection end", baseline.end, after.end);
        assertNear("Same actual key retains native viewport navigation", baseline.scrollY, after.scrollY);
        assertNear("Same actual key retains real first-line position", baseline.firstLine.top, after.firstLine.top);
        assertSame("Same actual key retains the same real focused View", baseline.focusView, after.focusView);
        assertEquals("Same actual key retains native focus kind", baseline.focusKind, after.focusKind);
        assertEquals("Same actual key retains native focus source", baseline.focusSource, after.focusSource);
        assertEquals("Same actual key retains native keyboard mode", baseline.inTouchMode, after.inTouchMode);
        assertEquals("Same actual key retains the body's native focus outcome", baseline.focused, after.focused);
        assertEquals("The actual owning viewport is unchanged", baseline.viewport, after.viewport);
        assertEquals("Native navigation preserves the actual source selection", baseline.sourceMarkdown, after.sourceMarkdown);
        onMain(() -> {
            // A real downward key may legitimately focus the viewport after the
            // short body moves offscreen. Preserve that unrestricted outcome;
            // do not re-focus/restore a caret merely to satisfy this control.
            assertSame(baseline.focusView, activity.getCurrentFocus());
            assertTrue(body.isTextSelectable()); assertTrue(body.getText() instanceof Spannable);
            assertEquals(originalRendered, body.getText().toString()); assertEquals(expectedMarkdown, markdown.getMarkdown());
        });
        assertEquals("The actual key supersedes once, including its UP", 1, superseded.get()); passed();
    }

    protected final void runAccessibilityControl() throws Exception {
        caseName = "descendant-accessibility"; State before = state(); AtomicBoolean accepted = new AtomicBoolean();
        onMain(() -> {
            begin(); accepted.set(body.performAccessibilityAction(
                AccessibilityNodeInfo.AccessibilityAction.ACTION_SHOW_ON_SCREEN.getId(), null));
        });
        settle(); State after = state(); record("after-descendant-show-on-screen"); capture("after");
        assertTrue("The actual descendant framework action must be accepted", accepted.get());
        assertTrue("Accessibility intent moves the real viewport", after.scrollY < before.scrollY);
        assertTrue("Actual body top is visible", after.body.top >= after.viewport.top);
        assertTrue("Actual body bottom is visible", after.body.bottom <= after.viewport.bottom);
        assertLineRevealed(after); onMain(() -> assertFocusedRange(0, 0));
        assertEquals("The descendant accessibility reveal supersedes once", 1, superseded.get()); passed();
    }

    private void installKeyDeliveryObserver() {
        onMain(() -> {
            assertOwnedWindow(); previousKeyCallback = activity.getWindow().getCallback();
            Window.Callback delegate = previousKeyCallback;
            Window.Callback observer = (Window.Callback) Proxy.newProxyInstance(getClass().getClassLoader(),
                new Class<?>[]{Window.Callback.class}, (proxy, method, args) -> {
                    JSONObject received = null;
                    if ("dispatchKeyEvent".equals(method.getName()) && args != null && args[0] instanceof KeyEvent) {
                        KeyEvent key = (KeyEvent) args[0];
                        if (key.getKeyCode() == KeyEvent.KEYCODE_DPAD_DOWN) {
                            received = new JSONObject().put("phase", keyInputPhase).put("action", key.getAction())
                                .put("keyCode", key.getKeyCode()).put("source", key.getSource()).put("flags", key.getFlags())
                                .put("eventTime", key.getEventTime()).put("downTime", key.getDownTime())
                                .put("arrivalUptime", SystemClock.uptimeMillis()).put("repeat", key.getRepeatCount())
                                .put("inTouchModeAtArrival", body.isInTouchMode());
                            if (deliveredKeyEvents.length() < 24) deliveredKeyEvents.put(received);
                            if (key.getAction() == KeyEvent.ACTION_DOWN) {
                                deliveredDowns.incrementAndGet();
                                if (armNextDeliveredKey && keyGuardArmed.compareAndSet(false, true)) begin();
                            } else if (key.getAction() == KeyEvent.ACTION_UP) deliveredUps.incrementAndGet();
                        }
                    }
                    try {
                        Object handled = method.invoke(delegate, args);
                        if (received != null) received.put("delegateResult", String.valueOf(handled));
                        return handled;
                    } catch (InvocationTargetException failure) { throw failure.getCause(); }
                });
            activity.getWindow().setCallback(observer);
        });
    }
    private void recordKeyLayer(String layer, KeyEvent event, Boolean handled) {
        if (event.getKeyCode() != KeyEvent.KEYCODE_DPAD_DOWN || keyLayers.length() >= 64) return;
        try {
            JSONObject row = new JSONObject().put("layer", layer).put("phase", keyInputPhase)
                .put("action", event.getAction()).put("eventTime", event.getEventTime())
                .put("source", event.getSource()).put("flags", event.getFlags())
                .put("deviceId", event.getDeviceId()).put("uptime", SystemClock.uptimeMillis())
                .put("touchMode", body != null && body.isInTouchMode());
            if (handled != null) row.put("handled", handled);
            keyLayers.put(row);
        } catch (Exception failure) { throw new AssertionError(failure); }
    }
    private void deliverOwnedKey(String phase) throws Exception {
        requireOwnedInputTarget(); onMain(() -> keyInputPhase = phase);
        int oldDowns = deliveredDowns.get(), oldUps = deliveredUps.get();
        long when = SystemClock.uptimeMillis();
        KeyEvent down = new KeyEvent(when, when, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DPAD_DOWN,
            0, 0, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD);
        KeyEvent up = new KeyEvent(when, when + 1, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_DPAD_DOWN,
            0, 0, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD);
        boolean downAccepted = false, upAccepted = false; Throwable problem = null;
        try {
            if (keyboardViaBroker) downAccepted = instrumentation.getUiAutomation().injectInputEvent(down, true);
            else {
                onMain(() -> { assertOwnedWindow(); activity.getWindow().getCallback().dispatchKeyEvent(down); });
                downAccepted = true; // Component dispatch attempted; not a broker acceptance claim.
            }
        } catch (Throwable failure) { problem = failure; }
        try {
            requireOwnedWindowKeyTarget();
            if (keyboardViaBroker) upAccepted = instrumentation.getUiAutomation().injectInputEvent(up, true);
            else {
                onMain(() -> { assertOwnedWindow(); activity.getWindow().getCallback().dispatchKeyEvent(up); }); upAccepted = true;
            }
        } catch (Throwable failure) { if (problem == null) problem = failure; }
        instrumentation.waitForIdleSync();
        onMain(() -> {
            try {
                InputMethodManager ime = (InputMethodManager) activity.getSystemService(Context.INPUT_METHOD_SERVICE);
                WindowInsets insets = activity.getWindow().getDecorView().getRootWindowInsets();
                result.put(phase + "OwnedImeState", new JSONObject()
                    .put("bodyIsTextEditor", body.onCheckIsTextEditor())
                    .put("bodyImeActive", ime != null && ime.isActive(body))
                    .put("imeVisible", insets != null && insets.isVisible(WindowInsets.Type.ime()))
                    .put("windowMayUseIme", WindowManager.LayoutParams.mayUseInputMethod(activity.getWindow().getAttributes().flags))
                    .put("bodyTouchMode", body.isInTouchMode()));
            } catch (Exception failure) { throw new AssertionError(failure); }
        });
        JSONObject receipt = new JSONObject().put("phase", phase).put("transport", keyboardViaBroker
            ? "UiAutomation.injectInputEvent" : "PUBLIC_WINDOW_COMPONENT_DISPATCH_NOT_BROKER")
            .put("apiDownAccepted", downAccepted).put("apiUpAccepted", upAccepted)
            .put("deliveredDown", deliveredDowns.get() - oldDowns).put("deliveredUp", deliveredUps.get() - oldUps)
            .put("source", InputDevice.SOURCE_KEYBOARD).put("flags", KeyEvent.FLAG_FROM_SYSTEM)
            .put("problem", problem == null ? "" : problem.toString());
        result.put(phase + "KeyDelivery", receipt);
        Bundle status = new Bundle(); status.putString("historyScrollKeyDelivery", receipt.toString()); instrumentation.sendStatus(0, status);
        if (problem != null) throw new AssertionError("Owned key delivery failed before mode/navigation checks", problem);
        assertTrue("Owned key DOWN acceptance is required before checking navigation", downAccepted);
        assertTrue("Owned key UP acceptance is required before checking navigation", upAccepted);
        if (keyboardViaBroker && "mode-prime".equals(phase)) {
            // Android's EarlyPostImeInputStage consumes the navigation DOWN
            // when leaving touch mode establishes focus; UP is still forwarded.
            // This is preparation only. Both measured trials below still require
            // one delivered DOWN/UP pair and real selection/viewport movement.
            await("The accepted priming key must leave touch mode and deliver UP",
                () -> !body.isInTouchMode() && deliveredUps.get() > oldUps, 2_000);
            assertEquals("Exactly one priming UP", 1, deliveredUps.get() - oldUps);
            if (ownedNonImeWindow) assertEquals("Non-IME system driver delivers its priming DOWN", 1, deliveredDowns.get() - oldDowns);
            return;
        }
        await("Owned Window.Callback must actually receive both key actions before mode/navigation checks",
            () -> deliveredDowns.get() > oldDowns && deliveredUps.get() > oldUps, 2_000);
        assertEquals("Exactly one actual delivered DOWN", 1, deliveredDowns.get() - oldDowns);
        assertEquals("Exactly one actual delivered UP", 1, deliveredUps.get() - oldUps);
    }

    // Only the key case changes the document. Other four controls retain SOURCE.
    private void prepareKeyboardLinks() throws Exception {
        expectedMarkdown = KEY_SOURCE;
        onMain(() -> MarkdownRenderer.bind(markdown, expectedMarkdown));
        await("Actual shared-parser linked body", () -> {
            if (markdown.getChildCount() != 1 || !(markdown.getChildAt(0) instanceof TextView)) return false;
            body = (TextView) markdown.getChildAt(0);
            return body.getLayout() != null && body.isAttachedToWindow()
                && body.getText().toString().startsWith("Owned first first line");
        }, 20_000);
        onMain(() -> {
            assertEquals("MarkdownBodyTextView", body.getClass().getSimpleName());
            assertTrue(body.isTextSelectable()); assertTrue(body.getText() instanceof Spannable);
            assertEquals(expectedMarkdown, markdown.getMarkdown());
            assertEquals("Keep the real production movement wrapper; do not install a test movement method",
                "io.noties.markwon.ext.tables.TableAwareMovementMethod", body.getMovementMethod().getClass().getName());
            Spanned styled = (Spanned) body.getText();
            ClickableSpan[] links = styled.getSpans(0, styled.length(), ClickableSpan.class);
            assertEquals("Both named links must come from the real shared projection", 2, links.length);
            firstKeyLink = styled.getSpanStart(links[0]) < styled.getSpanStart(links[1]) ? links[0] : links[1];
            ClickableSpan next = firstKeyLink == links[0] ? links[1] : links[0];
            firstKeyStart = styled.getSpanStart(firstKeyLink); firstKeyEnd = styled.getSpanEnd(firstKeyLink);
            assertEquals("Owned first", styled.subSequence(firstKeyStart, firstKeyEnd).toString());
            assertEquals("Owned next", styled.subSequence(styled.getSpanStart(next), styled.getSpanEnd(next)).toString());
            assertEquals("Initial collapsed caret precedes the first link", 0, firstKeyStart);
            assertTrue(styled.getSpanStart(next) > firstKeyEnd);
            assertEquals("The selected real link stays on the off-top first line", 0, body.getLayout().getLineForOffset(firstKeyEnd - 1));
            assertTrue("Linked body remains revealable", body.getHeight() < scroll.getHeight());
            assertTrue(body.requestFocus()); Selection.setSelection((Spannable) body.getText(), 0, 0);
            originalRendered = body.getText().toString();
        });
        settle();
        onMain(() -> {
            assertFocusedRange(0, 0); int offTop = Math.max(firstLineLocal().height() + dp(8), dp(48));
            assertTrue(offTop < body.getHeight()); initialScrollY = markdown.getTop() + body.getTop() + offTop;
            scroll.scrollTo(0, initialScrollY);
        });
        settle(); assertInitialOffTop(); record("key-links-initial-off-top"); capture("key-links-before");
        // A navigation key may first leave touch mode in ViewRootImpl. Establish
        // the actual keyboard mode with that same owned real key if necessary,
        // then reset only this fixture before either measured key trial.
        // Instrumentation.setInTouchMode is deliberately not used: it is global.
        if (keyboardViaBroker && state().inTouchMode) {
            deliverOwnedKey("mode-prime");
            settle(); record("native-keyboard-mode-entry"); resetKeyboardInitial();
        }
        if (keyboardViaBroker) assertFalse("Actual key mode must be established before the baseline", state().inTouchMode);
        result.put("keyboardKey", "DPAD_DOWN").put("keyboardFirstLinkRange", firstKeyStart + ".." + firstKeyEnd)
            .put("keyboardDocument", expectedMarkdown).put("linkActivationOrNetwork", false);
    }
    private void resetKeyboardInitial() throws Exception {
        onMain(() -> { assertTrue(body.requestFocus()); Selection.setSelection((Spannable) body.getText(), 0, 0); });
        settle(); onMain(() -> scroll.scrollTo(0, initialScrollY)); settle(); assertInitialOffTop();
    }
    private ClickableSpan selectedKeyboardLink(State observed) {
        ClickableSpan[] selected = new ClickableSpan[1];
        onMain(() -> {
            assertTrue("Keyboard must select a nonempty actual link range", observed.start >= 0 && observed.end > observed.start);
            Spanned styled = (Spanned) body.getText();
            ClickableSpan[] spans = styled.getSpans(observed.start, observed.end, ClickableSpan.class);
            assertEquals("The native range selects exactly one real ClickableSpan", 1, spans.length);
            assertEquals(observed.start, styled.getSpanStart(spans[0])); assertEquals(observed.end, styled.getSpanEnd(spans[0]));
            selected[0] = spans[0];
        });
        return selected[0];
    }
    private void begin() { assertOwnedWindow(); assertFocusedRange(0, 0); scroll.beginPassiveLayout(current::get, superseded::incrementAndGet); }
    private void remeasureBody() { body.forceLayout(); body.requestLayout(); markdown.requestLayout(); scroll.requestLayout(); body.invalidate(); }
    private void assertFocusedRange(int start, int end) {
        assertTrue(body.isTextSelectable()); assertTrue(body.isFocused());
        assertSame("The actual body remains the Activity focus", body, activity.getCurrentFocus());
        assertEquals(start, body.getSelectionStart()); assertEquals(end, body.getSelectionEnd());
        assertEquals(originalRendered, body.getText().toString()); assertEquals(expectedMarkdown, markdown.getMarkdown());
    }
    private void assertInitialOffTop() {
        onMain(() -> assertFocusedRange(0, 0)); State initial = state();
        assertNear("Fixture starts at its actual requested viewport", initialScrollY, initial.scrollY);
        assertTrue("The actual first line is already above the viewport", initial.firstLine.bottom < initial.viewport.top);
        assertTrue("The real focused body is still partially visible", initial.body.bottom > initial.viewport.top);
    }
    private static void assertLineRevealed(State observed) {
        assertTrue("Actual first-line top is revealed", observed.firstLine.top >= observed.viewport.top);
        assertTrue("Actual first-line bottom is revealed", observed.firstLine.bottom <= observed.viewport.bottom);
    }
    private static void assertNear(String reason, int expected, int actual) { assertTrue(reason + ": " + expected + " -> " + actual, Math.abs(expected - actual) <= 1); }

    private static final class State {
        int scrollY, start, end;
        boolean focused, selectable, inTouchMode;
        View focusView;
        String focusKind, focusSource, sourceMarkdown;
        Rect body, firstLine, viewport;
        boolean samePosition(State other) {
            return scrollY == other.scrollY && start == other.start && end == other.end && body.equals(other.body)
                && firstLine.equals(other.firstLine) && viewport.equals(other.viewport) && focused == other.focused
                && focusView == other.focusView && inTouchMode == other.inTouchMode && sourceMarkdown.equals(other.sourceMarkdown);
        }
        JSONObject json() throws Exception {
            return new JSONObject().put("scrollY", scrollY).put("selectionStart", start).put("selectionEnd", end)
                .put("focused", focused).put("selectable", selectable).put("bodyBounds", body.toShortString())
                .put("firstLineBounds", firstLine.toShortString()).put("viewportBounds", viewport.toShortString())
                .put("focusKind", focusKind).put("focusSource", focusSource).put("sourceMarkdown", sourceMarkdown).put("inTouchMode", inTouchMode)
                .put("focusViewIdentity", focusView == null ? "none" : Integer.toHexString(System.identityHashCode(focusView)));
        }
    }
    private State state() {
        State observed = new State();
        onMain(() -> {
            observed.scrollY = scroll.getScrollY(); observed.start = body.getSelectionStart(); observed.end = body.getSelectionEnd();
            observed.focusView = activity.getCurrentFocus();
            observed.inTouchMode = body.isInTouchMode();
            observed.focused = body.isFocused() && observed.focusView == body; observed.selectable = body.isTextSelectable();
            observed.focusKind = observed.focusView == null ? "none" : observed.focusView.getClass().getName();
            observed.focusSource = observed.focusView == body ? "owned-markdown-body"
                : observed.focusView == scroll ? "owned-history-viewport" : observed.focusView == null ? "none" : "owned-debug-host";
            observed.sourceMarkdown = markdown.getMarkdown();
            int[] position = new int[2]; body.getLocationOnScreen(position);
            observed.body = new Rect(position[0], position[1], position[0] + body.getWidth(), position[1] + body.getHeight());
            observed.firstLine = firstLineLocal(); observed.firstLine.offset(position[0], position[1]);
            observed.viewport = new Rect(); assertTrue(scroll.getGlobalVisibleRect(observed.viewport));
        });
        return observed;
    }
    private Rect firstLineLocal() {
        Rect line = new Rect(); body.getLayout().getLineBounds(0, line);
        line.offset(body.getTotalPaddingLeft() - body.getScrollX(), body.getTotalPaddingTop() - body.getScrollY()); return line;
    }
    private void settle() throws Exception {
        State previous = null; int stable = 0; long deadline = SystemClock.uptimeMillis() + 5_000;
        while (SystemClock.uptimeMillis() < deadline) {
            drawFrame(); State next = state();
            stable = previous != null && next.samePosition(previous) ? stable + 1 : 0;
            if (stable >= 3) return; previous = next;
        }
        fail("Owned native geometry/focus did not settle within bounded real draws");
    }
    private void drawFrame() throws Exception {
        CountDownLatch drawn = new CountDownLatch(1);
        onMain(() -> {
            ViewTreeObserver observer = scroll.getViewTreeObserver();
            ViewTreeObserver.OnDrawListener[] holder = new ViewTreeObserver.OnDrawListener[1];
            holder[0] = () -> scroll.post(() -> {
                if (observer.isAlive()) observer.removeOnDrawListener(holder[0]); drawn.countDown();
            });
            observer.addOnDrawListener(holder[0]); scroll.postInvalidateOnAnimation();
        });
        assertTrue("A successful actual owned frame must draw", drawn.await(5, TimeUnit.SECONDS)); instrumentation.waitForIdleSync();
    }
    private interface Check { boolean test(); }
    private void await(String description, Check check, long timeout) throws Exception {
        long deadline = SystemClock.uptimeMillis() + timeout;
        while (SystemClock.uptimeMillis() < deadline) {
            AtomicBoolean ready = new AtomicBoolean(); onMain(() -> ready.set(check.test()));
            if (ready.get()) return; SystemClock.sleep(40);
        }
        fail(description);
    }
    private void requireOwnedInputTarget() {
        onMain(() -> { assertOwnedWindow(); assertSame(body, activity.getCurrentFocus()); });
        requireOwnedWindowKeyTarget();
    }
    private void requireOwnedWindowKeyTarget() {
        onMain(this::assertOwnedWindow);
        AccessibilityNodeInfo root = instrumentation.getUiAutomation().getRootInActiveWindow();
        assertNotNull("A real native key requires an active owned window", root);
        try { assertEquals("Do not inject keys into another package", target.getPackageName(), String.valueOf(root.getPackageName())); }
        finally { root.recycle(); } // Only the active package is read, never any node text or account data.
    }
    private void assertOwnedWindow() {
        assertEquals(target.getPackageName(), activity.getPackageName()); assertFalse(activity.isFinishing());
        assertTrue(activity.hasWindowFocus()); assertTrue(activity.getWindow().getDecorView().isAttachedToWindow());
    }
    private void record(String phase) throws Exception { phases.put(state().json().put("phase", phase).put("superseded", superseded.get())); }
    private void passed() throws Exception { result.put("assertionsPassed", true); }
    private void capture(String phase) throws Exception {
        final Bitmap[] pixels = new Bitmap[1]; CountDownLatch done = new CountDownLatch(1); AtomicInteger status = new AtomicInteger(-1);
        onMain(() -> {
            assertOwnedWindow(); View decor = activity.getWindow().getDecorView();
            pixels[0] = Bitmap.createBitmap(decor.getWidth(), decor.getHeight(), Bitmap.Config.ARGB_8888);
            PixelCopy.request(activity.getWindow(), pixels[0], code -> { status.set(code); done.countDown(); }, new Handler(Looper.getMainLooper()));
        });
        try {
            assertTrue("Owned window PixelCopy completes", done.await(5, TimeUnit.SECONDS)); assertEquals(PixelCopy.SUCCESS, status.get());
            try (FileOutputStream output = new FileOutputStream(new File(evidence, phase + ".png"))) {
                assertTrue(pixels[0].compress(Bitmap.CompressFormat.PNG, 100, output));
            }
        } finally { if (pixels[0] != null) pixels[0].recycle(); }
    }
    @After public void cleanup() throws Exception {
        try {
            if (evidence != null) {
                result.put("case", caseName).put("phases", phases).put("supersededAtReport", superseded.get())
                    .put("deliveredKeyEvents", deliveredKeyEvents).put("keyLayers", keyLayers)
                    .put("touchModeTransitions", touchModeTransitions).put("keyboardTransport", keyboardViaBroker
                        ? "UiAutomation native broker (requires delivered receipt)" : "PUBLIC_WINDOW_COMPONENT_NOT_HARDWARE_OR_BROKER")
                    .put("boundary", "Actual isolated Views/native focus/caret/DPAD/accessibility; no prepend/SDK/account/clipboard/Core lifecycle");
                File report = new File(evidence, "result.json");
                try (FileOutputStream output = new FileOutputStream(report)) { output.write(result.toString(2).getBytes(StandardCharsets.UTF_8)); }
                Bundle status = new Bundle(); status.putString("historyScrollEvidence", evidence.getAbsolutePath());
                status.putString("historyScrollReport", report.getAbsolutePath()); instrumentation.sendStatus(0, status);
            }
        } finally {
            current.set(false);
            if (activity != null) onMain(() -> {
                if (keyLayerRoot != null && touchModeObserver != null && keyLayerRoot.getViewTreeObserver().isAlive())
                    keyLayerRoot.getViewTreeObserver().removeOnTouchModeChangeListener(touchModeObserver);
                if (previousKeyCallback != null) activity.getWindow().setCallback(previousKeyCallback);
                activity.finish();
            });
            if (instrumentation != null && activity != null) instrumentation.waitForIdleSync();
        }
    }
    private int dp(int value) { return MaiChatTheme.dp(activity, value); }
    private void onMain(Runnable action) { instrumentation.runOnMainSync(action); }
}
