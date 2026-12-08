# Shared native fenced-code whitespace and cancellation

2026-12-08, Windows11, clang22 with the existing MSVC14.44 environment. Base source
is b356f7934c967657556a45d568412b5958cf93b6. Android's migration to the shared
parser exposed a code-copy contract issue before native acceptance: full-mode
`maiMarkdownParse` expanded leading fenced-code tabs to spaces.

## Reproduction and minimal contract

Owned in-memory input:

```text
source fence body bytes: 09 20 20 6b 65 65 70 09 69 6e 73 69 64 65 0a
old emitted body bytes:  20 20 20 20 20 20 6b 65 65 70 09 69 6e 73 69 64 65 0a
```

md4c had classified indentation columns correctly, but its verbatim emitter
materialized all remaining indentation as spaces. The shared adapter cannot
recover exact tabs after that information is lost; adding a second Android fence
scanner or Java parser would duplicate syntax ownership.

The opt-in `MD_FLAG_PRESERVE_FENCED_CODE_WHITESPACE` recovers only whitespace
already classified by md4c's validated line start and remaining-column metadata.
It follows the existing desktop CodeCopy column-cut rule. Container markers and
fence indentation stay consumed. A whole unconsumed tab remains a tab; if syntax
consumes part of a tab, only its remaining columns become spaces. Existing LF
normalization stays in place. Indented-code/HTML/default consumers retain their
old behavior. `MaiMarkdown.c` enables the flag explicitly; there is no new C API
field, platform dependency or persisted-source rewrite.

The isolated-copy29-case matrix first produced18 raw-whitespace failures, then
29/0 with the option. Default direct-parser code and complete HTML were identical
before/after for all29 cases. Formal `MaiMarkdownCodeWhitespaceTests.c` now keeps
those default outputs as byte-exact goldens as well as asserting native/opt-in
code bytes. Coverage includes indent0..3, partial/whole tabs, quotes/lists/nesting,
blank-only code, CRLF, tilde fences, EOF and indented-code boundaries.

## Review-found cancellation boundary

Independent review also found an existing adapter error: md4c's nested MD_CHECK
propagates negative errors only, while the adapter returned a client's positive
cancel code unchanged. Mid-document cancellation could receive later callbacks
and even return0. The old test canceled at DOC ENTER and missed that path.

New20-case positive/negative tests reproduced8 failures: plain/paragraph/fenced
positive cancellation continued, and entity expansion could emit later events.
The adapter now saves the first nonzero client result, returns a negative value
internally to stop md4c, and returns the saved client value after cleanup. All
event paths share that dispatcher; entity emission cannot overwrite the original
cancel code or call the client again. No callback protocol signature changed.

## Verification and remaining platform work

- Real source, three formal C tests: original suite,29-case whitespace/default
  matrix and20-case cancellation suite; plain and AddressSanitizer builds all
  compiled and exited0 (**6/6**), with no sanitizer output.
- Same vendor source/header in the Windows consumer: freshly built and ran
  MaiRuntimeTests, MaiCoreTests, MaiModelClientTests, MaiTurnRunnerTests,
  MaiToolTests, MaiToolLoopTests, MaiPermissionTests and MaiStoreTests:
  **8/0**,150.08seconds. These link the single existing md4c library with defaults.
- Source identities, exact compiler commands, original RED output and final
  binary hashes are in `.cache/android-shared-markdown-history-20261208/` under
  `fenced-tabs-probe/`, `raw-code-proposal/`, `cancel-red/`, `real-capi-final/`.
  Core evidence is `.cache/windows-post506-20261208/` under
  `shared-remote-build-r2.*` and `core-eight-shared-whitespace-*`.

The combined consumer's first build stopped on an unrelated missing QScrollBar
include in the new remote history UI; its log remains and is not counted as a
test pass. The fixed include build completed before the eight Core tests. A
noninvasive stack query was attempted near the long model-test completion, but
the test had already exited successfully; no stack sample was obtained or used
as a diagnosis.

This is shared C contract verification, not iOS or Android device acceptance.
Android JNI/rendering/copy and Mac/iOS consumption remain their independent
platform checks. Public5.0.6 assets, normal installed Apps and paused Skill/Qt WIP
were not changed by this shared batch.
