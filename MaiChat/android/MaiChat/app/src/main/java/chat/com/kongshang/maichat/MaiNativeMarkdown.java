// Explicit UTF-8 transport for the shared, synchronous md4c presentation API.
package com.kongshang.maichat;

import android.os.Looper;
import java.nio.charset.StandardCharsets;

public final class MaiNativeMarkdown {
    static final int ENTER = 1, LEAVE = 2, TEXT = 3;
    static final int PARAGRAPH = 1, HEADING = 2, ITEM = 3, QUOTE = 4, CODE_BLOCK = 5,
        CELL = 6, DIVIDER = 7, DOCUMENT = 8, UNORDERED = 9, ORDERED = 10,
        TABLE = 11, TABLE_HEAD = 12, TABLE_BODY = 13, TABLE_ROW = 14, HEADER_CELL = 15;
    static final int STRONG = 1, EMPHASIS = 2, CODE = 4, STRIKE = 8, HTML = 16;

    /** Owned values: no pointer, source buffer or callback lifetime escapes JNI. */
    public static final class Event {
        final int kind, block, task, headingLevel, listStart, listTight, alignment, styles;
        final boolean link;
        final String text, href, language;

        Event(int kind, int block, int task, int headingLevel, int listStart, int listTight,
                int alignment, int styles, boolean link, String text, String href, String language) {
            this.kind = kind; this.block = block; this.task = task; this.headingLevel = headingLevel;
            this.listStart = listStart; this.listTight = listTight; this.alignment = alignment;
            this.styles = styles; this.link = link; this.text = text; this.href = href; this.language = language;
        }

        // JNI uses bytes rather than modified UTF-8 jstrings: emoji, supplementary
        // CJK, embedded NUL and explicit lengths retain the shared C API's meaning.
        private Event(int kind, int block, int task, int headingLevel, int listStart, int listTight,
                int alignment, int styles, boolean link, byte[] text, byte[] href, byte[] language) {
            this(kind, block, task, headingLevel, listStart, listTight, alignment, styles, link,
                new String(text, StandardCharsets.UTF_8), new String(href, StandardCharsets.UTF_8),
                new String(language, StandardCharsets.UTF_8));
        }
    }

    private static final class Library {
        static { System.loadLibrary("maichat_agent"); }
        static void ready() { }
    }
    private MaiNativeMarkdown() { }

    public static Event[] parse(String source, boolean inlineOnly) {
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("Markdown parsing on UI thread");
        String input = source == null ? "" : source;
        if (input.length() > 4 * 1024 * 1024) throw new IllegalArgumentException("Markdown input exceeds budget");
        // Standard UTF-8 is deliberately encoded in Java. Reject isolated UTF-16
        // surrogates instead of silently replacing part of the original message.
        for (int index = 0; index < input.length(); ++index) {
            char value = input.charAt(index);
            if (Character.isHighSurrogate(value)) {
                if (++index >= input.length() || !Character.isLowSurrogate(input.charAt(index)))
                    throw new IllegalArgumentException("Markdown input has malformed UTF-16");
            } else if (Character.isLowSurrogate(value)) {
                throw new IllegalArgumentException("Markdown input has malformed UTF-16");
            }
        }
        byte[] utf8 = input.getBytes(StandardCharsets.UTF_8);
        Library.ready();
        return parseUtf8(utf8, inlineOnly);
    }

    // A notification needs visible text only. Keep adjacent inline runs together, separate
    // blocks and cells, and never include link destinations or fenced-code language metadata.
    static String plainText(String source) {
        StringBuilder result = new StringBuilder();
        boolean boundary = false;
        for (Event event : parse(source, false)) {
            if (event.kind != TEXT) {
                boundary = true;
            } else if (!event.text.isEmpty()) {
                if (boundary && result.length() > 0) result.append(' ');
                result.append(event.text);
                boundary = false;
            }
        }
        return result.toString();
    }

    private static native Event[] parseUtf8(byte[] source, boolean inlineOnly);
}
