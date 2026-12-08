// Identifies only the framework's layout-caret reveal, without changing text,
// focus, selection, movement methods or explicit rectangle requests.
package com.kongshang.maichat;

import android.content.Context;
import android.widget.TextView;

final class MarkdownBodyTextView extends TextView {
    private static final ThreadLocal<MarkdownBodyTextView> LAYOUT_CARET = new ThreadLocal<>();
    private long textRevision;

    MarkdownBodyTextView(Context context) { super(context); }

    static MarkdownBodyTextView layoutCaretSource() { return LAYOUT_CARET.get(); }

    public long getTextRevision() { return textRevision; }

    @Override protected void onTextChanged(CharSequence text, int start, int lengthBefore, int lengthAfter) {
        // Invalidate before superclass callbacks can request a new caret reveal.
        // Selection/span-only changes keep their separate native range checks.
        textRevision++;
        super.onTextChanged(text, start, lengthBefore, lengthAfter);
    }

    @Override public boolean onPreDraw() {
        MarkdownBodyTextView previous = LAYOUT_CARET.get();
        LAYOUT_CARET.set(this);
        try { return super.onPreDraw(); }
        finally {
            if (previous == null) LAYOUT_CARET.remove();
            else LAYOUT_CARET.set(previous);
        }
    }
}
