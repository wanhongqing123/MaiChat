# Dismiss the current failure when composing the next input

## Requested interaction

After an error is visible, accepted nonempty keyboard text, plain-text MIME input or an IME commit removes the red error immediately. Editing alone never sends a model request. Programmatic draft restore, formatting, deleting to empty and old asynchronous document work do not count as new input.

Dismissal is UI-only and bound to the currently visible failure's session/turn. Reopening or evicting a page in the same Panel must not resurrect a dismissed failure. A newly failed turn must still display its reason. The stored MaiTurnOutcome remains unchanged; restarting an App does not gain a new persistent dismissal database.

## Original-product RED

At e908, the unchanged product plus the new test TU failed4 checks: typing, text MIME, IME commit, and input after a live error before outcome persistence. The2 programmatic draft-restoration cases passed. Actual Cocoa widgets and owned synthetic models were used; no real provider or user App was involved.

## Implementation and validation

PromptEdit observes accepted keyboard input, text MIME insertion and committed IME text. It does not observe generic textChanged, so programmatic restore and old asynchronous document work cannot acknowledge a failure. Visible failure ownership travels with the page; the current live turn is captured before outcome persistence, and UI-only session/turn dismissal survives page eviction. A later failed turn has a different identity and is displayed normally.

The first candidate passed all selected cases except the text-MIME row. Qt6.12 wraps text drops in an outer edit block, so the document revision has not advanced while the virtual MIME insertion returns. The corrected text-MIME notification follows accepted editable nonempty text, including remote URL text and equal-length replacement, instead of that premature revision check. Local-file/image imports retain their previous paths and do not count as newly typed text.

The initial complete Mac App and component matrix passed28 cases, including the new typing/MIME/URL/IME, warm/LRU draft, early-live-error dismissal before persistence and the existing14 failure/error-lifecycle cases plus relevant attachment/drop/question coverage. Private-profile App smoke passed. Actual owned Cocoa screenshots show the error visible before input and absent while the unsent next draft remains in the composer. Original-product4 failures and the first-candidate MIME failure are preserved separately.

MIME verification uses the ordinary owned text-drop insertion entry, not the user's OS clipboard. IME commits are owned synthetic Qt events. This does not claim manual Finder dragging or a full OS input-method matrix.

Core, shared IM ComposerTextEdit, network transport, installed App and Release assets were not modified. No real API request or user database access occurred in this task. The separately authorized single API window from the previous investigation remains closed.


## Mixed image/text review correction

The28-case candidate still missed a legitimate text fallback: a MIME object may advertise image data while its actual QImage is null. The existing handler then declines the media and the shared Composer inserts its nonempty text. The old image-format exclusion therefore left the error visible despite actual new input. The same candidate with the added formal row reproduced4 passes/1 failure on Mac; Windows independently reproduced the positive failure with an owned test copy.

PromptEdit now observes the original handler's consumed result, without another image decode or import. Only unconsumed, accepted, nonempty text follows the input acknowledgement path; plain text retains priority over Markdown. A valid image or local file remains a media action and does not dismiss the error. Additional negative checks cover a null-image plus empty plain text/nonempty Markdown, actual completion of a valid image import and a valid local file.

The final normal Mac App/component build and private-profile smoke passed. The final formal TU passed29 cases with0 failures (11367ms). The28-case pass and null-image failure are retained as earlier evidence, not rewritten as final coverage. Mac supplied source and log evidence before Root integration, without a source commit or Release mutation. No real API request or user App change was performed.

## Independent Windows integration

The baseline is main e9080d7265c27996ee81f6e738a94bb0b28333c8. Root independently verified both23-entry manifests, all original/candidate/post raw bytes and the three source hashes. Read-only review found the mixed-image P2, and the final consumed-result correction closed it without a second decoder/import path.

On Windows11/MSVC2022/Qt6.12.0 with native windows QPA, the original e908 product and the initial test TU produced4 passes/4 failures. Adding the remote-URL row produced4 passes/5 failures on the same original product. The initial corrected candidate passed28 cases. A separate owned null-image/text fixture then proved the remaining defect: editor text equality passed before the red-notice assertion failed (2 initialization/cleanup passes,1 failure). The final formal test TU against that same candidate independently reproduced4 passes/1 failure, including passing valid-image import completion, file and empty-plain/Markdown guard checks. Original executables and logs are retained privately.

With the final product and unchanged formal TU, normal configure succeeded in40.410s, normal App/component build in39.402s, and the official run-tests-windows.ps1 wrapper passed29 cases with0 failures (QtTest12200ms). Final LF source SHA256 values:

- AgentChatPanel.cpp: 01fe4f24aa31a9f029dceb40556ca693437ea4c5eb48bae7ff4f71d8ea0ec6ad
- AgentChatPanel.h: f85702e606025580fe53cacba3bf658d3cb34bd11a72c32a037b4a4456f41da4
- AgentPanelSessionTest.cpp: 30b3afd84377152fc45b9474ecc3efdbc70b876916a8a53a57b4deb4cc747f57

The actual Windows test executable SHA256 is577307e900d4ed9d5b18aba9dd308a47446261feb8ea90cabf06bff406b318f1. Root inspected its actual owned screenshot: the red error is absent and the unsent next text remains. The normal App completed windeployqt/PE validation. A private staging directory and actual private ZIP extraction each passed the runtime verifier (3 binaries/116 imports) and clean-System32-PATH smoke with separate profiles and bound child image paths/PIDs. Both ran candidate App SHA256 eb8c19ffcc62b44b4a1a92d2c1462e1f5041db28703febd2f55b6f6a47746264. The candidate retains baseline version4.0.3 and is not a published replacement or installed update.

Windows evidence stays under .cache/error-dismiss-20261129; Mac binary hashes remain collaborator declarations because the binaries were not supplied for independent Root rehashing. No installed user process, database, release tag or asset was changed. Mobile UI and manual OS clipboard/input-method matrices were not tested by this desktop-only change. The prior real-provider window remains closed.
