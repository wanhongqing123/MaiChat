// Actual Android text-engine and clipboard regression. JVM legacy shadows do
// not measure glyph wrapping reliably and are deliberately not used as proof.
package com.kongshang.maichat;

import android.app.Instrumentation;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.os.SystemClock;
import android.text.Selection;
import android.text.Spannable;
import android.view.View;
import android.view.ViewGroup;
import android.view.MotionEvent;
import android.view.ViewTreeObserver;
import android.view.InputDevice;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.TextView;
import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.util.Collections;
import java.io.File;
import java.io.FileOutputStream;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import org.junit.Test;
import org.junit.runner.RunWith;
import static org.junit.Assert.*;

@RunWith(AndroidJUnit4.class)
public class MarkdownViewportInstrumentedTest {
    private static <T extends View> T descendant(View root, Class<T> type) {
        if (type.isInstance(root)) return type.cast(root);
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) root;
            for (int index = 0; index < group.getChildCount(); ++index) {
                T found = descendant(group.getChildAt(index), type);
                if (found != null) return found;
            }
        }
        return null;
    }

    private static HorizontalScrollView codeViewport(View block) {
        HorizontalScrollView viewport = descendant(block, HorizontalScrollView.class);
        assertNotNull("Code retains its own native horizontal viewport", viewport);
        return viewport;
    }

    private static ImageButton copyButton(View root) {
        if (root instanceof ImageButton && android.text.TextUtils.equals("复制代码", root.getContentDescription()))
            return (ImageButton) root;
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) root;
            for (int index = 0; index < group.getChildCount(); ++index) {
                ImageButton found = copyButton(group.getChildAt(index));
                if (found != null) return found;
            }
        }
        return null;
    }

    // Save only this isolated fixture's actual native pixels. User app windows
    // and clipboard contents never enter the evidence image.
    private static void captureFixture(Context context, View view, String name) {
        Bitmap image = Bitmap.createBitmap(view.getWidth(), view.getHeight(), Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(image);
        canvas.drawColor(android.graphics.Color.WHITE);
        view.draw(canvas);
        try (FileOutputStream output = new FileOutputStream(new File(context.getCacheDir(), name))) {
            assertTrue(image.compress(Bitmap.CompressFormat.PNG, 100, output));
        } catch (Exception error) {
            throw new AssertionError("Cannot capture native Markdown fixture", error);
        } finally {
            image.recycle();
        }
    }
    private static void prepare(String source) throws Exception {
        CountDownLatch done = new CountDownLatch(1);
        MarkdownRenderer.prepare(Collections.singletonList(source), () -> true, done::countDown);
        assertTrue("Prepared Markdown delivery", done.await(10, TimeUnit.SECONDS));
    }
    private static void narrowLayout(MarkdownContentView content) {
        content.measure(View.MeasureSpec.makeMeasureSpec(240, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        content.layout(0, 0, content.getMeasuredWidth(), content.getMeasuredHeight());
    }

    private static void scrollCodeToEnd(HorizontalScrollView viewport) {
        // HorizontalScrollView.clamp adds its viewport width to x; MAX_VALUE
        // overflows that sum and can leave a blank viewport in a native test.
        int end = Math.max(0, viewport.getChildAt(0).getWidth() - viewport.getWidth());
        viewport.scrollTo(end, 0);
    }

    private static void awaitFocusedFixture(Instrumentation instrumentation,
            MarkdownPresentationTestActivity activity) throws Exception {
        CountDownLatch ready = new CountDownLatch(1);
        View[] decor = new View[1];
        ViewTreeObserver.OnWindowFocusChangeListener[] focus = new ViewTreeObserver.OnWindowFocusChangeListener[1];
        ViewTreeObserver.OnGlobalLayoutListener[] layout = new ViewTreeObserver.OnGlobalLayoutListener[1];
        instrumentation.runOnMainSync(() -> {
            decor[0] = activity.getWindow().getDecorView();
            Runnable check = () -> {
                if (activity.hasWindowFocus() && activity.content.isLaidOut()
                        && activity.content.getWidth() > 0 && activity.content.getHeight() > 0)
                    ready.countDown();
            };
            focus[0] = hasFocus -> check.run();
            layout[0] = check::run;
            decor[0].getViewTreeObserver().addOnWindowFocusChangeListener(focus[0]);
            decor[0].getViewTreeObserver().addOnGlobalLayoutListener(layout[0]);
            check.run();
        });
        try {
            assertTrue("Owned Markdown window obtains focus and native layout", ready.await(10, TimeUnit.SECONDS));
        } finally {
            instrumentation.runOnMainSync(() -> {
                ViewTreeObserver observer = decor[0].getViewTreeObserver();
                if (observer.isAlive()) {
                    observer.removeOnWindowFocusChangeListener(focus[0]);
                    observer.removeOnGlobalLayoutListener(layout[0]);
                }
            });
        }
    }

    private static void awaitFixtureDraw(Instrumentation instrumentation,
            MarkdownPresentationTestActivity activity) throws Exception {
        CountDownLatch drawn = new CountDownLatch(1);
        ViewTreeObserver.OnPreDrawListener[] listener = new ViewTreeObserver.OnPreDrawListener[1];
        instrumentation.runOnMainSync(() -> {
            View content = activity.content;
            listener[0] = () -> {
                content.getViewTreeObserver().removeOnPreDrawListener(listener[0]);
                drawn.countDown();
                return true;
            };
            content.getViewTreeObserver().addOnPreDrawListener(listener[0]);
            content.invalidate();
        });
        try {
            assertTrue("Native fixture completes a layout/draw after setup", drawn.await(5, TimeUnit.SECONDS));
        } finally {
            instrumentation.runOnMainSync(() -> {
                ViewTreeObserver observer = activity.content.getViewTreeObserver();
                if (observer.isAlive()) observer.removeOnPreDrawListener(listener[0]);
            });
        }
    }

    private static void tapScreen(Instrumentation instrumentation, int x, int y) {
        long downTime = SystemClock.uptimeMillis();
        MotionEvent down = MotionEvent.obtain(downTime, downTime, MotionEvent.ACTION_DOWN, x, y, 0);
        down.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try {
            // Unlike sendPointerSync, this API reports whether system input
            // actually accepted each event. The product handles the real tap.
            assertTrue("System input accepts DOWN",
                instrumentation.getUiAutomation().injectInputEvent(down, true));
            SystemClock.sleep(80);
            MotionEvent up = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), MotionEvent.ACTION_UP, x, y, 0);
            up.setSource(InputDevice.SOURCE_TOUCHSCREEN);
            try {
                assertTrue("System input accepts UP",
                    instrumentation.getUiAutomation().injectInputEvent(up, true));
            }
            finally { up.recycle(); }
        } finally { down.recycle(); }
        instrumentation.waitForIdleSync();
    }

    private static boolean awaitOwnedClipboard(Instrumentation instrumentation,
            MarkdownPresentationTestActivity activity, String expected) {
        long deadline = SystemClock.uptimeMillis() + 2000;
        boolean[] matched = new boolean[1];
        do {
            instrumentation.runOnMainSync(() -> {
                ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                ClipData clip = clipboard.getPrimaryClip();
                matched[0] = clip != null && clip.getItemCount() == 1
                    && expected.contentEquals(clip.getItemAt(0).coerceToText(activity));
            });
            if (matched[0]) return true;
            // View.onTouchEvent posts mPerformClick after ACTION_UP. Observe the
            // clipboard condition rather than assuming input-idle means copied.
            SystemClock.sleep(25);
        } while (SystemClock.uptimeMillis() < deadline);
        return false;
    }

    private static String viewGeometry(View view) {
        int[] screen = new int[2], window = new int[2];
        Rect local = new Rect(), global = new Rect();
        view.getLocationOnScreen(screen); view.getLocationInWindow(window);
        boolean localVisible = view.getLocalVisibleRect(local), globalVisible = view.getGlobalVisibleRect(global);
        return view.getClass().getSimpleName() + " size=" + view.getWidth() + "x" + view.getHeight()
            + " bounds=" + view.getLeft() + "," + view.getTop() + "," + view.getRight() + "," + view.getBottom()
            + " screen=" + screen[0] + "," + screen[1] + " window=" + window[0] + "," + window[1]
            + " localVisible=" + localVisible + ":" + local + " globalVisible=" + globalVisible + ":" + global
            + " shown=" + view.isShown() + " focus=" + view.hasFocus() + " windowFocus=" + view.hasWindowFocus()
            + " clickable=" + view.isClickable() + " enabled=" + view.isEnabled()
            + " focusable=" + view.isFocusable() + " focusableInTouchMode=" + view.isFocusableInTouchMode()
            + " display=" + (view.getDisplay() == null ? -1 : view.getDisplay().getDisplayId());
    }

    @Test public void codeAppendDoesNotRestoreAnOffsetSupersededBeforeLayout() throws Exception {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> MarkdownRenderer.initialize(context));
        String source = "```text\nHEAD_" + String.join("", Collections.nCopies(24, "0123456789"));
        String next = source + "_APPENDED";
        prepare(source);
        prepare(next);
        Intent launch = new Intent(context, MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture", source);
        try (ActivityScenario<MarkdownPresentationTestActivity> scenario = ActivityScenario.launch(launch)) {
            scenario.onActivity(activity -> {
                MarkdownContentView content = activity.content;
                narrowLayout(content);
                HorizontalScrollView viewport = codeViewport(content.getChildAt(0));
                viewport.scrollTo(80, 0);
                assertEquals(80, viewport.getScrollX());
                MarkdownRenderer.bindStreaming(content, next);
                assertSame(viewport, codeViewport(content.getChildAt(0)));
                viewport.scrollTo(180, 0);
                assertEquals(180, viewport.getScrollX());
                narrowLayout(content);
                assertEquals(180, viewport.getScrollX());
            });
        }
    }

    @Test public void narrowCodeScrollsWithoutBodyReflowAndCopiesOriginalWhitespace() throws Exception {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> MarkdownRenderer.initialize(context));
        String code = "    HEAD_" + String.join("", Collections.nCopies(24, "0123456789"))
            + "_TAIL_MARKER\n\n    保留原文空格：┌─┴─┐\n";
        String source = String.join("", Collections.nCopies(16, "普通正文需要正常换行。"))
            + "\n\n```text\n" + code + "```\n\nBody after";
        prepare(source);
        Intent launch = new Intent(context, MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture", source);
        try (ActivityScenario<MarkdownPresentationTestActivity> scenario = ActivityScenario.launch(launch)) {
            HorizontalScrollView[] viewport = new HorizontalScrollView[1];
            TextView[] literal = new TextView[1];
            int[] previousOffset = new int[1];
            scenario.onActivity(activity -> {
                MarkdownContentView content = activity.content;
                narrowLayout(content);
                TextView body = (TextView) content.getChildAt(0);
                assertTrue("Normal body still wraps", body.getLayout().getLineCount() > 1);
                assertTrue(body.getWidth() <= content.getWidth());
                viewport[0] = codeViewport(content.getChildAt(1));
                literal[0] = (TextView) viewport[0].getChildAt(0);
                assertTrue("Code owns overflow", literal[0].getWidth() > viewport[0].getWidth());
                int tail = code.indexOf("TAIL_MARKER");
                assertEquals("A single source line remains one native layout line",
                    literal[0].getLayout().getLineForOffset(4), literal[0].getLayout().getLineForOffset(tail + 10));
                assertEquals(code, literal[0].getText().toString());
                scrollCodeToEnd(viewport[0]);
                previousOffset[0] = viewport[0].getScrollX();
                assertTrue("Tail is accessible through a real local viewport", previousOffset[0] > 0);
                ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                ClipData previous = clipboard.getPrimaryClip();
                try {
                    Selection.setSelection((Spannable) literal[0].getText(), 0, code.length());
                    assertTrue(literal[0].onTextContextMenuItem(android.R.id.copy));
                    assertNotNull(clipboard.getPrimaryClip());
                    assertEquals(code, clipboard.getPrimaryClip().getItemAt(0).coerceToText(activity).toString());
                    Selection.setSelection((Spannable) literal[0].getText(), tail, tail + 11);
                    assertTrue(literal[0].onTextContextMenuItem(android.R.id.copy));
                    assertEquals("TAIL_MARKER", clipboard.getPrimaryClip().getItemAt(0).coerceToText(activity).toString());
                } finally {
                    if (previous != null) clipboard.setPrimaryClip(previous);
                    else if (android.os.Build.VERSION.SDK_INT >= 28) clipboard.clearPrimaryClip();
                }
                Selection.setSelection((Spannable) literal[0].getText(), tail, tail + 11);
            });
            String next = source + "\n\nA new streamed body paragraph.";
            prepare(next);
            scenario.onActivity(activity -> {
                MarkdownRenderer.bindStreaming(activity.content, next);
                narrowLayout(activity.content);
                assertSame(viewport[0], codeViewport(activity.content.getChildAt(1)));
                assertSame(literal[0], viewport[0].getChildAt(0));
                assertEquals(previousOffset[0], viewport[0].getScrollX());
                int tail = code.indexOf("TAIL_MARKER");
                assertEquals(tail, literal[0].getSelectionStart());
                assertEquals(tail + 11, literal[0].getSelectionEnd());
                assertEquals(next, activity.content.getMarkdown());
                captureFixture(activity, activity.content, "markdown-native-viewport.png");
            });
        }
    }

    @Test public void codeCopyActionsStayPinnedAndCopyOnlyCurrentLiteral() throws Exception {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        InstrumentationRegistry.getInstrumentation().runOnMainSync(() -> MarkdownRenderer.initialize(context));
        String first = "    HEAD_" + String.join("", Collections.nCopies(24, "0123456789"))
            + "_TAIL_MARKER\n\n\t保留空格 <tag> &amp;\n";
        String second = "  Second block\n";
        String source = "Body `inline` text.\n\n```text\n" + first
            + "```\n\nBetween blocks.\n\n```\n" + second + "```\n\nBody after.";
        prepare(source);
        Intent launch = new Intent(context, MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture", source);
        try (ActivityScenario<MarkdownPresentationTestActivity> scenario = ActivityScenario.launch(launch)) {
            scenario.onActivity(activity -> {
                MarkdownContentView content = activity.content;
                narrowLayout(content);
                View firstCard = content.getChildAt(1);
                HorizontalScrollView viewport = codeViewport(firstCard);
                TextView literal = (TextView) viewport.getChildAt(0);
                ImageButton copy = copyButton(firstCard);
                assertNotNull("A code block exposes an accessible copy icon", copy);
                assertNull("Inline code is not a copy-button block", copyButton(content.getChildAt(0)));
                assertEquals(first, literal.getText().toString());
                assertTrue(copy.getWidth() > 0 && copy.getHeight() > 0);
                int[] before = new int[2], after = new int[2];
                copy.getLocationInWindow(before);
                scrollCodeToEnd(viewport);
                int offset = viewport.getScrollX();
                assertTrue("Native code text really overflows", offset > 0);
                copy.getLocationInWindow(after);
                assertArrayEquals("Copy remains outside horizontally scrolling content", before, after);
                int anchor = first.indexOf("TAIL_MARKER");
                Selection.setSelection((Spannable) literal.getText(), anchor, anchor + 11);
                ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                // Only this disposable fixture's own clipboard payload is read.
                clipboard.setPrimaryClip(ClipData.newPlainText("owned fixture", "owned baseline"));
                try {
                    assertTrue(copy.performClick());
                    assertNotNull(clipboard.getPrimaryClip());
                    assertEquals(first, clipboard.getPrimaryClip().getItemAt(0).coerceToText(activity).toString());
                    assertEquals(offset, viewport.getScrollX());
                    assertEquals(anchor, literal.getSelectionStart());
                    assertEquals(anchor + 11, literal.getSelectionEnd());
                    ImageButton secondCopy = copyButton(content.getChildAt(3));
                    assertNotNull(secondCopy);
                    assertTrue(secondCopy.performClick());
                    assertEquals(second, clipboard.getPrimaryClip().getItemAt(0).coerceToText(activity).toString());
                    assertEquals(source, content.getMarkdown());
                    assertEquals(offset, viewport.getScrollX());
                    assertEquals(anchor, literal.getSelectionStart());
                    assertEquals(anchor + 11, literal.getSelectionEnd());
                    captureFixture(activity, content, "markdown-native-copy-actions.png");
                } finally {
                    if (android.os.Build.VERSION.SDK_INT >= 28) clipboard.clearPrimaryClip();
                }
            });
        }
    }

    @Test public void realTouchCopiesCodeAtNormalPhoneWidthWithoutMovingItsViewport() throws Exception {
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Context context = instrumentation.getTargetContext();
        instrumentation.runOnMainSync(() -> MarkdownRenderer.initialize(context));
        String code = "    HEAD_" + String.join("", Collections.nCopies(24, "0123456789"))
            + "_TAIL_MARKER\n\n\t原样复制 <tag> &amp;\n";
        String source = "普通正文与行内 `code`。\n\n```text\n" + code
            + "```\n\n下方是另一段代码。\n\n```\n  Other block\n```";
        prepare(source);
        // Directly launch the target-package host, as the native video tests do.
        // ActivityScenario's cross-package bootstrap can trigger an OEM app-start
        // confirmation window over this fixture and swallow real pointer events.
        Intent launch = new Intent(context, MarkdownPresentationTestActivity.class)
            .putExtra("markdown_fixture", source).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        MarkdownPresentationTestActivity activity =
            (MarkdownPresentationTestActivity) instrumentation.startActivitySync(launch);
        try {
            HorizontalScrollView[] viewport = new HorizontalScrollView[1];
            TextView[] literal = new TextView[1];
            ImageButton[] copy = new ImageButton[1];
            int[] touch = new int[2], previousOffset = new int[1];
            int[] receivedTouches = new int[1];
            String[] touchPhase = {"normal"};
            int anchor = code.indexOf("TAIL_MARKER");
            StringBuilder diagnostics = new StringBuilder();
            awaitFocusedFixture(instrumentation, activity);
            instrumentation.runOnMainSync(() -> {
                MarkdownContentView content = activity.content;
                // Keep the Activity's real phone width; the narrow helper would
                // bypass the normal layout and cannot prove this touch target.
                assertTrue(content.getWidth() > 0);
                assertEquals(content.getRootView().getWidth(), content.getWidth());
                View card = content.getChildAt(1);
                viewport[0] = codeViewport(card);
                literal[0] = (TextView) viewport[0].getChildAt(0);
                copy[0] = copyButton(card);
                assertNotNull(copy[0]);
                assertTrue(copy[0].isShown() && copy[0].isEnabled());
                // Diagnostic listener never consumes a gesture and does not
                // replace the product's click callback or dispatch path.
                copy[0].setOnTouchListener((view, event) -> {
                    ++receivedTouches[0];
                    diagnostics.append(touchPhase[0]).append(" touch action=")
                        .append(MotionEvent.actionToString(event.getActionMasked()))
                        .append(" local=").append(event.getX()).append(',').append(event.getY())
                        .append(" raw=").append(event.getRawX()).append(',').append(event.getRawY())
                        .append(" source=").append(event.getSource()).append(" flags=").append(event.getFlags())
                        .append(" pressedBefore=").append(view.isPressed())
                        .append(" windowFocus=").append(view.hasWindowFocus()).append('\n');
                    return false;
                });
                scrollCodeToEnd(viewport[0]);
                previousOffset[0] = viewport[0].getScrollX();
                assertTrue("Owned long code really scrolls at phone width", previousOffset[0] > 0);
                ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                // Never read another application's previous clipboard value.
                clipboard.setPrimaryClip(ClipData.newPlainText("owned fixture", "owned touch baseline"));
            });
            try {
                awaitFixtureDraw(instrumentation, activity);
                instrumentation.waitForIdleSync();
                instrumentation.runOnMainSync(() -> {
                    assertTrue(activity.hasWindowFocus());
                    Rect visible = new Rect();
                    assertTrue(copy[0].getLocalVisibleRect(visible));
                    assertEquals("The whole copy action is reachable", copy[0].getHeight(), visible.height());
                    assertTrue(visible.contains(copy[0].getWidth() / 2, copy[0].getHeight() / 2));
                    copy[0].getLocationOnScreen(touch);
                    touch[0] += copy[0].getWidth() / 2;
                    touch[1] += copy[0].getHeight() / 2;
                    diagnostics.append("normal phase touch=").append(touch[0]).append(',').append(touch[1])
                        .append(" windowFocus=").append(activity.hasWindowFocus())
                        .append(" selection=").append(literal[0].getSelectionStart()).append(':')
                        .append(literal[0].getSelectionEnd()).append('\n');
                    for (View view = copy[0]; view != null; view = view.getParent() instanceof View
                            ? (View) view.getParent() : null)
                        diagnostics.append(viewGeometry(view)).append('\n');
                    diagnostics.append("viewport ").append(viewGeometry(viewport[0]))
                        .append(" scrollX=").append(viewport[0].getScrollX())
                        .append(" childWidth=").append(literal[0].getWidth())
                        .append(" measuredChildWidth=").append(literal[0].getMeasuredWidth())
                        .append(" contentExtent=").append(literal[0].getRight() - viewport[0].getScrollX())
                        .append(" textLayoutWidth=").append(literal[0].getLayout().getWidth())
                        .append(" textLineCount=").append(literal[0].getLineCount()).append('\n');
                    diagnostics.append("literal ").append(viewGeometry(literal[0])).append('\n');
                    captureFixture(activity, activity.content, "markdown-native-copy-real-touch-phone-before.png");
                });
                // The first actual touch tests the normal button without a text
                // selection/action toolbar. A second phase then covers selection.
                tapScreen(instrumentation, touch[0], touch[1]);
                boolean copied = awaitOwnedClipboard(instrumentation, activity, code);
                instrumentation.runOnMainSync(() -> {
                    diagnostics.append("normal copied=").append(copied)
                        .append(" receivedTouches=").append(receivedTouches[0]).append('\n');
                    assertTrue("Injected normal tap copies its exact owned code", copied);
                    ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                    assertNotNull(clipboard.getPrimaryClip());
                    diagnostics.append("normal phase after touch copyPressed=").append(copy[0].isPressed())
                        .append(" focus=").append(activity.hasWindowFocus()).append('\n');
                    assertEquals(code, clipboard.getPrimaryClip().getItemAt(0).coerceToText(activity).toString());
                    assertEquals(previousOffset[0], viewport[0].getScrollX());
                    assertEquals(source, activity.content.getMarkdown());
                    captureFixture(activity, activity.content, "markdown-native-copy-real-touch-phone.png");
                    clipboard.setPrimaryClip(ClipData.newPlainText("owned fixture", "owned selected touch baseline"));
                    Selection.setSelection((Spannable) literal[0].getText(), anchor, anchor + 11);
                    touchPhase[0] = "selected";
                });
                awaitFixtureDraw(instrumentation, activity);
                awaitFocusedFixture(instrumentation, activity);
                instrumentation.waitForIdleSync();
                instrumentation.runOnMainSync(() -> {
                    copy[0].getLocationOnScreen(touch);
                    touch[0] += copy[0].getWidth() / 2;
                    touch[1] += copy[0].getHeight() / 2;
                    diagnostics.append("selected phase touch=").append(touch[0]).append(',').append(touch[1])
                        .append(" selection=").append(literal[0].getSelectionStart()).append(':')
                        .append(literal[0].getSelectionEnd()).append('\n')
                        .append(viewGeometry(copy[0])).append('\n');
                    captureFixture(activity, activity.content, "markdown-native-copy-real-touch-selection-before.png");
                });
                tapScreen(instrumentation, touch[0], touch[1]);
                boolean selectedCopied = awaitOwnedClipboard(instrumentation, activity, code);
                instrumentation.runOnMainSync(() -> {
                    diagnostics.append("selected copied=").append(selectedCopied)
                        .append(" receivedTouches=").append(receivedTouches[0]).append('\n');
                    assertTrue("Injected selection-state tap copies its exact owned code", selectedCopied);
                    ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                    assertNotNull(clipboard.getPrimaryClip());
                    assertEquals(code, clipboard.getPrimaryClip().getItemAt(0).coerceToText(activity).toString());
                    assertEquals(previousOffset[0], viewport[0].getScrollX());
                    assertEquals(anchor, literal[0].getSelectionStart());
                    assertEquals(anchor + 11, literal[0].getSelectionEnd());
                    assertEquals(source, activity.content.getMarkdown());
                    captureFixture(activity, activity.content, "markdown-native-copy-real-touch-selection.png");
                });
            } finally {
                instrumentation.runOnMainSync(() -> {
                    // Keep diagnostic geometry even when an injected event was
                    // swallowed, so test setup and product hit testing can be distinguished.
                    try (FileOutputStream output = new FileOutputStream(
                            new File(activity.getCacheDir(), "markdown-native-copy-real-touch-geometry.txt"))) {
                        output.write(diagnostics.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
                    } catch (Exception error) { throw new AssertionError("Cannot save owned touch geometry", error); }
                    ClipboardManager clipboard = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
                    if (android.os.Build.VERSION.SDK_INT >= 28) clipboard.clearPrimaryClip();
                });
            }
        } finally {
            instrumentation.runOnMainSync(activity::finish);
            instrumentation.waitForIdleSync();
        }
    }
}
