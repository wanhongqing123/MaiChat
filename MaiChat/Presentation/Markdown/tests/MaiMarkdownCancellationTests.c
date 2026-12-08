/* Verify cancellation after parsing has entered real blocks/text, including
 * multi-part entity emission. No callback may follow the first nonzero result. */
#include "MaiMarkdown.h"
#include <stdio.h>
#include <string.h>

typedef struct Scenario {
    const char* name;
    const char* source;
    int inlineOnly;
    int kind;
    int block;
    const char* prefix;
} Scenario;
typedef struct Cancellation {
    const Scenario* scenario;
    int code;
    int canceled;
    int callbacksAfterCancellation;
} Cancellation;

static int observe(const MaiMarkdownEvent* event, void* context) {
    Cancellation* state = context;
    const Scenario* scenario = state->scenario;
    if (state->canceled) {
        state->callbacksAfterCancellation++;
        return 0;
    }
    if (event->kind != scenario->kind || (scenario->block && event->block != scenario->block)) return 0;
    if (scenario->prefix) {
        size_t length = strlen(scenario->prefix);
        if (event->textLength < length || memcmp(event->text, scenario->prefix, length)) return 0;
    }
    state->canceled = 1;
    return state->code;
}

int main(void) {
    static const Scenario scenarios[] = {
        {"paragraph-enter", "first\n\nsecond", 0, MaiMarkdownEnterBlock, MaiMarkdownParagraph, NULL},
        {"paragraph-leave", "first\n\nsecond", 0, MaiMarkdownLeaveBlock, MaiMarkdownParagraph, NULL},
        {"document-leave", "first", 0, MaiMarkdownLeaveBlock, MaiMarkdownDocument, NULL},
        {"plain-text", "first\n\nsecond", 0, MaiMarkdownText, 0, "first"},
        {"inline-text", "first **second**", 1, MaiMarkdownText, 0, "first"},
        {"entity", "before &copy; after", 0, MaiMarkdownText, 0, "\xc2\xa9"},
        {"two-codepoint-entity", "before &NotEqualTilde; after", 0, MaiMarkdownText, 0, "\xe2\x89\x82"},
        {"raw-fenced-prefix", "```text\n\t  keep\n```\n\nafter", 0, MaiMarkdownText, 0, "\t"},
        {"fenced-body", "```text\n\t  keep\n```\n\nafter", 0, MaiMarkdownText, 0, "keep"},
        {"empty-code-leave", "```\n```\n\nafter", 0, MaiMarkdownLeaveBlock, MaiMarkdownCodeBlock, NULL}};
    static const int codes[] = {7, -5};
    int failed = 0;
    for (size_t index = 0; index < sizeof(scenarios) / sizeof(scenarios[0]); ++index) {
        for (size_t code = 0; code < sizeof(codes) / sizeof(codes[0]); ++code) {
            const Scenario* scenario = &scenarios[index];
            Cancellation state = {scenario, codes[code], 0, 0};
            int result =
                maiMarkdownParse(scenario->source, strlen(scenario->source), scenario->inlineOnly, observe, &state);
            int passed = state.canceled && result == state.code && !state.callbacksAfterCancellation;
            printf("%s code=%d result=%d canceled=%d later=%d %s\n", scenario->name, state.code, result, state.canceled,
                   state.callbacksAfterCancellation, passed ? "PASS" : "FAIL");
            failed += !passed;
        }
    }
    printf("cancellation cases=20 failures=%d\n", failed);
    return failed ? 1 : 0;
}
