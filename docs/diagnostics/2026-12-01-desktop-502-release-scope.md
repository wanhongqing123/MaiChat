# Desktop 5.0.2 release scope and pre-freeze evidence

## Reproduction and expected behavior

Use owned FakeRemoteIMClient contacts and messages, with no real account database or service connection. Click the ordinary message sidebar between five contacts with 80 Markdown messages each. Record synchronous click time, viewport capture after an event pass, and completion of the 30-row window. Drafts must remain per contact. This is separate from Creation's retained Agent session pages.

Insert an owned 4K image into the ordinary composer and continue typing. The document must reuse the decoded image while preserving the original file identity for sending. The decisive RED/GREEN paint/cacheKey evidence is recorded in the earlier composer diagnostic and commit 9d2b2057.

Open an ordinary conversation: the removed peer-diagnostics action must not leave an empty More button. The independent remote-desktop icon remains; tests must not invoke it or request peer logs. Creation's local tool reads only the running process's active log tail, without arbitrary paths or a directory scan.

## Windows pre-freeze observations

- Existing source base: 3f156c1380eb0df1b2d5ce79c63b3b8da7e4d4df plus the explicitly listed Desktop changes. The owned consumer checkout still had HEAD 5ec41b64 while its Desktop files were overlaid; pre-freeze runner metadata is checkout identity, not a claim that 5ec contains these changes. Final release evidence must bind a clean frozen checkout.
- Ordinary IM, Windows native Qt/Fusion, five contacts ×80 messages: second-round click 4.221–7.073ms; viewport paint/capture 11.087–15.027ms; all 30 rows 62.099–70.513ms. Cold first paint/capture was 82.373ms, complete 146.662ms. Includes actual sidebar clicks and per-peer draft assertions, not a production old/new comparison or a real-user acceptance claim.
- Ordinary IM still rebuilds rows on peer changes. Creation's 20-page cache and its earlier 473→74ms comparison must not be attributed to this path. This synthetic sample did not establish a slow ordinary-IM regression requiring a speculative new cache.
- Log-reader regression: a message with `Authorization:` followed by a timestamp-shaped continuation could evade record redaction. New writes escape CR/LF into one physical record; eligible reads begin at this process's open offset, reset on file rotation, and exclude unsafe legacy bytes. Tests cover forged boundaries, split token keys, whole-record redaction, strict arguments, cancellation, unavailable-before-install, foreign-file exclusion, and 64KiB/200-line limits.
- Tool suite: 29 passed, 0 failed. Menu/draft suite: 4 passed, 0 failed. Controller and protocol suites passed. All use owned data. Earlier compile error (missing registration host argument), an invalid synthetic second-writer append fixture, and a mistyped selector are retained in private logs; they are not relabeled as successful runs.
- Full Windows ZIP payload audit of 9d2: 262,044,890 bytes, 87 files; all 86 non-executable files match published 5.0.1 byte for byte. Embedded OCR/face/segmentation resources were also matched. There is no suspected 212MB missing-payload gap.

## Platform and release boundaries

Mac reported its previous seven Cocoa cases and outside-press nested menu pass after its desktop returned to the foreground. These are environment rechecks of preserved older binaries, not final 5.0.2 evidence. The release consumer must repeat against the frozen source and package.

Only Desktop is resumed. Android, iOS and the unfinished shared builtin-files Skill are excluded from this release change. The six committed built-in skills must be used unchanged. Old public 5.0.1 tag and assets remain untouched.

The release coordinator creates one draft and performs the final publication after Windows and macOS asset hashes and checks close. Native app startup, owned fixtures and package smoke do not prove every account, provider, display/DPI or media scenario. Historical rapid repeated fullscreen/HDR uncertainty is retained.
