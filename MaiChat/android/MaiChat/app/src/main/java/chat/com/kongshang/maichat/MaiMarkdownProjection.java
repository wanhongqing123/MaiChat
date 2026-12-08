// Project shared parser events into Markwon's existing layout nodes; never parse or rewrite source.
package com.kongshang.maichat;

import java.util.ArrayDeque;
import org.commonmark.node.*;
import org.commonmark.ext.gfm.strikethrough.Strikethrough;
import org.commonmark.ext.gfm.tables.*;
import io.noties.markwon.ext.tasklist.TaskListItem;

final class MaiMarkdownProjection {
    private static final class Frame {
        final int block;
        final Node node;
        final StringBuilder code;
        Frame(int block, Node node) {
            this.block = block; this.node = node;
            code = block == MaiNativeMarkdown.CODE_BLOCK ? new StringBuilder() : null;
        }
    }
    private MaiMarkdownProjection() { }

    static Document document(MaiNativeMarkdown.Event[] events) {
        if (events == null) throw new IllegalArgumentException("Markdown events are required");
        Document document = new Document();
        ArrayDeque<Frame> stack = new ArrayDeque<>();
        boolean began = false, ended = false;
        for (MaiNativeMarkdown.Event event : events) {
            if (event.kind == MaiNativeMarkdown.ENTER) {
                if (event.block == MaiNativeMarkdown.DOCUMENT) {
                    if (began || !stack.isEmpty()) throw new IllegalArgumentException("Invalid Markdown document start");
                    began = true; stack.push(new Frame(event.block, document));
                } else {
                    if (stack.isEmpty()) throw new IllegalArgumentException("Markdown block outside document");
                    Node node = block(event);
                    stack.peek().node.appendChild(node);
                    stack.push(new Frame(event.block, node));
                }
            } else if (event.kind == MaiNativeMarkdown.LEAVE) {
                if (stack.isEmpty() || stack.peek().block != event.block)
                    throw new IllegalArgumentException("Unbalanced Markdown block events");
                Frame frame = stack.pop();
                if (frame.code != null) ((FencedCodeBlock) frame.node).setLiteral(frame.code.toString());
                if (event.block == MaiNativeMarkdown.DOCUMENT) ended = true;
            } else if (event.kind == MaiNativeMarkdown.TEXT) {
                if (stack.isEmpty()) throw new IllegalArgumentException("Markdown text outside document");
                Frame frame = stack.peek();
                if (frame.code != null) frame.code.append(event.text);
                else frame.node.appendChild(inline(event));
            } else throw new IllegalArgumentException("Unknown Markdown event kind");
        }
        if (!began || !ended || !stack.isEmpty()) throw new IllegalArgumentException("Incomplete Markdown document");
        return document;
    }

    private static Node block(MaiNativeMarkdown.Event event) {
        switch (event.block) {
            case MaiNativeMarkdown.PARAGRAPH: return new Paragraph();
            case MaiNativeMarkdown.HEADING: {
                Heading heading = new Heading(); heading.setLevel(event.headingLevel); return heading;
            }
            case MaiNativeMarkdown.ITEM: return event.task == 0 ? new ListItem() : new TaskListItem(event.task == 2);
            case MaiNativeMarkdown.QUOTE: return new BlockQuote();
            case MaiNativeMarkdown.CODE_BLOCK: {
                FencedCodeBlock code = new FencedCodeBlock(); code.setInfo(event.language); return code;
            }
            case MaiNativeMarkdown.DIVIDER: return new ThematicBreak();
            case MaiNativeMarkdown.UNORDERED: {
                BulletList list = new BulletList(); list.setBulletMarker('-'); list.setTight(event.listTight != 0); return list;
            }
            case MaiNativeMarkdown.ORDERED: {
                OrderedList list = new OrderedList(); list.setStartNumber(event.listStart);
                list.setDelimiter('.'); list.setTight(event.listTight != 0); return list;
            }
            case MaiNativeMarkdown.TABLE: return new TableBlock();
            case MaiNativeMarkdown.TABLE_HEAD: return new TableHead();
            case MaiNativeMarkdown.TABLE_BODY: return new TableBody();
            case MaiNativeMarkdown.TABLE_ROW: return new TableRow();
            case MaiNativeMarkdown.HEADER_CELL:
            case MaiNativeMarkdown.CELL: {
                TableCell cell = new TableCell(); cell.setHeader(event.block == MaiNativeMarkdown.HEADER_CELL);
                cell.setAlignment(event.alignment == 1 ? TableCell.Alignment.LEFT : event.alignment == 2
                    ? TableCell.Alignment.CENTER : event.alignment == 3 ? TableCell.Alignment.RIGHT : null);
                return cell;
            }
            default: throw new IllegalArgumentException("Unsupported shared Markdown block");
        }
    }

    private static Node inline(MaiNativeMarkdown.Event event) {
        Node node;
        if ((event.styles & MaiNativeMarkdown.HTML) != 0) {
            HtmlInline html = new HtmlInline(); html.setLiteral(event.text); node = html;
        } else if ((event.styles & MaiNativeMarkdown.CODE) != 0) {
            Code code = new Code(); code.setLiteral(event.text); node = code;
        } else node = new Text(event.text);
        if ((event.styles & MaiNativeMarkdown.EMPHASIS) != 0) { Emphasis outer = new Emphasis(); outer.appendChild(node); node = outer; }
        if ((event.styles & MaiNativeMarkdown.STRONG) != 0) { StrongEmphasis outer = new StrongEmphasis(); outer.appendChild(node); node = outer; }
        if ((event.styles & MaiNativeMarkdown.STRIKE) != 0) { Strikethrough outer = new Strikethrough(); outer.appendChild(node); node = outer; }
        if (event.link) { Link outer = new Link(event.href, null); outer.appendChild(node); node = outer; }
        return node;
    }
}
