#pragma once
#include <QString>
class QWidget;

// Read-only projection of the tool payload. Never reopen or diff local paths
// submitted by a remote device. Unsupported or incomplete payloads stay raw.
namespace EditedFilesView {
QWidget* published(const QString& action,const QString& content,QWidget* parent);
bool supports(const QString& name);
QWidget* create(const QString& input, QWidget* parent);
}
