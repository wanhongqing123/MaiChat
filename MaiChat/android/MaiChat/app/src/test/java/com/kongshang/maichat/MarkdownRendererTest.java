// JVM tests begin with explicit shared-parser events. Actual source semantics
// run through JNI in MarkdownSharedRulesInstrumentedTest, with no parser fallback.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.res.Configuration;
import android.text.Selection;
import android.text.Spannable;
import android.text.Spanned;
import android.text.TextPaint;
import android.text.style.URLSpan;
import android.view.View;
import android.view.ViewGroup;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.TextView;
import androidx.test.core.app.ApplicationProvider;
import io.noties.markwon.core.spans.CodeSpan;
import io.noties.markwon.core.spans.StrongEmphasisSpan;
import io.noties.markwon.ext.tasklist.TaskListItem;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.commonmark.ext.gfm.tables.TableCell;
import org.commonmark.node.*;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public class MarkdownRendererTest {
    private static MaiNativeMarkdown.Event enter(int block) { return event(1, block, 0, 0, 0, 0, "", ""); }
    private static MaiNativeMarkdown.Event leave(int block) { return event(2, block, 0, 0, 0, 0, "", ""); }
    private static MaiNativeMarkdown.Event text(String text, int styles, String href) {
        return new MaiNativeMarkdown.Event(3, 0, 0, 0, 0, 0, 0, styles, href != null, text, href == null ? "" : href, "");
    }
    private static MaiNativeMarkdown.Event event(int kind, int block, int task, int start, int tight, int align, String text, String language) {
        return new MaiNativeMarkdown.Event(kind, block, task, 0, start, tight, align, 0, false, text, "", language);
    }
    private static MaiNativeMarkdown.Event[] document(MaiNativeMarkdown.Event... body) {
        List<MaiNativeMarkdown.Event> result = new ArrayList<>(); result.add(enter(8));
        result.addAll(Arrays.asList(body)); result.add(leave(8)); return result.toArray(new MaiNativeMarkdown.Event[0]);
    }
    private static Context initialize() {
        Context context = ApplicationProvider.getApplicationContext();
        MaiChatTheme.configure(context); MarkdownRenderer.initialize(context); return context;
    }
    private static <T extends View> T descendant(View root, Class<T> type) {
        if (type.isInstance(root)) return type.cast(root);
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); ++index) {
            T found = descendant(((ViewGroup) root).getChildAt(index), type); if (found != null) return found;
        }
        return null;
    }
    private static <T extends Node> T node(Node root, Class<T> type) {
        if (type.isInstance(root)) return type.cast(root);
        for (Node child = root.getFirstChild(); child != null; child = child.getNext()) {
            T found = node(child, type); if (found != null) return found;
        }
        return null;
    }

    @Test public void projectionUsesStyleBitsWithoutParsingLiteralTextAgain() {
        initialize();
        Spanned result = MarkdownRenderer.project(document(enter(1), text("部署：", 1, null),
            text("强制😀𠀀 **literal** <br>", 0, null), text("&amp; \\t", 4, null), leave(1)));
        assertEquals("部署：强制😀𠀀 **literal** <br>\u00a0&amp; \\t\u00a0", result.toString());
        StrongEmphasisSpan[] strong = result.getSpans(0, 3, StrongEmphasisSpan.class);
        assertEquals(1, strong.length); assertEquals(0, result.getSpanStart(strong[0])); assertEquals(3, result.getSpanEnd(strong[0]));
        assertEquals(1, result.getSpans(0, result.length(), CodeSpan.class).length);
    }

    @Test public void timestampFollowsTheFinalTableOrListWithoutSharingItsLine() {
        initialize();
        MaiNativeMarkdown.Event[][] docs = {
            document(event(1, 5, 0, 0, 0, 0, "", "java"), text("int answer = 42;\n", 4, null), leave(5)),
            document(enter(11), enter(12), enter(14), enter(15), text("项目", 0, null), leave(15),
                enter(15), text("结果", 0, null), leave(15), leave(14), leave(12),
                enter(13), enter(14), enter(6), text("长文本", 0, null), leave(6),
                enter(6), text("完整第二列", 0, null), leave(6), leave(14), leave(13), leave(11)),
            document(event(1, 10, 0, 1, 1, 0, "", ""), enter(3), enter(1), text("末项", 0, null), leave(1), leave(3), leave(10)),
            document(enter(9), enter(3), enter(1), text("末项", 0, null), leave(1), leave(3), leave(9))
        };
        for (MaiNativeMarkdown.Event[] doc : docs) {
            android.text.SpannableStringBuilder body = new android.text.SpannableStringBuilder(MarkdownRenderer.project(doc));
            MarkdownRenderer.appendTimestamp(body, 1000);
            assertTrue(body.toString(), body.toString().contains("\n· "));
        }
        android.text.SpannableStringBuilder paragraph = new android.text.SpannableStringBuilder("正常段落");
        MarkdownRenderer.appendTimestamp(paragraph, 1000);
        assertTrue(paragraph.toString().startsWith("正常段落  · "));
    }

    @Test public void eventProjectionKeepsListTaskTableAndCodeMetadata() {
        String literal = "\t  😀𠀀 &amp; <br>\n";
        Document result = MaiMarkdownProjection.document(document(event(1, 10, 0, 4, 1, 0, "", ""),
            event(1, 3, 2, 0, 0, 0, "", ""), text("done", 0, null), leave(3), leave(10),
            enter(11), enter(12), enter(14), event(1, 15, 0, 0, 0, 3, "", ""), text("head", 0, null),
            leave(15), leave(14), leave(12), leave(11), event(1, 5, 0, 0, 0, 0, "", "cpp"),
            text(literal, 4, null), leave(5)));
        assertEquals(4, node(result, OrderedList.class).getStartNumber()); assertTrue(node(result, OrderedList.class).isTight());
        assertTrue(node(result, TaskListItem.class).isDone()); assertTrue(node(result, TableCell.class).isHeader());
        assertEquals(TableCell.Alignment.RIGHT, node(result, TableCell.class).getAlignment());
        assertEquals("cpp", node(result, FencedCodeBlock.class).getInfo()); assertEquals(literal, node(result, FencedCodeBlock.class).getLiteral());
    }

    @Test public void partialEventTransactionsAreRejected() {
        try {
            MaiMarkdownProjection.document(new MaiNativeMarkdown.Event[]{enter(8), enter(1)});
            fail("Partial transaction must not be displayed");
        } catch (IllegalArgumentException expected) { assertTrue(expected.getMessage().contains("Incomplete")); }
    }

    @Test public void projectedLinksKeepDestinationsAndBothPalettesWithoutUnderlining() {
        Context base = initialize();
        try {
            for (boolean dark : new boolean[]{false, true}) {
                Configuration config = new Configuration(base.getResources().getConfiguration());
                config.uiMode = (config.uiMode & ~Configuration.UI_MODE_NIGHT_MASK)
                    | (dark ? Configuration.UI_MODE_NIGHT_YES : Configuration.UI_MODE_NIGHT_NO);
                Context context = base.createConfigurationContext(config); MaiChatTheme.configure(context); MarkdownRenderer.initialize(context);
                Spanned result = MarkdownRenderer.project(document(enter(1), text("命名😀", 0, "https://example.invalid/a?x=1&y=2"),
                    text(" https://example.invalid/b", 0, "https://example.invalid/b"), leave(1)));
                URLSpan[] links = result.getSpans(0, result.length(), URLSpan.class); assertEquals(2, links.length);
                boolean named = false, bare = false;
                for (URLSpan link : links) {
                    // Spannable returns spans by priority/insertion order, not
                    // their visual position. Bind each target to its own text.
                    String shown = result.subSequence(result.getSpanStart(link), result.getSpanEnd(link)).toString();
                    if (shown.equals("命名😀")) {
                        assertEquals("https://example.invalid/a?x=1&y=2", link.getURL()); named = true;
                    } else {
                        assertEquals(" https://example.invalid/b", shown);
                        assertEquals("https://example.invalid/b", link.getURL()); bare = true;
                    }
                    TextPaint paint = new TextPaint(); paint.setUnderlineText(true); link.updateDrawState(paint);
                    assertFalse(paint.isUnderlineText()); assertEquals(dark ? 0xff66b3ff : 0xff0066cc, paint.getColor());
                }
                assertTrue(named && bare);
            }
        } finally { MaiChatTheme.configure(base); MarkdownRenderer.initialize(base); }
    }

    private static Spanned codePresentation(String literal) {
        return MarkdownRenderer.project(document(enter(1), text("Owned body", 0, null), leave(1),
            enter(5), text(literal, 4, null), leave(5)));
    }
    private static void layout(MarkdownContentView content) {
        content.measure(View.MeasureSpec.makeMeasureSpec(240, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        content.layout(0, 0, content.getMeasuredWidth(), content.getMeasuredHeight());
    }

    @Test public void projectedCodeRetainsLiteralCopyViewportAndSelectionAcrossUpdates() {
        Context context = initialize(); MarkdownContentView content = new MarkdownContentView(context);
        String first = "\t  HEAD_" + String.join("", java.util.Collections.nCopies(20, "0123456789")) + "\n";
        String source = "Original\r\n```text\r\n" + first + "```";
        content.applyPresentation(content.beginPresentation(source), codePresentation(first));
        HorizontalScrollView viewport = descendant(content, HorizontalScrollView.class);
        TextView code = (TextView) viewport.getChildAt(0); ImageButton copy = descendant(content, ImageButton.class);
        code.setMinimumWidth(2400); layout(content); viewport.scrollTo(80, 0);
        Selection.setSelection((Spannable) code.getText(), 3, 7);
        String next = first + "\tTAIL😀𠀀\n", nextSource = source + "\nappended";
        content.applyPresentation(content.beginPresentation(nextSource), codePresentation(next)); layout(content);
        assertSame(viewport, descendant(content, HorizontalScrollView.class)); assertSame(copy, descendant(content, ImageButton.class));
        assertSame(code, viewport.getChildAt(0)); assertEquals(80, viewport.getScrollX());
        assertEquals(3, code.getSelectionStart()); assertEquals(7, code.getSelectionEnd());
        assertEquals(next, code.getText().toString()); assertEquals(nextSource, content.getMarkdown());
        assertTrue(copy.isEnabled()); assertTrue(copy.performClick());
        assertEquals(next, ((ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE))
            .getPrimaryClip().getItemAt(0).coerceToText(context).toString());
    }

    @Test public void stalePresentationCannotReplaceANewerOwnedDocument() {
        initialize(); MarkdownContentView content = new MarkdownContentView(ApplicationProvider.getApplicationContext());
        Object previous = content.beginPresentation("old"), current = content.beginPresentation("new");
        content.applyPresentation(current, codePresentation("new code\n")); content.applyPresentation(previous, codePresentation("old code\n"));
        assertEquals("new", content.getMarkdown()); assertTrue(content.getText().toString().contains("new code"));
        assertFalse(content.getText().toString().contains("old code"));
    }
}
