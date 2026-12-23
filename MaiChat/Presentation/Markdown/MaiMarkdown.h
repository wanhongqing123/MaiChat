// 文件作用：向原生展示层输出同一md4c解析器的语义事件，不引入平台类型或改写原文。
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum MaiMarkdownEventKind { MaiMarkdownEnterBlock = 1, MaiMarkdownLeaveBlock = 2, MaiMarkdownText = 3 };
enum MaiMarkdownBlockKind {
    MaiMarkdownOther = 0,
    MaiMarkdownParagraph = 1,
    MaiMarkdownHeading = 2,
    MaiMarkdownListItem = 3,
    MaiMarkdownQuote = 4,
    MaiMarkdownCodeBlock = 5,
    MaiMarkdownTableCell = 6,
    MaiMarkdownDivider = 7,
    MaiMarkdownDocument = 8,
    MaiMarkdownUnorderedList = 9,
    MaiMarkdownOrderedList = 10,
    MaiMarkdownTable = 11,
    MaiMarkdownTableHead = 12,
    MaiMarkdownTableBody = 13,
    MaiMarkdownTableRow = 14,
    MaiMarkdownTableHeaderCell = 15
};
enum MaiMarkdownStyle {
    MaiMarkdownStrong = 1,
    MaiMarkdownEmphasis = 2,
    MaiMarkdownCode = 4,
    MaiMarkdownStrike = 8,
    MaiMarkdownHTML = 16
};
typedef struct MaiMarkdownEvent {
    int kind;
    int block;
    int task;  // 0不是任务项；1未勾选；2已勾选。
    int headingLevel;
    int listStart;
    int listTight;
    int alignment;  // 0默认；1左；2居中；3右。
    uint32_t styles;
    const char* text;
    size_t textLength;
    const char* href;
    size_t hrefLength;
    const char* language;
    size_t languageLength;
} MaiMarkdownEvent;
typedef int (*MaiMarkdownCallback)(const MaiMarkdownEvent* event, void* context);

// 同步、可重入、无共享状态。source借用至调用结束；事件及其文本只在回调期间有效。
// inlineOnly非零时不识别块级语法，保留原始行/缩进供已有原生块布局使用；否则输出完整块事件。
// 完整模式的围栏代码保留未被容器/围栏缩进消耗的空格与tab；部分消耗的tab仅补剩余空格列。
// CRLF仍归一为LF；缩进代码块维持md4c默认行为，不承诺原始tab字节。
// 返回0表示成功；非0表示解析/分配失败或回调主动终止，调用方应丢弃本次部分结果。
// 回调返回任意非0值会立即终止后续事件，并将首个取消值作为此函数结果返回。
// 仅调用普通解析核心，不访问文件、网络或模型；不保存/更改输入或消息存储。
int maiMarkdownParse(const char* source, size_t length, int inlineOnly, MaiMarkdownCallback callback, void* context);

// Display-only UTF-8 input for a second full-document pass. Supply ascending
// byte offsets of plain paragraph line starts from the first parse. NULL keeps
// the original input. The caller frees the output buffer (not NUL-terminated).
char* maiMarkdownTableSource(const char* source, size_t length, const size_t* starts,
                             size_t count, size_t* outputLength);
#ifdef __cplusplus
}
#endif
