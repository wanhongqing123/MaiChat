// Account storage preparation keeps startup file I/O off the GUI thread and
// hands the open database to its owner without reopening it on the GUI thread.
#pragma once

#include <QString>
#include <functional>
#include <memory>

#include "MaiSqliteStore.h"

class QWidget;

QString accountAgentDirectory(const QString& ownerUserId);
QString agentDatabasePath(const QString& ownerUserId);

template <typename Store>
struct DesktopStoragePreparationResult {
    std::unique_ptr<Store> store;
    QString error;
    bool canceled = false;
};

// Desktop startup opens only IM. Native Codex owns its account catalog.
class LocalMessageDatabase;
using DesktopMessageStorageResult = DesktopStoragePreparationResult<LocalMessageDatabase>;
DesktopMessageStorageResult prepareDesktopMessageStorage(const QString& path, QWidget* parent = nullptr);

using DesktopAgentStoragePreparationResult = DesktopStoragePreparationResult<MaiSessionStore>;
using DesktopAgentStorageOpener = std::function<MaiResult<std::unique_ptr<MaiSessionStore>>(
    const QString&, const MaiSqliteStoreOpenOptions&)>;

// Runs a nested Qt event loop while the existing QtConcurrent pool opens the
// real backend. Slow opens show progress; quick opens avoid a flashing dialog.
DesktopAgentStoragePreparationResult prepareDesktopAgentStorage(
    const QString& databasePath, QWidget* parent = nullptr,
    DesktopAgentStorageOpener opener = {}, int progressDelayMs = 200);
