# Cloud and message UI refinement

Date: 2026-12-01, Asia/Shanghai. Source base: `49448281c2fb9dddca84e4e3cf5a868baf577313` plus this independent follow-up commit.

## Reproduction and expected result

On iOS, open Cloud: the static 我的云盘 heading is absent; folder navigation remains. Quota/upload bars and pause/continue use limited pale blue on neutral cards. Open accepted contacts: avatar/name rows have separators instead of enclosing boxes. Open a contact profile: 发消息 contrasts with its filled button. In an IM conversation, successful message checks use light green and the plus-panel actions use light tiles. The shared AI attachment panel retains its default appearance. No ordering, relationship, upload, navigation or message-delivery logic changes.

## Cause and scope

The earlier neutral palette made cloud progress, actions and large labels compete visually. Message receipts inherited the generic neutral success role. The profile button label inherited the root foreground instead of onAccent. Dedicated messageSent/cloudAction/cloudProgress roles isolate the approved functional-color exceptions. Only iOS consumes the cloud roles in this change; Android and Qt consume the sent-message role. Existing success/accent remain unchanged.

Cloud pause/continue previously had a minimum frame outside the Button label. Actual accessibility geometry exposed a 17-point label; the final hunk moves the minimum 44-point area and contentShape into that label, preserving its handler and identifier.

## Verification and evidence

- Root independently matched all nine iOS receipt inputs after LF normalization, including four product files, two ordinary UI test files, both shared JSON files and generated Swift. Windows JSON raw CRLF differs from the Mac LF bytes; the Git content and generated output agree.
- Generator: six existing tests passed; all-platform `--check` passed with classic selected. Before/post source manifests and two independent scope reviews cover the imported iOS source.
- Mac reported normal App build 43.842s; original AI attachment and IM menu slots passed in 12.016s and 11.047s. The new ordinary cloud-root/folder-return/profile test passed in both themes in 26.064s, including actual rendered button contrast. The existing Cloud TLS slot skipped because no local TLS service was available.
- Final Mac fixture-restored ordinary build-for-testing: exit 0, 30.775s. Four product and two ordinary test sources match the final receipt. CloudModel restored to base bytes. The actual Debug code dylib and formal test binary were checked for absence of private capture/model fixture methods.
- Actual owned light Cloud screenshot shows outline cloud, pale blue bars at 8/24 MB and 3/12 MB, and plain blue pause/continue. Actual owned light IM screenshot shows the green sent check and unchanged colored image. No real upload was invoked. Dark Cloud progress and IM attachment tiles were not successfully captured: the final private IM driver could not locate the album while the fixture plus button was disabled (exit 65); its log is retained. This is not recorded as a product regression pass.
- Android: ordinary ARM64 build and eight existing resource/outgoing/delivery tests passed; after the unused cloud-role additions, ordinary build and two resource tests passed again. Final APK SHA256 `905d053a0baecf109124337ed9e58f0ba62d7ffc3615c970f08e7c70c04b8b7d`. No installation or native MainActivity runtime validation this round.
- Qt: normal App plus main-window test target build exit 0 in 65.896s; existing sent-message rendering slot exit 0 in 2.261s, through the official Windows wrapper. No user profile or real provider activity.
- Windows follow-up packaging: staged normal App and actual ZIP extraction both passed bare-PATH `--smoke` with fresh owned profiles (PIDs 58212 and 35728). Executable: 191,079,936 bytes, SHA256 `35d88fb928f0f04bddeab0d3b5cfbeb3a5f0d07c4f2f674803645e99f51ab37f`; ZIP SHA256 `3ab5996515015bfeb5f845ce44c17413036d92dddf350b56a6f104fc8d495529`. These artifacts belong to product commit `df86ccb3bc733a0a2414b5b04ac6bbb4e56218fb`, not the previous trial.

Local detailed receipts are under `.cache/cloud-and-receipt-ui-20261201/` and `.maiagent/android-sent-receipt-qa/cloud-roles-v2/`. Mac final normal receipt v2 has simulator Debug dylib SHA256 `2b4cada3065be4caa97c481c299a72b95a71871cbf1873737128b91cbd102121` and formal UI binary SHA256 `43ed7244b4e254a6c63c883d0ef5435d7474368c186491c1f0faa3c006337a9b`.

## Device and rollback boundary

At source integration, the phone still runs the accepted 841983ab build, version 4.0.4/239. Its signed executable SHA256 is `6338cb666702d3c509fdc3172c04c0a697c20a68f6723988494e15352cb13245`; its preserved signed app is the direct rollback, alongside the older 239 package. This follow-up has not yet been installed or physically interacted with. Prepare a normal same-bundle signed candidate from the exact commit; establish that the user's uploads have finished or paused before restarting/updating the app. Do not pause/cancel transfers, uninstall or clear the container. Record installation and launch separately after they actually occur.

The exact df86 candidate is now prepared: ordinary device Release build exit 0 in 110.914s; strict signature verification exit 0; version 4.0.4/239 and existing bundle/Team/profile/keychain groups retained. Executable: 99,082,464 bytes, SHA256 `df2541949f6309928f130878f44c6c22b8a0abb667228a3a69611fae30499f79`. Mac preserved the complete signed candidate with 105 bundle-file fingerprints and confirmed six embedded skills. Root verified all six safe-proof members and the outer ZIP SHA256 `bf5276edcc0118511853ab0bc176c2f229da963dbfc3fdaeca52d992666f966b`. No device commands or installation have occurred. The user has been asked whether uploads have completed or paused; that answer remains pending.

### Completed installation

After the package-ready/upload-window question, the user directly replied “继续” to Mac; Mac proceeded under that instruction without manipulating transfers. Same-bundle update exit 0 in 62.718s; normal launch exit 0 in 0.379s, with no injected arguments/environment. Version remains 4.0.4/239. New PID13943 replaces the observed PID13909, and the launch executable path was asserted equal to the newly installed bundle path. Observations after 3 seconds and another 5 seconds both found the same PID at that new path. The installed candidate is source df86 and executable SHA256 df2541949f6309928f130878f44c6c22b8a0abb667228a3a69611fae30499f79.

Root checked all 14 safe-proof members and outer ZIP SHA256 `07c569d40527db6f9eaa20bd9cfb9344f6430d9402ebadb7102a79a79ab996e2`. Native raw JSON was processed in memory; the path equality assertions and raw-output hashes were retained, without exporting user contents or installed absolute bundle URLs. No uninstall/container clearing, user database audit, transfer/model/task actions, physical UI interaction or new screenshot was performed. This verifies installation, launch and short survival; it does not claim full physical UI acceptance. Both signed rollback packages retain their original hashes. The user was informed that the update is installed and ready to inspect.
