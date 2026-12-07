# Ordinary IM sidebar resets while scrolling

## Report and reproduction

The 2026-12-07 user MOV is a 16.6-second macOS desktop recording (3024×1964,
30fps, 12,728,012 bytes, SHA-256
`2fa0e895abbfedc7d9d6b3b12bba67626a4daaef81cb6c1df27e6c5ce051a286`).
The left ordinary-IM conversation list repeatedly jumps upward while scrolling;
the right selected conversation remains unchanged. Frame-by-frame thumb analysis
records jumps around 5.3, 7.4, 8.3, 9.3, 10.4, 11.4, 12.6 and 13.4 seconds.
The recording does not identify the running App's source or EXE hash.

Expected: passive state refresh must preserve the visible conversation and its
pixel offset, including while holding the scrollbar. Actual new messages must
still reorder conversations/update unread; deliberate selection must still open
the chosen conversation and clear unread.

Independent Windows native RED used the original Qt product at
`0f2703e10ead48e7b83563572268ee353072944d`, with new owned tests only. Sixty
synthetic contacts, selected peer00, and a real handle drag produced:

```
before: value=960 first=peer12 top=-24 selected=peer00
after ordinary stateChanged: value=0 first=peer00 top=0 selected=peer00
```

That run returned **3 passed / 1 failed / 0 skipped**, including the independent
reorder/unread control. Original failure and before/after window captures remain.

## Cause and change

`RemoteIMApplication::stateChanged` reaches `MainWindow::refresh()` and then
`refreshContacts()`. That function cleared the QListWidget, recreated every row
and selected the active item again. It never preserved scroll position; blocked
signals kept the right conversation unchanged while the left viewport reset.

The activity bubble's own elapsed timer only repaints its label. Activity heartbeats
take a separate path, so the visible counter alone is not proof that the timer
caused the recording's repeated state updates. No particular uninstrumented SDK
callback is claimed as the recording's trigger.

The fix reuses list items by scoped group/peer identity, moving/removing only real
changes and selecting only when the current item actually differs. After ordinary
layout/filtering, it synchronously restores the same visible item/pixel offset;
the top remains at the top. There is no delayed restore that could overwrite a
subsequent user wheel/drag. Existing date, ordering, unread and delegate policies
remain in their original data-building path.

## Native verification

Windows 11 / Qt 6.12 / Release OFF/OFF build lane, `windows` QPA and owned profiles:

- Three consecutive refreshes retain `value=960 first=peer12 top=-24` exactly.
- A real pressed handle survives refresh, continues the same held drag and releases.
- A new nonselected message promotes its row while retaining the visible anchor,
  current peer and right title; actual row click then selects it and clears unread.
- Existing latest-message/tie ordering, unread, delegate rows and four zoom-level
  wheel/handle checks pass. Final selected run: **10 passed / 0 failed / 0 skipped**.
- Original displaced screenshot and final before/after screenshots were inspected.

Evidence root `.cache/scroll-jump-20261207/`: `video.json`, extracted source frames,
`scroll-timeline.json`, `red/`, and `green-r2/native-scroll-verified-*`.
One intermediate command misspelled the held-drag slot and reported a function-
not-found failure; its original log remains. The correctly named held slot and
the final complete focused selection both passed. A first combined composer/list
build also exposed a private/protected helper visibility error in the parallel
drop fix; it was corrected without changing the sidebar candidate, and its log
remains under `green/`.

Mac consumes the shared fix independently; Windows evidence does not establish
Mac runtime acceptance. Normal exact-source package/startup and additional drag
work are recorded separately when complete. User App/data and public 5.0.5 assets
have not been replaced by these owned tests.

## Source and normal-package binding

The sidebar product/test commit is `fb844e28`; final Windows build source
`005e4453a714c67c9f37f0a5ef991ca68a1218b8` adds the separately verified shared
composer drop fix. Candidate sidebar bytes are bound to that commit in
`.cache/video-drop-windows-20261207/final/candidate-to-commit-proof.json`.
Normal Release OFF/OFF and both staging/actual-ZIP bare-PATH smokes passed, with
EXE SHA-256 `0da69bf9c471781540c966b71e5a062039c2f9c26e8adc7ea1cbce4e9f29d813`.
Full payload, cleanup and deployment boundaries are in
`2026-12-07-windows-composer-video-drop.md`. Mac received the real source hashes
and original MOV for independent native reproduction; no Mac result is inferred
from this Windows proof.

Mac native acceptance subsequently arrived and was read back from peer commits
`2f5d6668d74ede7e8a076344ee4529a1947a09d6` / `fb8e4fddc860d640c2e5b0b595c3f1b86e2774ce`.
Its Cocoa sidebar selection passed **10/0/0**: before and three refreshes retained
value 914, peer11/top -50, selected peer00; held-drag and reorder/unread also passed.
The peer inspected its actual before/after captures and built/smoked normal Release
OFF/OFF successfully. See `2026-12-07-mac-sidebar-scroll-and-video-drop.md` for
its independent record. The result is attributed to the Mac operator, not a local
Windows execution; the user's running Mac App remains unchanged.
