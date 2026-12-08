# md4c

Existing embedded dependency: mity/md4c release-0.5.2,
https://github.com/mity/md4c/tree/release-0.5.2 . License: LICENSE.md (MIT).
The library is tracked directly in this repository and remains at the existing version.

## Local patch: optional CJK strong closers (2026-12-07)

`MD_FLAG_CJK_STRONG_CLOSERS` allows a run of exactly two asterisks after
punctuation and before a CJK letter to close an existing emphasis span. This
supports chat labels such as a bold label ending in a fullwidth colon immediately
followed by Chinese prose, without rewriting the original Markdown or injecting
spaces. Existing escape, inline/fenced code and delimiter matching logic remains
responsible for parsing. Single asterisks, underscores and ASCII-only boundaries
are unchanged. The option is enabled explicitly by the desktop document and HTML
renderers; other md4c consumers keep the existing default behavior.

Regression coverage: desktop MarkdownDocumentTest and MarkdownRendererTest,
including CJK supplementary characters, source preservation, code and escapes.

## Local native presentation entry points (2026-12-08)

`MD_FLAG_INLINE_ONLY` feeds raw line bounds into the existing inline resolver,
without recognizing block syntax or rewriting the input. Native hosts that
already split headings/lists/code blocks can reuse the same emphasis, escape,
link and code handling. Default document parsing remains unchanged.

`md_entity_utf8` exposes the existing entity renderer as a borrowed UTF-8 output
callback so native attributed-text adapters do not maintain a second entity
lookup/decoder. Input is a parser-provided entity; unknown entities stay literal.

Both are opt-in and use the existing parser context cleanup. The shared native
adapter is `MaiChat/Presentation/Markdown/MaiMarkdown.c`; each call owns its
state and propagates callback cancellation without retaining input pointers.

## Local patch: optional fenced-code whitespace (2026-12-08)

`MD_FLAG_PRESERVE_FENCED_CODE_WHITESPACE` preserves unconsumed tabs in fenced
code emitted by the native presentation adapter. It uses block-parser line
positions and remaining indentation columns, following the existing desktop
`CodeCopy::indentation` rule. Container markers and opening-fence indentation
remain consumed. A tab partly consumed by syntax emits only its remaining
columns as spaces; a wholly unconsumed tab keeps its original byte. Blank fenced
lines are included, and existing CRLF-to-LF normalization remains unchanged.

The option is enabled explicitly by `MaiMarkdown.c`. Default md4c/HTML output,
HTML blocks and indented-code behavior remain unchanged. No platform rescanner,
new parser, C API field or persisted-message rewrite is introduced. Regression
coverage is `MaiMarkdownCodeWhitespaceTests.c`:29 cases including container
nesting, partial/whole tabs, fence indentation0..3, blank lines, EOF and unchanged
default code/HTML golden outputs.
