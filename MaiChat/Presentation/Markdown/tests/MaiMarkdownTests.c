// 文件作用：验证普通C解析入口的样式、块数据、原文边界和回调生命周期。
#include "MaiMarkdown.h"
#include <stdio.h>
#include <string.h>

#define CHECK(condition)                                                   \
    do {                                                                   \
        if (!(condition)) {                                                \
            fprintf(stderr, "failed line %d: %s\n", __LINE__, #condition); \
            return 1;                                                      \
        }                                                                  \
    } while (0)

typedef struct Capture {
    char text[16384];
    size_t length;
    int strong, code, heading, ordered, tasks, headers, alignments, language, link;
} Capture;
static int capture(const MaiMarkdownEvent* e, void* context) {
    Capture* c = context;
    if (e->kind == MaiMarkdownEnterBlock) {
        if (e->block == MaiMarkdownHeading) c->heading = e->headingLevel;
        if (e->block == MaiMarkdownOrderedList) c->ordered = e->listStart;
        if (e->block == MaiMarkdownListItem && e->task) c->tasks += e->task;
        if (e->block == MaiMarkdownTableHeaderCell) c->headers++;
        if (e->alignment) c->alignments++;
        if (e->block == MaiMarkdownCodeBlock && e->languageLength == 3 && !memcmp(e->language, "cpp", 3)) c->language++;
    }
    if (e->kind == MaiMarkdownText) {
        if (c->length + e->textLength >= sizeof(c->text)) return 9;
        memcpy(c->text + c->length, e->text, e->textLength);
        c->length += e->textLength;
        c->text[c->length] = 0;
        if (e->styles & MaiMarkdownStrong) c->strong++;
        if (e->styles & MaiMarkdownCode) c->code++;
        const char* href = "https://example.com/?a=1&b=2";
        if (e->hrefLength == strlen(href) && !memcmp(e->href, href, e->hrefLength)) c->link++;
    }
    return 0;
}
static int cancel(const MaiMarkdownEvent* event, void* context) {
    (void)event;
    (void)context;
    return 7;
}
int main(void) {
    Capture c = {0};
    const char* source =
        "**Label:**\xe5\xbc\xba\xe5\x88\xb6 `&amp;` [empty]() [link](https://example.com/?a=1&amp;b=2) &copy;";
    CHECK(!maiMarkdownParse(source, strlen(source), 1, capture, &c));
    CHECK(c.strong && c.code && c.link && strstr(c.text, "&amp;") && strstr(c.text, "\xc2\xa9"));
    memset(&c, 0, sizeof(c));
    source = " \t# literal\n- item\n\nlast  \n";
    CHECK(!maiMarkdownParse(source, strlen(source), 1, capture, &c));
    CHECK(!strcmp(source, c.text));
    memset(&c, 0, sizeof(c));
    source = "# head\n\n4. **ok**\n\n- [x] done\n- [ ] todo\n\n| A | B |\n|:---|---:|\n|1|2|\n\n```cpp\n\tvalue\n```\n";
    CHECK(!maiMarkdownParse(source, strlen(source), 0, capture, &c));
    CHECK(c.heading == 1 && c.ordered == 4 && c.tasks == 3 && c.headers == 2 && c.alignments == 4 && c.language == 1);
    CHECK(maiMarkdownParse(NULL, 1, 1, capture, &c) != 0);
    CHECK(!maiMarkdownParse("", 0, 1, capture, &c));
    CHECK(maiMarkdownParse(source, strlen(source), 0, cancel, NULL) == 7);
    CHECK(maiMarkdownParse(source, strlen(source), 0, NULL, NULL) != 0);
    puts("MaiMarkdown native tests passed");
    return 0;
}
