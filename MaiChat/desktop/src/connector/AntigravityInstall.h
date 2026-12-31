#pragma once
#include <QString>
#include <memory>

struct MaiDownloadCancel;

// Discovery never invokes a program. Only the local user can start or install it.
namespace AntigravityInstall {
QString locate();
QString managed();
bool verified(const QString& file);
// The UI owns the staging directory and performs the final rename only
// if the user has not canceled while the worker was verifying the file.
QString stage(const std::shared_ptr<MaiDownloadCancel>& cancel, const QString& directory);
QString unpack(const QString& directory);
}
