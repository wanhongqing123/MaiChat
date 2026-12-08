# Finite model recovery timing

2026-12-08, Windows / MSVC 14.44. Reproduce with a transient model transport
failure and the ordinary default configuration. Expected: the existing recovery
owner uses a 200 ms exponential base with a 0.9..1.1 timing multiplier; provider
Retry-After remains a minimum. Cancellation remains prompt and completed tools
are not executed again because a request is retried.

## Reference and scope

Local Codex source `8b2c84ddccafe40dc0dc09f9f52bcbdc9dc45d66` and the custom
Multi-AI Code submodule `b2683c6df9` use the same 200 ms base and multiplier in
`model-provider-info/src/lib.rs` and `codex-client/src/retry.rs`.
Their request and stream budgets are distinct: four extra HTTP attempts and
five extra stream recoveries. MaiAgent retains its existing single recovery
owner and extra-five budget. This change aligns timing; it does not establish
complete Agent equivalence, add nested budgets or introduce WebSocket fallback.

Finite factory advice now carries `jitterRatio=0.1`. Explicit connection waits
retain zero jitter and their existing 5 s..60 s policy. Old aggregate advice and
old stored records default to zero jitter, preserving deterministic delays.
The optional record field `jitter_ratio` round-trips valid values and rejects
malformed/out-of-range values. Random sampling uses one private standard engine
per thread; entropy failure cannot throw a new error from recovery. The ordinary
pure calculation overload accepts an explicit unit sample for reproducible
checks. Delay is capped before applying the provider's minimum deadline.

No new recovery loop, transport classification, tool-release policy, permission,
event kind or host retry authority is introduced. The earlier bounded TLS35 fix
and typed reconnection status remain separate changes.

## Actual verification

Owned policy RED produced six logical failures against the former default and
missing jitter contract. `--retry-backoff` passed after implementation. The
focused record cases and full `MaiSessionRecordCodecTests` both exited 0.
Receipts and raw logs remain in `.cache/core-stream-failure-20261208/`.

The first broad timing run was **7 pass / 1 fail**. The direct connection-wait
cancel fixture assumed a request to a closed Windows loopback port had reached
the 5 s wait after a fixed 1200 ms sleep. Its connect timeout was only 1 s.
An independent single-attempt probe actually returned timeout28 with bounded
advice. A real Agent event likewise reported finite delay218/limit5/wait=false.
The direct loop started its second request at1229.69 ms, just before cancellation;
it then canceled promptly. The direct loop's intermediate error was not exposed,
so the separate probe is not presented as proof of that exact request's error.

Only the test precondition changed: a 3 s connect allowance, same-owned-port
preflight requiring connection-wait advice, a 3500 ms cancellation point before
the earliest 5 s wait deadline, and explicit Agent typed-event checks. The
original Canceled, one-attempt and <500 ms assertions remain. Finite retry delay
is zero in this fixture so an accidental bounded classification is exposed.
The old 1 s/1200 ms observer and initial failing logs remain available.

The stable owned probe returned connect7 with wait=true/base5000/jitter0.
The direct cancellation returned in about15 ms with one attempt. The actual
Agent event was wait=true/delay5000/limit0; it canceled with one attempt.
`stable-cancel-timeline.json` exited0, binary SHA-256
`55902b7a159e1d8cde49a2d4d4fb17203c815ddc66eefe3158dd25684d53ea50`.
The subsequent fresh registered eight Core suites passed **8/0** in159.53 s
(`timing-core-eight-r2.json`, including executable identities). This result does
not erase the first7/1 result. All requests were owned loopback fixtures.

The frozen private Mac hotfix remains source `a9857208` with its previous
250 ms policy. These results do not change that artifact or establish Mac/phone
runtime acceptance. No real provider request or paid model was replayed.
