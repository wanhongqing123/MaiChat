# Android alignment with installed iOS 254

The user rejected the installed Android 4.0.3(288) main UI and explicitly requested alignment with iOS. This authorizes the existing iOS design as the reference; no new visual direction or permission gate is needed. Product writer: Root. iOS and released Desktop source stay unchanged.

Reproduction: ordinary Android main tabs, friend profile and chat composer/plus drawer. Expected: the same hierarchy and semantic colors as iOS254 in light/dark themes, with Android navigation/permissions retained. Owned iOS reference ZIP SHA `aa06f7ad8a0e1a18203419a67acb8a0681973c2c467cebfe3c9e17cd4aecc3ac` was verified. Reference image dates vary and are labeled; current source is authoritative. User photos are private evidence and must not become fixtures or enter commits.

Use local presentation changes rather than global popup/token changes or a page rewrite. Shared rows already use similar typography and avatars. Remove the plain navigation-button outline and normal settings-group popup contour; flatten contact rows, preserve pending-sync state and swipe/group callbacks. Use neutral Cloud page background while retaining its dedicated sky quota/card roles and blue glyphs. Friend profile uses the iOS sky message capsule and normal account typography.

Chat retains IME and explicit Android Send. Attachments remain available with a draft; both actions retain 44dp hit areas. Use the existing outlined speaker, pale fine control border, white input/tile surfaces, gray attachment glyphs and original attachment callbacks. Remove only the obsolete remote-diagnostics More action; preserve remote desktop and local diagnostics capabilities.

Do not change account data, login, Cloud control/data paths, models/JNI, recording handlers, supplier requests, shared Skill WIP, or the installed playback candidate's existing behavior. Its enhanced video verification remains incomplete and is not claimed fixed by UI work. Main authoring remains on main; preexisting WIP is preserved and explicitly bound in candidate inputs.

Acceptance: owned same-page light/dark captures for Messages, Chat/draft/plus, Contacts/Profile, My and Cloud root/folder; navigation/back, draft/attachment access, account-safe disabled actions, and no remote request when opening UI. Then ordinary signed full-JNI APK, signature/version/source-input hashes, data-preserving physical update and actual visual review. Installation/startup alone is insufficient UI acceptance.
