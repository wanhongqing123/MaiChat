# Isolated package smoke startup, Windows, 2026-12-12

Windows delivery requires a bare-PATH `--smoke` from staging and the real ZIP
extraction. Before running it, source inspection found that smoke used the
normal application/organization identity for AppLog and QSettings. AppLog's
startup can rotate or purge that identity's daily logs. Changing USERPROFILE
alone is not a sufficient contract for native settings/known-folder isolation.
The old unsafe process was not launched merely to obtain a runtime RED, because
that could modify a user's production logs. No production log or token was read.

Only the existing smoke path changes: allocate fresh temporary INI settings,
enable QStandardPaths test mode and use a unique `MaiChatSmoke/Smoke-pid-time`
identity before installing the logger. The login dialog is marked
WA_DontShowOnScreen and still rejects after300ms instead of starting restore.
Ordinary startup, account login, model routes and the normal settings/log paths
are unchanged. No new library, public release, installation or user-App restart
is involved.

The actual current-source Windows candidate (not a mock startup function) was
packaged to private staging and a331,633,683B ZIP, then extracted. Its updated
DLL/helper passed the complete Windows native host17/0/0, and SourceView16/0.
The executable was launched from both real directories with only Windows and
System32 on PATH, using the windows QPA plugin. Both exited0 in about0.92s,
and PID-filtered native-window enumeration observed zero visible windows.
Both wrote logs only beneath the owned profile's
`AppData/Roaming/qttest/MaiChatSmoke/Smoke-pid-time/logs`; temporary settings used
that check's owned Temp parent. Login restore is not started by smoke.

The first checker incorrectly searched only SHGetKnownFolderPath's default
roaming location. Child exit/hidden-window checks passed, but the checker failed
to find logs already placed under its overridden owned APPDATA. The raw output
and failure are retained. The corrected checker reads the launched child's own
reported log path and requires it to stay in an allowed smoke namespace with
the correct PID, then verifies the log file exists. This was a checker-path
failure; no product behavior was weakened to pass it.

Receipts and raw output are under `.cache/windows-codex-20261212/`:
`smoke-current-stage2.json`, `smoke-current-zip2.json`, and their isolated profile
stdout logs. These candidate runs include the uncommitted smoke-path overlay;
final committed-source build/package receipts are recorded separately. Smoke
checks startup dependencies and safe initialization, not full user GUI, paid
provider behavior, mobile acceptance or closure of all performance issues.

Final committed-source runs used parent `cc1c01becce312bafc961477110e2062831a9d4e`
and module2e90. The final staging and real ZIP extraction each passed with bare
Windows PATH/windows QPA, exit0 and zero visible owned windows (about1.26/1.57s).
Reported log paths stayed inside each task profile's qttest smoke namespace;
no production log lookup was needed. Raw receipts are `smoke-final-stage.json`
and `smoke-final-zip.json`; `package-final.json` records an empty tracked source
diff, exact source/module, ZIP hash and native/App/notice identities. The verified
duplicate extraction was inventoried and removed after acceptance; the final
ZIP/staging and the small profile logs are retained.
