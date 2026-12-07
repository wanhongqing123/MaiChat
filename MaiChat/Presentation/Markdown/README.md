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

The wrapper and bundled md4c headers/sources must come from the same revision.
