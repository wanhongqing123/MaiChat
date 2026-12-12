# Windows shared-tool review: cancellation at queued UI dispatch

## Input and expected operation

2026-12-12, Windows 11 x64, MSVC 14.44, normal Release/OFFOFF cache
`.cache/r311/build-msvc`. Reviewed parent
`3bf180dbdf2bd923b86903a758d7f1323dba3b0d`, feature `f49f3a0bf`,
CodexAgent `ef8e9266a6f3aa1a9aec98bea436a08d31b85531`.
The incoming integrated receipt SHA256 is
`70317f9753b7712271a667cdefae58445fa40a0e853b6a03f9178d840f4f81c8`.
Its macOS results are context, not Windows acceptance.

For an approved send or reply, the worker may wait for the application thread.
If Stop or account-service revocation happens before the queued application
callback executes, the original IM sender must not receive the message. An
uncanceled invocation must still send normally. Cancellation cannot undo a
message that has already been admitted to the original sender.

## Deterministic reproduction

The new `queuedWriteChecksCancellationOnApplicationThread` control uses the
actual `MaiSharedToolService`, registered original IM tools and
`RemoteIMApplication`, with a fake IM client and owned temporary workspace.
A worker executes the approved tool; a test event filter applies Stop or
service revocation on its queued `MetaCall`, immediately before the real UI
callback. It does not use a model, real account, network send or timing sleep.
Both `maichat_send_text` and `maichat_reply_message` have a live positive
control and Stop/revoke negative controls.

On the unchanged product, both positive controls passed, but all four negative
controls actually reached the fake sender: **4 passed / 4 failed**, including
Qt setup/cleanup. Test binary SHA256
`f0a00f2f13a96755738062b846d4225f28289ae944a69c66d0adc743b3afaf52`.
The first fixture attempt omitted the required workspace and failed admission
before reaching the queue; that 2/6 log is retained separately and is not the
product reproduction.

## Cause and change

`MaiSharedToolService::executeCodex` checked cancellation before calling the
original tool. `MaiChatHostTool::execute` then used a blocking queued UI
invocation. Its UI callback did not recheck cancellation before reading state
or sending the message. Dropping the eventual result could not prevent that
side effect.

The original tool now checks the existing context cancellation token and
captured application query generation inside the UI callback, before its
operation switch. A canceled or changed-account call returns `Canceled`.
The original execution core, approval decisions, protocol, registry instances,
path checks and successful send behavior remain shared.

## Verification and evidence

After the five-line product change, the same six data rows passed:
**8/0/0**, 315 ms. Test binary SHA256
`db0220a1d45200e8d8ae2f7622d060cf948d958c3459129e023d01cb80f5159e`.
The complete original IM-tool suite also passed **33/0/0**, 12377 ms.
These runs used the reviewed parent plus the exact product/test changes in
this checkpoint; the parent HEAD in their receipts is not a clean-tree claim.

Raw build/run receipts remain under
`.cache/core-stream-failure-20261208/shared-tools-queued-cancel-*` and
`shared-tools-original-im-*`; Qt results are in
`.cache/windows-codex-20261212/shared-tools-queued-cancel-*.txt` and
`shared-tools-original-im-green.txt`. First failures are preserved.

The independent source-page suite passed 16/0 and three-source protocol suite
passed 3/0 on the integrated parent. Actual Windows native 14-tool model loops,
normal App packaging and safe staging/ZIP smoke are tracked separately; these
small controls do not replace them. No Mac/iOS/Android device, paid supplier,
real chat/cloud operation, user App install/restart, version or release change
is claimed by this checkpoint.
