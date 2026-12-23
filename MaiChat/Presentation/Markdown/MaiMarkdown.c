// 文件作用：把现有md4c块/行内回调适配成原生渲染可直接消费的借用事件。
#include "MaiMarkdown.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "md4c.h"
#include "md4c-html.h"

typedef struct MaiMarkdownState {
    MaiMarkdownCallback callback;
    void* context;
    int strong, emphasis, code, strike;
    char* href;
    size_t hrefLength;
    int status;
} MaiMarkdownState;

// md4c's nested MD_CHECK propagates negative errors only. Preserve the caller's
// first cancellation code, but always return a negative value to stop traversal.
static int dispatch(MaiMarkdownState* state, const MaiMarkdownEvent* event) {
    if (state->status) return -1;
    int status = state->callback(event, state->context);
    if (status) state->status = status;
    return status ? -1 : 0;
}

static int blockKind(MD_BLOCKTYPE type) {
    switch (type) {
        case MD_BLOCK_DOC: return MaiMarkdownDocument;
        case MD_BLOCK_UL: return MaiMarkdownUnorderedList;
        case MD_BLOCK_OL: return MaiMarkdownOrderedList;
        case MD_BLOCK_TABLE: return MaiMarkdownTable;
        case MD_BLOCK_THEAD: return MaiMarkdownTableHead;
        case MD_BLOCK_TBODY: return MaiMarkdownTableBody;
        case MD_BLOCK_TR: return MaiMarkdownTableRow;
        case MD_BLOCK_P: return MaiMarkdownParagraph;
        case MD_BLOCK_H: return MaiMarkdownHeading;
        case MD_BLOCK_LI: return MaiMarkdownListItem;
        case MD_BLOCK_QUOTE: return MaiMarkdownQuote;
        case MD_BLOCK_CODE: return MaiMarkdownCodeBlock;
        case MD_BLOCK_TD: return MaiMarkdownTableCell;
        case MD_BLOCK_TH: return MaiMarkdownTableHeaderCell;
        case MD_BLOCK_HR: return MaiMarkdownDivider;
        default: return MaiMarkdownOther;
    }
}
static int enterBlock(MD_BLOCKTYPE type, void* detail, void* data) {
    MaiMarkdownState* s = data;
    MaiMarkdownEvent e = {0};
    e.kind = MaiMarkdownEnterBlock;
    e.block = blockKind(type);
    if (type == MD_BLOCK_H) e.headingLevel = ((MD_BLOCK_H_DETAIL*)detail)->level;
    if (type == MD_BLOCK_OL) {
        e.listStart = ((MD_BLOCK_OL_DETAIL*)detail)->start;
        e.listTight = ((MD_BLOCK_OL_DETAIL*)detail)->is_tight;
    }
    if (type == MD_BLOCK_UL) e.listTight = ((MD_BLOCK_UL_DETAIL*)detail)->is_tight;
    if (type == MD_BLOCK_TH || type == MD_BLOCK_TD) e.alignment = ((MD_BLOCK_TD_DETAIL*)detail)->align;
    if (type == MD_BLOCK_CODE) {
        const MD_ATTRIBUTE* lang = &((MD_BLOCK_CODE_DETAIL*)detail)->lang;
        e.language = lang->text;
        e.languageLength = lang->size;
    }

    if (type == MD_BLOCK_LI && ((MD_BLOCK_LI_DETAIL*)detail)->is_task)
        e.task = (((MD_BLOCK_LI_DETAIL*)detail)->task_mark == ' ') ? 1 : 2;
    return dispatch(s, &e);
}
static int leaveBlock(MD_BLOCKTYPE type, void* detail, void* data) {
    (void)detail;
    MaiMarkdownState* s = data;
    MaiMarkdownEvent e = {0};
    e.kind = MaiMarkdownLeaveBlock;
    e.block = blockKind(type);
    return dispatch(s, &e);
}
static int emitText(MaiMarkdownState* s, const char* text, size_t length, uint32_t extra) {
    MaiMarkdownEvent e = {0};
    e.kind = MaiMarkdownText;
    e.styles = extra;
    if (s->strong) e.styles |= MaiMarkdownStrong;
    if (s->emphasis) e.styles |= MaiMarkdownEmphasis;
    if (s->code) e.styles |= MaiMarkdownCode;
    if (s->strike) e.styles |= MaiMarkdownStrike;
    e.text = text;
    e.textLength = length;
    e.href = s->href;
    e.hrefLength = s->hrefLength;
    return dispatch(s, &e);
}
static void entityText(const MD_CHAR* text, MD_SIZE length, void* data) {
    MaiMarkdownState* s = data;
    if (!s->status) emitText(s, text, length, 0);
}
typedef struct MaiAttributeBuffer {
    char* bytes;
    size_t length;
} MaiAttributeBuffer;
static void attributeText(const MD_CHAR* text, MD_SIZE length, void* data) {
    MaiAttributeBuffer* out = data;
    memcpy(out->bytes + out->length, text, length);
    out->length += length;
}
static int enterSpan(MD_SPANTYPE type, void* detail, void* data) {
    MaiMarkdownState* s = data;
    switch (type) {
        case MD_SPAN_STRONG: s->strong++; break;
        case MD_SPAN_EM: s->emphasis++; break;
        case MD_SPAN_CODE: s->code++; break;
        case MD_SPAN_DEL: s->strike++; break;
        case MD_SPAN_A: {
            const MD_ATTRIBUTE* a = &((MD_SPAN_A_DETAIL*)detail)->href;
            if ((size_t)a->size > (SIZE_MAX - 1) / 4) return -1;
            char* href = malloc((size_t)a->size * 4 + 1);
            if (!href) return -1;
            MaiAttributeBuffer out = {href, 0};
            for (int i = 0; a->size && a->substr_offsets[i] < a->size; i++) {
                MD_SIZE off = a->substr_offsets[i];
                MD_SIZE size = a->substr_offsets[i + 1] - off;
                if (a->substr_types[i] == MD_TEXT_ENTITY)
                    md_entity_utf8(a->text + off, size, attributeText, &out);
                else if (a->substr_types[i] == MD_TEXT_NULLCHAR)
                    attributeText("\xef\xbf\xbd", 3, &out);
                else
                    attributeText(a->text + off, size, &out);
            }
            href[out.length] = 0;
            free(s->href);
            s->href = href;
            s->hrefLength = out.length;
            break;
        }
        default: break;
    }
    return 0;
}
static int leaveSpan(MD_SPANTYPE type, void* detail, void* data) {
    (void)detail;
    MaiMarkdownState* s = data;
    switch (type) {
        case MD_SPAN_STRONG: s->strong--; break;
        case MD_SPAN_EM: s->emphasis--; break;
        case MD_SPAN_CODE: s->code--; break;
        case MD_SPAN_DEL: s->strike--; break;
        case MD_SPAN_A:
            free(s->href);
            s->href = NULL;
            s->hrefLength = 0;
            break;
        default: break;
    }
    return 0;
}
static int onText(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE length, void* data) {
    MaiMarkdownState* s = data;
    if (type == MD_TEXT_ENTITY) {
        md_entity_utf8(text, length, entityText, s);
        return s->status ? -1 : 0;
    }
    if (type == MD_TEXT_NULLCHAR) return emitText(s, "\xef\xbf\xbd", 3, 0);
    if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR) return emitText(s, "\n", 1, 0);
    return emitText(s, text, length,
                    type == MD_TEXT_HTML   ? MaiMarkdownHTML
                    : type == MD_TEXT_CODE ? MaiMarkdownCode
                                           : 0);
}
int maiMarkdownParse(const char* source, size_t length, int inlineOnly, MaiMarkdownCallback callback, void* context) {
    if ((!source && length) || !callback || length > UINT_MAX) return -1;
    MaiMarkdownState state = {0};
    state.callback = callback;
    state.context = context;
    MD_PARSER parser = {0};
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_HARD_SOFT_BREAKS | MD_FLAG_CJK_STRONG_CLOSERS
        | MD_FLAG_PRESERVE_FENCED_CODE_WHITESPACE;
    if (inlineOnly) parser.flags |= MD_FLAG_INLINE_ONLY;
    parser.enter_block = enterBlock;
    parser.leave_block = leaveBlock;
    parser.enter_span = enterSpan;
    parser.leave_span = leaveSpan;
    parser.text = onText;
    int result = md_parse(source ? source : "", (MD_SIZE)length, &parser, &state);
    free(state.href);
    return state.status ? state.status : result;
}

// Hosts supply line starts that md4c classified as plain paragraph text.
// Never inspect a rendered or unescaped string to decide block boundaries.
typedef struct TableLine { const char* data; size_t size; } TableLine;
static TableLine tableLine(const char* source, size_t length, size_t* pos) {
    size_t start = *pos;
    while (*pos < length && source[*pos] != '\n') ++*pos;
    size_t end = *pos;
    if (*pos < length) ++*pos;
    while (end > start && (source[end-1] == ' ' || source[end-1] == '\t' || source[end-1] == '\r')) --end;
    return (TableLine){source + start, end - start};
}
static size_t tablePipes(TableLine line, int spaced) {
    size_t count = 0;
    for (size_t i = 0; i < line.size; ++i) {
        if (line.data[i] != '|') continue;
        if (spaced && (i == 0 || i+1 >= line.size || line.data[i-1] != ' ' || line.data[i+1] != ' ')) return 0;
        ++count;
    }
    return count;
}
static int tableDivider(TableLine line, size_t columns) {
    const char* p = line.data;
    const char* end = p + line.size;
    if (p == end || *p++ != '|') return 0;
    for (size_t i = 0; i < columns; ++i) {
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        if (p < end && *p == ':') ++p;
        if (p == end || *p != '-') return 0;
        while (p < end && *p == '-') ++p;
        if (p < end && *p == ':') ++p;
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        if (p == end || *p++ != '|') return 0;
    }
    return p == end;
}
typedef struct TableBuffer { char* data; size_t size, capacity; } TableBuffer;
static int appendTableBytes(TableBuffer* out, const char* data, size_t size) {
    if (!size) return 1;
    if (size > UINT_MAX - out->size) return 0;
    size_t needed = out->size + size;
    if (needed > out->capacity) {
        size_t capacity = needed > UINT_MAX/2 ? needed : needed * 2;
        char* next = (char*)realloc(out->data, capacity);
        if (!next) return 0;
        out->data = next;
        out->capacity = capacity;
    }
    memcpy(out->data + out->size, data, size);
    out->size = needed;
    return 1;
}
char* maiMarkdownTableSource(const char* source, size_t length, const size_t* starts,
                             size_t count, size_t* outputLength) {
    if (!outputLength) return NULL;
    *outputLength = 0;
    if (!source || !starts || length > UINT_MAX) return NULL;
    TableBuffer out = {0};
    size_t copied = 0;
    for (size_t i = 0; i < count; ++i) {
        size_t start = starts[i], pos = start;
        if (start < copied || start >= length || (start && source[start-1] != '\n')) continue;
        TableLine header = tableLine(source, length, &pos);
        if (!header.size) continue;
        if (header.data[0] == '|') {
            // Insert only the missing paragraph break. Check every separator
            // before allowing a normal line to interrupt the current paragraph.
            size_t pipes = tablePipes(header, 0);
            if (!start || header.data[header.size-1] != '|' || pipes < 3 ||
                !tableDivider(tableLine(source, length, &pos), pipes-1)) continue;
            if (!appendTableBytes(&out, source + copied, start - copied) || !appendTableBytes(&out, "\n", 1))
                goto failed;
            copied = start;
            continue;
        }

        // An explicit 格式 heading plus two or more contiguous numbered
        // rows with the same column count. Roll back on ambiguous lists.
        const size_t label = sizeof("格式") - 1;
        if (header.size <= label || memcmp(header.data, "格式", label)) continue;
        size_t prefix = label;
        if (header.data[label] == ':') ++prefix;
        else if (header.size >= label + 3 && !memcmp(header.data + label, "：", 3)) prefix += 3;
        else continue;
        while (prefix < header.size && (header.data[prefix] == ' ' || header.data[prefix] == '\t')) ++prefix;
        TableLine fields = {header.data + prefix, header.size - prefix};
        size_t pipes = tablePipes(fields, 1);
        if (pipes < 2 || pipes > 31) continue;
        const size_t mark = out.size;
        if (!appendTableBytes(&out, source + copied, start - copied) ||
            !appendTableBytes(&out, "\n| 序号 | ", sizeof("\n| 序号 | ")-1) ||
            !appendTableBytes(&out, fields.data, fields.size) || !appendTableBytes(&out, " |\n|", 4)) goto failed;
        for (size_t n = 0; n < pipes + 2; ++n)
            if (!appendTableBytes(&out, " --- |", 6)) goto failed;
        if (!appendTableBytes(&out, "\n", 1)) goto failed;
        size_t rows = 0;
        while (pos < length) {
            TableLine row = tableLine(source, length, &pos);
            if (!row.size) break;
            size_t digits = 0, number = 0;
            while (digits < row.size && digits < 9 && row.data[digits] >= '0' && row.data[digits] <= '9') {
                number = number * 10 + (size_t)(row.data[digits] - '0');
                ++digits;
            }
            if (number != rows+1 || row.size <= digits+2 || memcmp(row.data+digits, ". ", 2) ||
                tablePipes(row, 1) != pipes) { rows = 0; break; }
            if (!appendTableBytes(&out, "| ", 2) || !appendTableBytes(&out, row.data, digits) ||
                !appendTableBytes(&out, " | ", 3) || !appendTableBytes(&out, row.data+digits+2, row.size-digits-2) ||
                !appendTableBytes(&out, " |\n", 3)) goto failed;
            ++rows;
        }
        if (rows < 2) { out.size = mark; continue; }
        if (!appendTableBytes(&out, "\n", 1)) goto failed;
        copied = pos;
    }
    if (!copied || !appendTableBytes(&out, source+copied, length-copied)) goto failed;
    *outputLength = out.size;
    return out.data;
failed:
    free(out.data);
    return NULL;
}
