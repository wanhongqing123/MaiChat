# Creator TLS recovery and typed retry progress

## Field identity and reproducible failure

2026-12-08. Mac passively verified the user's running App as5.0.6, PID14910,
`/Applications/MaiChat.app`, EXE SHA-256
`13c74d4dab472c1ecbda8bf4ff711757e87f7630bae40792820115811b428acb`.
It matches the public5.0.6 manifest, binding the field source to
bc6519ad2ed4e68f578c055dd402f745b3019c82. The retry-related source is unchanged
between that release and the pre-fix main01521770.

The supplied screenshots alternate `curl: SSL connect error` and
`curl: Failure when receiving data from the peer`. Fourteen referenced failed
terminal records independently contain the corresponding35/56 text. Their
reported1–53second durations are whole-turn times, not individual request or
retry counts. Existing logs and those terminal records lack attempt, output,
HTTP status and provider-host facts; absence of such records does not prove that
curl56 never retried. No real request was replayed to collect this evidence.

The confirmed classification defect is in `MaiResponsesClient::isRetryable`:
curl35 was missing. A typical handshake failure therefore became Network with no
retry advice, and `requestWithRecovery` returned immediately. Curl56 was already
eligible for bounded recovery. The underlying customer's TLS/receive-path cause
has not been established by the screenshots or this source defect.

## Minimal fix and controlled RED/GREEN

Only curl35 was added to the existing bounded transient set. It was not added to
the distinct verified-unsent continuous connection-wait set. Certificate/client
identity failures58/60 remain excluded. Retry budgets, delays and sent-POST
network-generation rules are unchanged.

An owned loopback TLS listener rejects an actual ClientHello with a fatal internal
error, then can accept a trusted subsequent connection. Original product RED:
attempts1, rejected1, HTTP POSTs0, exact35 message, retry-advice absent; the advice
assertion fails. Fixed product GREEN, existing `MaiModelClientTests --tls-retry`:

- One35 followed by success automatically recovers the same request.
- Persistent35 with an owned budget2 makes exactly3 attempts.
- A trusted CA with deliberately mismatched hostname yields60 and is not retried.
- A five-second backoff cancels within500ms without another attempt.
- An already completed owned counter tool stays at one execution across a later
  handshake failure and recovery; its call/result remain in context.

The complete five-group selector exited0 in2.35seconds. The existing receive-stream
recovery selector also exited0 (77.03seconds). These are local synthetic transport
and real Agent tests, not a claim that the user's network or installed App changed.

## Typed progress contract

Core already emitted `ModelRequestRetrying`, but the hosts did not consume it.
`MaiModelRetryStatus` now carries attempt, limit, delayMs and waitingForConnection
in the existing `MaiEvent::modelRetry` optional. Session/turn identity stays on
the event. TurnRunner passes the actual wait mode; hosts must not parse English
detail or infer waiting from limit0. Existing detail text remains CLI compatible.

`MaiToolLoopTests --retry-domain` first compiled against the old event and failed
five logical assertions. After implementation it exited0, verifying the actual
emitter, bounded recovery and continuous connection waiting. Non-retry events
have no retry payload. The desktop and mobile host presentation is a separate
batch and is not claimed complete by this Core commit.

## Codex comparison and verification boundary

Reference is local Codex8b2c84ddccafe40dc0dc09f9f52bcbdc9dc45d66, not an assertion
that every installed Codex surface has that revision. Its provider settings use
additional HTTP request retries4 and stream reconnections5; they are distinct
budgets. Its backoff starts at200ms with exponential growth and jitter. MaiAgent
currently keeps its existing single retry-owner design and250ms default without
jitter. Full Agent parity is not established by a matching number5. The scoped
six-part matrix is retained in the task cache; WS fallback, different continuation
carriers and unverified cross-platform queue combinations are stated as differences
or remaining verification. [Codex provider settings](https://github.com/openai/codex/blob/8b2c84ddccafe40dc0dc09f9f52bcbdc9dc45d66/codex-rs/model-provider-info/src/lib.rs).

Windows/MSVC14.44 freshly rebuilt and ran the required eight Core suites:
Runtime, Core, ModelClient, TurnRunner, Tool, ToolLoop, Permission and Store,
**8/0**, CTest153.27seconds. TLS was explicitly enabled in the desktop's otherwise
separate ModelClient test target using the existing pinned OpenSSL targets and
repository test certificates. Missing TLS support fails the selector rather
than producing a skipped/false pass. No new dependency was introduced.

Evidence is `.cache/core-stream-failure-20261208/`: field receipt, audit/parity,
classification RED, TLS/stream/domain GREEN, exact input and binary hashes,
fresh build and eight-suite logs. The first test build failed on a nonexistent
test include; the corrected test then compiled and produced the genuine logical
RED. Desktop retry UI's initial missing-include build is likewise retained and
is not counted as a product test result.

No user desktop control, account/credential access, real model traffic, network
configuration change, running App replacement or public asset mutation occurred
in this batch. Mac/mobile builds and actual host progress UI need their own checks.
