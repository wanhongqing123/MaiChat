# Clean UI trial implementation plan

**Goal:** Apply the user-approved lighter chat/menu/task design across three hosts, remove the static creation-center header text, and preserve a clear rollback path.

**Approved reference:** `.cache/build-style-presets-20261130/design-review/chat-v2a.png` and `task-v2a.png`; user's later red box removes both “创作中心 / 工作助手” labels. These are design previews, not evidence of a running product.

**Scope:** Keep four build-time presets and existing typography preferences. Use neutral visible popup contours with modest shadow where supported, moderate corners, more consistent spacing/alignment, lighter secondary text, compact menu rows, and a clear dark primary action. Red remains for dangerous actions and small accents, not a whole ordinary popup outline. Preserve all original action, request, task, draft, owner, calendar, copy, paging, keyboard and account contracts. No database, API, signing, release or version changes.

**Rollback:** First commit the tested configuration foundation independently; preserve the prior 90aa source baseline and tested artifacts. Put approved visual changes in a separate commit so git revert can undo only the visual trial without rewriting history or touching user data. Do not claim an installed-app backup unless actually recorded.

- [ ] Preserve code/artifact rollback checkpoints; commit only owned configuration-foundation changes on main.
- [ ] Root: update shared preset palette/geometry to lighter neutral contours, preserve contrast checks and generator. Update Qt message menus and task editor presentation; static header labels only, preserve dynamic model/context/usage information.
- [ ] Android writer: apply approved chat/menu/task presentation, remove visible static creation title, preserve accessible labels and controls; preserve API/native media/build ownership. Ordinary build/relevant tests and owned actual previews.
- [ ] Mac writer: same iOS static-title removal and lighter custom menu/task presentation; preserve native date/keyboard/owner lifetime. Normal App/targeted tests and owned actual previews; normal Mac Qt consumer only after Root source freezes.
- [ ] Read-only review for semantic contracts and visual consistency; inspect real light/dark screenshots before declaring the trial ready.
- [ ] Restore formal capture-only TUs and default selected preset; normal final builds, relevant regressions and owned smoke/staging checks. Record explicit Android/device/signing limitations.
- [ ] Commit approved visuals independently, document exact revert commands/checkpoints, push main and bind source to final test artifacts. User installations remain unchanged until an installation action is concretely scoped.
