/* Shared-C-API opt-in contract matrix. Inputs are owned in-memory fixtures. */
#include "MaiMarkdown.h"
#include "md4c.h"
#include "md4c-html.h"
#include <stdio.h>
#include <string.h>

typedef struct Case {
    const char* name;
    const char* source;
    const char* expected;
} Case;
static const Case cases[] = {{"fence0-leading-internal", "```text\n\t  keep\tinside\n```\n", "\t  keep\tinside\n"},
                             {"fence1-partial-tab", " ```\n\tX\n ```\n", "   X\n"},
                             {"fence2-partial-tab", "  ```\n\tX\n  ```\n", "  X\n"},
                             {"fence3-partial-tab", "   ```\n\tX\n   ```\n", " X\n"},
                             {"fence2-whole-tab", "  ```\n  \tX\n  ```\n", "\tX\n"},
                             {"fence3-partial-then-whole", "   ```\n \t\tX\n   ```\n", " \tX\n"},
                             {"fence3-less-body-indent", "   ```\n X\n   ```\n", "X\n"},
                             {"fence0-space-then-tab", "```\n \tX\n```\n", " \tX\n"},
                             {"quote-whole-tab", "> ```\n> \tX\n> ```\n", "\tX\n"},
                             {"quote-partial-tab", "> ```\n>\tX\n> ```\n", "  X\n"},
                             {"nested-quotes", "> > ```\n> > \tX\n> > ```\n", "\tX\n"},
                             {"list-same-line-fence", "- ```\n  \tX\n  ```\n", "\tX\n"},
                             {"list-standalone-fence", "- item\n\n  ```\n  \tX\n  ```\n", "\tX\n"},
                             {"nested-list", "- outer\n  - ```\n    \tX\n    ```\n", "\tX\n"},
                             {"ordered-list", "10. ```\n    \tX\n    ```\n", "\tX\n"},
                             {"list-partial-tab", "- ```\n\tX\n  ```\n", "  X\n"},
                             {"quote-list", "> - ```\n>   \tX\n>   ```\n", "\tX\n"},
                             {"blank-lines", "```\n\t \n\n  \t\nX\n```\n", "\t \n\n  \t\nX\n"},
                             {"only-blank-lines", "```\n\t\n \t\n```\n", "\t\n \t\n"},
                             {"quote-blank-lines", "> ```\n> \t\n> \tX\n> \t\n> ```\n", "\t\n\tX\n\t\n"},
                             {"crlf", "```cpp\r\n\t  X\tY\r\n\t \r\n```\r\n", "\t  X\tY\n\t \n"},
                             {"unterminated-eof", "```\n\tX", "\tX\n"},
                             {"closing-fence-no-eol", "```\n\tX\n```", "\tX\n"},
                             {"empty-fenced-block", "```\n```\n", ""},
                             {"tilde-fence", "~~~text\n\tX\n~~~\n", "\tX\n"},
                             {"indented-tabs-unchanged", "\t\tX\n\t    Y\n", "    X\n    Y\n"},
                             {"four-space-fence-is-indented", "    ```\n    \tX\n    ```\n", "```\n    X\n```\n"},
                             {"inline-code-not-block", "body `\tX` text\n", ""},
                             {"html-unchanged", "<pre>\n\tX\n</pre>\n", ""}};
/* Golden default outputs were captured from the unmodified shared parser.
 * Enabling a native presentation option must not alter other consumers. */
static const struct {
    const char* name;
    const char* code;
    const char* html;
} defaults[] = {
    {"fence0-leading-internal", "      keep\tinside\n",
     "<pre><code class=\"language-text\">      keep\tinside\n</code></pre>\n"},
    {"fence1-partial-tab", "   X\n", "<pre><code>   X\n</code></pre>\n"},
    {"fence2-partial-tab", "  X\n", "<pre><code>  X\n</code></pre>\n"},
    {"fence3-partial-tab", " X\n", "<pre><code> X\n</code></pre>\n"},
    {"fence2-whole-tab", "  X\n", "<pre><code>  X\n</code></pre>\n"},
    {"fence3-partial-then-whole", "     X\n", "<pre><code>     X\n</code></pre>\n"},
    {"fence3-less-body-indent", "X\n", "<pre><code>X\n</code></pre>\n"},
    {"fence0-space-then-tab", "    X\n", "<pre><code>    X\n</code></pre>\n"},
    {"quote-whole-tab", "  X\n", "<blockquote>\n<pre><code>  X\n</code></pre>\n</blockquote>\n"},
    {"quote-partial-tab", "  X\n", "<blockquote>\n<pre><code>  X\n</code></pre>\n</blockquote>\n"},
    {"nested-quotes", "    X\n",
     "<blockquote>\n<blockquote>\n<pre><code>    X\n</code></pre>\n</blockquote>\n</blockquote>\n"},
    {"list-same-line-fence", "  X\n", "<ul>\n<li><pre><code>  X\n</code></pre>\n</li>\n</ul>\n"},
    {"list-standalone-fence", "  X\n", "<ul>\n<li><p>item</p>\n<pre><code>  X\n</code></pre>\n</li>\n</ul>\n"},
    {"nested-list", "    X\n",
     "<ul>\n<li>outer<ul>\n<li><pre><code>    X\n</code></pre>\n</li>\n</ul>\n</li>\n</ul>\n"},
    {"ordered-list", "    X\n", "<ol start=\"10\">\n<li><pre><code>    X\n</code></pre>\n</li>\n</ol>\n"},
    {"list-partial-tab", "  X\n", "<ul>\n<li><pre><code>  X\n</code></pre>\n</li>\n</ul>\n"},
    {"quote-list", "    X\n", "<blockquote>\n<ul>\n<li><pre><code>    X\n</code></pre>\n</li>\n</ul>\n</blockquote>\n"},
    {"blank-lines", "     \n\n    \nX\n", "<pre><code>     \n\n    \nX\n</code></pre>\n"},
    {"only-blank-lines", "    \n    \n", "<pre><code>    \n    \n</code></pre>\n"},
    {"quote-blank-lines", "  \n  X\n  \n", "<blockquote>\n<pre><code>  \n  X\n  \n</code></pre>\n</blockquote>\n"},
    {"crlf", "      X\tY\n     \n", "<pre><code class=\"language-cpp\">      X\tY\n     \n</code></pre>\n"},
    {"unterminated-eof", "    X\n", "<pre><code>    X\n</code></pre>\n"},
    {"closing-fence-no-eol", "    X\n", "<pre><code>    X\n</code></pre>\n"},
    {"empty-fenced-block", "", "<pre><code></code></pre>\n"},
    {"tilde-fence", "    X\n", "<pre><code class=\"language-text\">    X\n</code></pre>\n"},
    {"indented-tabs-unchanged", "    X\n    Y\n", "<pre><code>    X\n    Y\n</code></pre>\n"},
    {"four-space-fence-is-indented", "```\n    X\n```\n", "<pre><code>```\n    X\n```\n</code></pre>\n"},
    {"inline-code-not-block", "", "<p>body <code>\tX</code> text</p>\n"},
    {"html-unchanged", "", "<pre>\n    X\n</pre>\n"},
};
typedef struct Buffer {
    char bytes[8192];
    size_t length;
    int in_code;
} Buffer;
static int append(Buffer* out, const char* text, size_t length) {
    if (length > sizeof(out->bytes) - out->length) return 1;
    memcpy(out->bytes + out->length, text, length);
    out->length += length;
    return 0;
}
static int api_event(const MaiMarkdownEvent* event, void* opaque) {
    Buffer* out = opaque;
    if (event->kind == MaiMarkdownEnterBlock && event->block == MaiMarkdownCodeBlock) out->in_code = 1;
    if (event->kind == MaiMarkdownLeaveBlock && event->block == MaiMarkdownCodeBlock) out->in_code = 0;
    return event->kind == MaiMarkdownText && out->in_code ? append(out, event->text, event->textLength) : 0;
}
static int enter_block(MD_BLOCKTYPE kind, void* detail, void* opaque) {
    (void)detail;
    if (kind == MD_BLOCK_CODE) ((Buffer*)opaque)->in_code = 1;
    return 0;
}
static int leave_block(MD_BLOCKTYPE kind, void* detail, void* opaque) {
    (void)detail;
    if (kind == MD_BLOCK_CODE) ((Buffer*)opaque)->in_code = 0;
    return 0;
}
static int span(MD_SPANTYPE kind, void* detail, void* opaque) {
    (void)kind;
    (void)detail;
    (void)opaque;
    return 0;
}
static int text(MD_TEXTTYPE kind, const MD_CHAR* value, MD_SIZE length, void* opaque) {
    (void)kind;
    Buffer* out = opaque;
    return out->in_code ? append(out, value, length) : 0;
}
static void html(const MD_CHAR* value, MD_SIZE length, void* opaque) {
    (void)append(opaque, value, length);
}
static int direct(const char* source, unsigned flags, Buffer* out) {
    MD_PARSER parser = {0};
    parser.flags = flags;
    parser.enter_block = enter_block;
    parser.leave_block = leave_block;
    parser.enter_span = span;
    parser.leave_span = span;
    parser.text = text;
    return md_parse(source, (MD_SIZE)strlen(source), &parser, out);
}
static void hex(const char* bytes, size_t length) {
    for (size_t index = 0; index < length; ++index) printf("%02x", (unsigned char)bytes[index]);
}
int main(void) {
    int failures = 0;
    unsigned flags = MD_DIALECT_GITHUB | MD_FLAG_CJK_STRONG_CLOSERS | MD_FLAG_HARD_SOFT_BREAKS | MD_FLAG_NOHTMLBLOCKS;
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        const Case* test = &cases[index];
        Buffer api = {0}, canonical = {0}, opt = {0}, default_html = {0};
        int api_status = maiMarkdownParse(test->source, strlen(test->source), 0, api_event, &api);
        int default_status = direct(test->source, flags, &canonical);
        int opt_status = direct(test->source, flags | MD_FLAG_PRESERVE_FENCED_CODE_WHITESPACE, &opt);
        int html_status =
            md_html(test->source, (MD_SIZE)strlen(test->source), html, &default_html, MD_DIALECT_GITHUB, 0);
        size_t expected_length = strlen(test->expected);
        int passed = !api_status && !opt_status && api.length == expected_length && opt.length == expected_length &&
                     !memcmp(api.bytes, test->expected, expected_length) &&
                     !memcmp(opt.bytes, test->expected, expected_length);
        passed = passed && !default_status && !html_status && !strcmp(test->name, defaults[index].name) &&
                 canonical.length == strlen(defaults[index].code) &&
                 !memcmp(canonical.bytes, defaults[index].code, canonical.length) &&
                 default_html.length == strlen(defaults[index].html) &&
                 !memcmp(default_html.bytes, defaults[index].html, default_html.length);
        failures += !passed;
        printf("CASE|%s|%d|", test->name, api_status);
        hex(api.bytes, api.length);
        printf("|%d|", default_status);
        hex(canonical.bytes, canonical.length);
        printf("|%d|", opt_status);
        hex(opt.bytes, opt.length);
        printf("|");
        hex(test->expected, expected_length);
        printf("|%s\n", passed ? "PASS" : "FAIL");
        printf("HTML|%s|%d|", test->name, html_status);
        hex(default_html.bytes, default_html.length);
        putchar('\n');
    }
    printf("SUMMARY|cases=%zu|failures=%d|optInFlag=%u\n", sizeof(cases) / sizeof(cases[0]), failures,
           (unsigned)MD_FLAG_PRESERVE_FENCED_CODE_WHITESPACE);
    return failures ? 1 : 0;
}
