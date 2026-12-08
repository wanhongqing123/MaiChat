// Owned native production-renderer regression. No account, provider, network or external navigation.
// Save all observed text/spans and actual fixture pixels before asserting the shared Markdown rules.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Instrumentation;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.Spanned;
import android.text.TextPaint;
import android.text.style.URLSpan;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.HorizontalScrollView;
import android.widget.TextView;
import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import io.noties.markwon.core.spans.CodeSpan;
import io.noties.markwon.core.spans.CodeBlockSpan;
import io.noties.markwon.core.spans.HeadingSpan;
import io.noties.markwon.core.spans.BlockQuoteSpan;
import io.noties.markwon.core.spans.StrongEmphasisSpan;
import io.noties.markwon.ext.tables.TableRowSpan;
import io.noties.markwon.ext.tasklist.TaskListSpan;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class MarkdownSharedRulesInstrumentedTest {
    private static final String CJK = "- **软解：**强制关闭 NV12 上传优化。\n"
        + "- **硬解 NT：**保留补 `RENDER_TARGET` 标志的候选改动。\n"
        + "- **部署：**强制采用同一规则😀𠀀\n- **Label:**紧接中文\n- **C++：**接口";
    private static final String LINKS = "[命名链接😀](https://example.invalid/named?a=1&amp;b=2) 与 https://example.invalid/bare";
    private static final String CODE = "\t  <br> &amp; 😀𠀀\n\n    保留\t空格\n";
    private static final String STRUCTURE = "# Owned heading\n\n4. ordered\n   - nested **软解：**强制\n\n"
        + "- [x] complete\n- [ ] pending\n\n> owned quote\n\n"
        + "body<br>line \\<br> &lt;br&gt; `literal &amp;`\n\n"
        + "| A | B |\n|:---|---:|\n| first<br>second | **yes** |\n\n```cpp\r\n"
        + CODE.replace("\n", "\r\n") + "```";

    private static final class NavigationCapture extends ContextWrapper {
        Intent opened;
        NavigationCapture(Context base) { super(base); }
        @Override public void startActivity(Intent intent) { opened = intent; }
        @Override public void startActivity(Intent intent, Bundle options) { opened = intent; }
    }

    @Test public void cjkStrongClosersUseSharedRulesWithoutRewritingOriginalSource() throws Exception {
        checkFixture("cjk-strong", CJK, (content, failures, observations, context) -> {
            Spanned rendered = (Spanned) content.getText();
            String text = rendered.toString();
            require(failures, !text.contains("**"), "CJK-adjacent strong markers remain visible: " + text);
            require(failures, text.contains("软解：强制关闭 NV12 上传优化。"), "Exact reported soft-decode line changed");
            require(failures, text.contains("硬解 NT：保留补 \u00a0RENDER_TARGET\u00a0 标志的候选改动。"),
                "Exact reported hardware-decode line/code decoration changed");
            require(failures, text.contains("部署：强制采用同一规则😀𠀀"), "CJK/supplementary text changed");
            for (String expected : new String[]{"软解：", "硬解 NT：", "部署：", "Label:", "C++："}) {
                int start = text.indexOf(expected);
                boolean strong = false;
                if (start >= 0) for (StrongEmphasisSpan span : rendered.getSpans(start, start + expected.length(), StrongEmphasisSpan.class))
                    strong |= rendered.getSpanStart(span) <= start && rendered.getSpanEnd(span) >= start + expected.length();
                require(failures, strong, "Missing strong span over shared-rule label: " + expected);
            }
            int codeStart = text.indexOf("RENDER_TARGET");
            boolean inlineCode = false;
            if (codeStart >= 0) for (CodeSpan span : rendered.getSpans(codeStart,
                    codeStart + "RENDER_TARGET".length(), CodeSpan.class))
                inlineCode |= rendered.getSpanStart(span) <= codeStart
                    && rendered.getSpanEnd(span) >= codeStart + "RENDER_TARGET".length();
            require(failures, inlineCode && !text.contains("`RENDER_TARGET`"), "Reported inline-code literal/style must remain intact");
            require(failures, CJK.equals(content.getMarkdown()), "Original Markdown source must remain byte-for-byte equivalent in Java");
        });
    }

    @Test public void namedAndBareLinksAreClickableBlueWithoutUnderlinesInBothPalettes() throws Exception {
        checkFixture("links", LINKS, (content, failures, observations, context) -> {
            Spanned rendered = (Spanned) content.getText();
            URLSpan[] links = rendered.getSpans(0, rendered.length(), URLSpan.class);
            require(failures, links.length == 2, "Named and bare URLs must both be clickable; found " + links.length);
            JSONArray states = new JSONArray();
            int expectedColor = MaiChatTheme.isDark() ? 0xff66b3ff : 0xff0066cc;
            boolean named = false, bare = false;
            for (URLSpan link : links) {
                String label = rendered.subSequence(rendered.getSpanStart(link), rendered.getSpanEnd(link)).toString();
                String expectedHref;
                if (label.equals("命名链接😀")) {
                    expectedHref = "https://example.invalid/named?a=1&b=2"; named = true;
                } else {
                    require(failures, label.equals("https://example.invalid/bare"), "Unexpected link label: " + label);
                    expectedHref = "https://example.invalid/bare"; bare = true;
                }
                require(failures, expectedHref.equals(link.getURL()), "Link target belongs to a different label");
                TextPaint paint = new TextPaint();
                paint.linkColor = expectedColor;
                paint.setColor(MaiChatTheme.TEXT);
                paint.setUnderlineText(true);
                link.updateDrawState(paint);
                NavigationCapture capture = new NavigationCapture(context);
                link.onClick(new TextView(capture));
                states.put(new JSONObject().put("href", link.getURL()).put("color", paint.getColor())
                    .put("underlined", paint.isUnderlineText())
                    .put("clickedUri", capture.opened == null || capture.opened.getData() == null
                        ? JSONObject.NULL : capture.opened.getData().toString()));
                require(failures, paint.getColor() == expectedColor,
                    "Link color must match shared palette for " + link.getURL());
                require(failures, !paint.isUnderlineText(), "Link must not be underlined: " + link.getURL());
                require(failures, capture.opened != null && Intent.ACTION_VIEW.equals(capture.opened.getAction())
                    && capture.opened.getData() != null && link.getURL().equals(capture.opened.getData().toString()),
                    "Production link click must resolve its URI without launching an external Activity");
            }
            require(failures, named && bare, "Both link kinds must retain their own targets");
            require(failures, rendered.toString().contains("命名链接😀"), "Named link supplementary label changed");
            require(failures, LINKS.equals(content.getMarkdown()), "Link source must remain unchanged");
            observations.put("linkDrawAndClick", states);
        });
    }

    @Test public void sharedNativeBlocksPreserveCodeTablesNestedListsTasksAndHtmlBoundaries() throws Exception {
        checkFixture("structured-blocks", STRUCTURE, (content, failures, observations, context) -> {
            Spanned rendered = (Spanned) content.getText();
            String text = rendered.toString();
            require(failures, STRUCTURE.equals(content.getMarkdown()), "Original CRLF/fence/escape source changed");
            require(failures, text.contains("nested 软解：强制") && !text.contains("**软解：**"), "Nested CJK strong label lost");
            require(failures, rendered.getSpans(0, rendered.length(), HeadingSpan.class).length == 1, "Heading style lost");
            require(failures, rendered.getSpans(0, rendered.length(), BlockQuoteSpan.class).length == 1, "Quote style lost");
            require(failures, rendered.getSpans(0, rendered.length(), TaskListSpan.class).length == 2, "Task checked/unchecked markers lost");
            require(failures, rendered.getSpans(0, rendered.length(), CodeBlockSpan.class).length == 1, "Actual fenced block not retained");
            require(failures, text.contains("body\nline <br> <br> \u00a0literal &amp;\u00a0"),
                "HTML br, escaped/entity tags or inline code were reparsed");
            HorizontalScrollView viewport = descendant(content, HorizontalScrollView.class);
            require(failures, viewport != null && viewport.getChildCount() == 1
                && CODE.contentEquals(((TextView) viewport.getChildAt(0)).getText()), "Code literal lost tabs, blank lines or supplementary characters");
            TableRowSpan[] rows = rendered.getSpans(0, rendered.length(), TableRowSpan.class);
            require(failures, rows.length == 2, "Table header/body row projection lost");
            JSONArray tables = new JSONArray();
            Field cells = TableRowSpan.class.getDeclaredField("cells"); cells.setAccessible(true);
            for (TableRowSpan row : rows) {
                JSONArray entries = new JSONArray();
                for (Object value : (List<?>) cells.get(row)) {
                    TableRowSpan.Cell cell = (TableRowSpan.Cell) value;
                    entries.put(new JSONObject().put("text", cell.text().toString()).put("alignment", cell.alignment()));
                }
                tables.put(entries);
            }
            require(failures, tables.toString().contains("first\\nsecond"), "Table cell HTML line break lost");
            observations.put("tableCells", tables);
        });
    }

    @Test public void nativeEventCopiesPreserveUtf8AndSurviveLaterParses() {
        assertTrue(BuildConfig.APPLICATION_ID.endsWith(".isolated"));
        String source = "😀𠀀 **软解：**强制 [命名😀](https://example.invalid/😀?a=1&amp;b=2) \u0000";
        MaiNativeMarkdown.Event[] original = MaiNativeMarkdown.parse(source, false);
        StringBuilder text = new StringBuilder();
        String href = null;
        boolean strong = false;
        MaiNativeMarkdown.Event retained = null;
        for (MaiNativeMarkdown.Event event : original) if (event.kind == MaiNativeMarkdown.TEXT) {
            if (retained == null && !event.text.isEmpty()) retained = event;
            text.append(event.text);
            if (event.link) href = event.href;
            if ((event.styles & MaiNativeMarkdown.STRONG) != 0 && event.text.contains("软解：")) strong = true;
        }
        assertTrue(text.toString(), text.toString().contains("😀𠀀 软解：强制 命名😀 �"));
        assertTrue(strong);
        assertEquals("https://example.invalid/😀?a=1&b=2", href);
        assertNotNull(retained);
        String firstText = retained.text;
        String many = String.join("", Collections.nCopies(2500, "**字😀：**中 "));
        assertTrue("JNI local references are bounded independently of event count", MaiNativeMarkdown.parse(many, false).length > 2500);
        assertEquals(firstText, retained.text);
        assertTrue(retained.text.contains("😀𠀀"));
        try { MaiNativeMarkdown.parse("\ud800", false); fail("Malformed UTF16 must be rejected"); }
        catch (IllegalArgumentException expected) { assertTrue(expected.getMessage().contains("UTF-16")); }
        assertTrue(MaiNativeMarkdown.parse("valid 😀 after failure", false).length > 0);
    }

    private interface Inspect {
        void run(MarkdownContentView content, List<String> failures, JSONObject observations, Context context) throws Exception;
    }

    private static void checkFixture(String name, String source, Inspect inspect) throws Exception {
        assertTrue("Native Markdown acceptance requires the isolated application ID", BuildConfig.APPLICATION_ID.endsWith(".isolated"));
        Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        Context target = instrumentation.getTargetContext();
        File root = target.getExternalFilesDir("markdown-shared-rules");
        assertNotNull(root);
        File evidence = new File(root, name + "-" + UUID.randomUUID());
        assertTrue(evidence.mkdirs());
        JSONArray palettes = new JSONArray();
        List<String> failures = new ArrayList<>();
        try {
            for (boolean night : new boolean[]{false, true}) {
                Configuration configuration = new Configuration(target.getResources().getConfiguration());
                configuration.uiMode = (configuration.uiMode & ~Configuration.UI_MODE_NIGHT_MASK)
                    | (night ? Configuration.UI_MODE_NIGHT_YES : Configuration.UI_MODE_NIGHT_NO);
                Context paletteContext = target.createConfigurationContext(configuration);
                instrumentation.runOnMainSync(() -> {
                    MaiChatTheme.configure(paletteContext);
                    MarkdownRenderer.initialize(paletteContext);
                });
                CountDownLatch ready = new CountDownLatch(1);
                MarkdownRenderer.prepare(Collections.singletonList(source), () -> true, ready::countDown);
                assertTrue("Owned source is prepared off the UI thread", ready.await(10, TimeUnit.SECONDS));
                Intent launch = new Intent(target, MarkdownPresentationTestActivity.class).putExtra("markdown_fixture", source);
                try (ActivityScenario<MarkdownPresentationTestActivity> scenario = ActivityScenario.launch(launch)) {
                    awaitLaidOut(scenario);
                    JSONObject observed = new JSONObject().put("night", night).put("source", source);
                    scenario.onActivity(activity -> {
                        try {
                            // The existing Canvas image keeps its original transparent
                            // backing for RED comparison. The actual Window uses the palette.
                            activity.getWindow().setBackgroundDrawable(new ColorDrawable(MaiChatTheme.PAGE));
                            MarkdownContentView content = activity.content;
                            Spanned rendered = (Spanned) content.getText();
                            observed.put("rendered", rendered.toString()).put("spans", spans(rendered));
                            File png = new File(evidence, night ? "dark.png" : "light.png");
                            Bitmap image = Bitmap.createBitmap(content.getWidth(), content.getHeight(), Bitmap.Config.ARGB_8888);
                            try {
                                content.draw(new Canvas(image));
                                try (FileOutputStream output = new FileOutputStream(png)) {
                                    if (!image.compress(Bitmap.CompressFormat.PNG, 100, output)) throw new IllegalStateException("Cannot save native fixture pixels");
                                }
                            } finally { image.recycle(); }
                            observed.put("screenshot", png.getAbsolutePath());
                            inspect.run(content, failures, observed, activity);
                        } catch (Exception error) { throw new AssertionError(error); }
                    });
                    File composed = new File(evidence, night ? "dark-composed.png" : "light-composed.png");
                    captureOwnedWindow(instrumentation, scenario, source, composed, target.getPackageName());
                    observed.put("composedScreenshot", composed.getAbsolutePath());
                    palettes.put(observed);
                }
            }
            File report = new File(evidence, "observations.json");
            JSONObject result = new JSONObject().put("fixture", name).put("palettes", palettes)
                .put("failures", new JSONArray(failures));
            try (FileOutputStream output = new FileOutputStream(report)) {
                output.write(result.toString(2).getBytes(StandardCharsets.UTF_8));
            }
            Bundle status = new Bundle();
            status.putString("markdownSharedRulesObservations", report.getAbsolutePath());
            status.putString("markdownSharedRulesEvidenceDirectory", evidence.getAbsolutePath());
            instrumentation.sendStatus(0, status);
            assertTrue("Native Markdown evidence: " + report + "\n" + String.join("\n", failures), failures.isEmpty());
        } finally {
            instrumentation.runOnMainSync(() -> {
                MaiChatTheme.configure(target);
                MarkdownRenderer.initialize(target);
            });
        }
    }

    private static JSONArray spans(Spanned text) throws Exception {
        JSONArray spans = new JSONArray();
        for (Object span : text.getSpans(0, text.length(), Object.class)) spans.put(new JSONObject()
            .put("type", span.getClass().getName()).put("start", text.getSpanStart(span)).put("end", text.getSpanEnd(span)));
        return spans;
    }
    private static void require(List<String> failures, boolean condition, String label) {
        if (!condition) failures.add((MaiChatTheme.isDark() ? "dark: " : "light: ") + label);
    }
    private static <T extends View> T descendant(View view, Class<T> type) {
        if (type.isInstance(view)) return type.cast(view);
        if (view instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) view).getChildCount(); ++index) {
            T found = descendant(((ViewGroup) view).getChildAt(index), type); if (found != null) return found;
        }
        return null;
    }
    private static boolean activePackage(Instrumentation instrumentation, String expected) {
        AccessibilityNodeInfo root = instrumentation.getUiAutomation().getRootInActiveWindow();
        if (root == null) return false;
        try { return expected.contentEquals(root.getPackageName() == null ? "" : root.getPackageName()); }
        finally { root.recycle(); }
    }
    private static void captureOwnedWindow(Instrumentation instrumentation,
            ActivityScenario<MarkdownPresentationTestActivity> scenario, String source, File destination,
            String expectedPackage) throws Exception {
        CountDownLatch drawn = new CountDownLatch(1);
        ViewTreeObserver.OnPreDrawListener[] listener = new ViewTreeObserver.OnPreDrawListener[1];
        scenario.onActivity(activity -> {
            listener[0] = () -> {
                activity.content.getViewTreeObserver().removeOnPreDrawListener(listener[0]);
                drawn.countDown(); return true;
            };
            activity.content.getViewTreeObserver().addOnPreDrawListener(listener[0]);
            activity.content.invalidate();
        });
        try { assertTrue("Owned fixture draws its current palette before composition capture", drawn.await(5, TimeUnit.SECONDS)); }
        finally {
            scenario.onActivity(activity -> {
                ViewTreeObserver observer = activity.content.getViewTreeObserver();
                if (observer.isAlive()) observer.removeOnPreDrawListener(listener[0]);
            });
        }
        long deadline = SystemClock.uptimeMillis() + 8000;
        boolean[] owned = {false};
        while (SystemClock.uptimeMillis() < deadline) {
            scenario.onActivity(activity -> owned[0] = activity.hasWindowFocus()
                && activity.content.isAttachedToWindow() && source.equals(activity.content.getMarkdown()));
            if (owned[0] && activePackage(instrumentation, expectedPackage)) {
                Bitmap screenshot = instrumentation.getUiAutomation().takeScreenshot();
                if (screenshot != null) {
                    try {
                        scenario.onActivity(activity -> owned[0] = activity.hasWindowFocus()
                            && activity.content.isAttachedToWindow() && source.equals(activity.content.getMarkdown()));
                        if (owned[0] && activePackage(instrumentation, expectedPackage)) {
                            try (FileOutputStream output = new FileOutputStream(destination)) {
                                assertTrue(screenshot.compress(Bitmap.CompressFormat.PNG, 100, output));
                            }
                            return;
                        }
                    } finally { screenshot.recycle(); }
                }
            }
            SystemClock.sleep(50);
        }
        throw new AssertionError("No focused, attached, owned-source isolated window; no unrelated screenshot retained");
    }
    private static void awaitLaidOut(ActivityScenario<MarkdownPresentationTestActivity> scenario) {
        long deadline = SystemClock.uptimeMillis() + 8000;
        boolean[] ready = {false};
        do {
            scenario.onActivity(activity -> ready[0] = activity.content.getWidth() > 0
                && activity.content.getHeight() > 0 && activity.content.getText().length() > 0);
            if (ready[0]) return;
            SystemClock.sleep(30);
        } while (SystemClock.uptimeMillis() < deadline);
        throw new AssertionError("Owned Markdown fixture did not lay out its prepared content");
    }
}
