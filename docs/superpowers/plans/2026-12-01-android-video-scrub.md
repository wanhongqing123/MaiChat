# Android Video Scrub Implementation Plan

**Goal:** Make ordinary local/Cloud Android video frames and time follow a held seek gesture, preserving playback state and exact final target.

**Architecture:** One latest-target main-thread controller beside the existing view; append two existing shared ffplay status fields through JNI. Reuse ordinary seek core and native surface, never replace player for a preview.

**Tech Stack:** Java/Android SeekBar+Handler, JNI, existing ffplay/Graphics, JUnit and ordinary ARM instrumentation.

- [ ] Add an owned dynamic clip and an instrumented retained-DOWN/MOVE case in `MaiFfplayPlaybackInstrumentedTest`. Run against the preserved normal dbbd APK on owned ARM; require actual pre-release position/frame to fail before product edit.
- [ ] Add pure orchestration tests for first preview,150ms latest-only reversal,native-busy deferral,exact release,cancel/generation/close,unavailable duration,old clock rejection. Keep frame evidence in native instrumentation rather than pretending a fake seek proves decoding.
- [ ] Implement `MaiFfplayScrubController` consumed by `MaiFfplayVideoView`; update held/pending displayed time, cancellation and invalidation on stop/replay/speed/path/owner lifetime. Guard delayed speed pause against replacement handles.
- [ ] Append seeking/seek_target_us to `MaiFfplayJni.cpp` video status; preserve existing indices and audio status. No shared Media edits.
- [ ] Run relevant unit/UI regressions and ordinary dual ABI build with source hashes. Preserve prior normal APK, test artifacts and RED log.
- [ ] Run identical native gesture case paused/playing/reversal/release, retain rotation/close and ordinary Cloud VOD fixture coverage. Inspect screenshots/recording and actual frames while finger remains down. Record unsupported PiP and any unverified Cloud boundary explicitly.
- [ ] Review final delta, commit Android independently, deliver exact and normal artifacts/manifest; Mac ARM consumer may run the ordinary driver. Keep iOS, Desktop501 and diagnostics-entry removal separate.
