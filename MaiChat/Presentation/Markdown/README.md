# Native Markdown presentation

This adapter emits synchronous UTF-8 block/text events from the existing md4c
core, with the desktop CJK strong-closer option enabled. It has no UI, network,
file access, JSON or model dependency. `MaiMarkdown.h` defines event lifetime,
callback cancellation and failure behavior; native hosts map events to their
own text/layout attributes. Original messages are never rewritten.

`inlineOnly` preserves raw block markers/line indentation for hosts that already
split blocks; full mode emits nested blocks including lists, task status,
heading level, table cells/alignment and fenced-code language. Entity decoding
uses md4c's existing renderer, including link attributes. Unknown HTML remains
literal; hosts may render a parser-provided `br` node as a line break.

Full-mode fenced-code text preserves unconsumed spaces/tabs using the parser's
own block boundaries. Container/fence indentation is still stripped; when that
boundary cuts through a tab, only the remaining columns become spaces. Existing
LF normalization applies to CRLF input. Indented-code blocks retain md4c's default
behavior; the raw-whitespace contract is specific to fenced code. Hosts copy
these code events directly rather than rescanning the original Markdown.

Each process must link one md4c implementation. iOS exports it from MaiChatCore
and excludes the duplicate archive from the App's aggregate static library;
Agent document tools resolve those same symbols. Android can link this adapter
to its existing `mai_md4c` target and project events through JNI. Do not add a
second CJK regular expression or rewrite persisted source.

Native regression (reuse the existing compiler, no extra dependency):

```sh
cc -g -fsanitize=address -I MaiChat/Presentation/Markdown -I MaiAgent/third_party/md4c \
  MaiChat/Presentation/Markdown/tests/MaiMarkdownTests.c \
  MaiChat/Presentation/Markdown/MaiMarkdown.c \
  MaiAgent/third_party/md4c/md4c.c MaiAgent/third_party/md4c/md4c-html.c \
  MaiAgent/third_party/md4c/entity.c -o /tmp/owned-mai-markdown-test
/tmp/owned-mai-markdown-test
```

Repeat that compiler invocation with
`tests/MaiMarkdownCodeWhitespaceTests.c` as the test input and a fresh output
path to run the29-case fenced-code/default-output matrix. Repeat with
`tests/MaiMarkdownCancellationTests.c` for20 positive/negative cancellation cases,
including text, entity expansion, raw code and block leaves. Each test uses the
same `MaiMarkdown.c` and single bundled md4c implementation. A canceled call emits
no further client events and returns the first nonzero client code.

The wrapper and bundled md4c headers/sources must come from the same revision.

For iOS and desktop full documents, a host can pass the UTF-8 offsets of plain
paragraph line starts to `maiMarkdownTableSource`. It supplies a display-only
input for one more md4c pass when a caption touches a pipe header or an explicit
numbered column report is present. Preserve the original source for copying
and storage. Never pass rendered strings, code blocks, or inline-only input.
