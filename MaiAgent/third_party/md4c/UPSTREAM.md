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
