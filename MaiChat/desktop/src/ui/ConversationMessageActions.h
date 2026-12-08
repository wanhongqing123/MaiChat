#pragma once

#include <QIcon>
#include <QColor>
#include <QString>
#include <functional>

class QAction;
class QWidget;
class ActionPopup;

// One IM action order/icon policy, shared by message bodies and attachments.
// Building a menu does not open it. Callbacks execute only on explicit action;
// the owner suppresses delivery after its row/page has been destroyed.
namespace ConversationMessageActions {
enum class Icon { Forward, Link, Preview, Download };
QIcon icon(Icon kind, const QColor& color = {});
struct Callbacks {
    std::function<void()> reply;
    std::function<void()> forward;
    std::function<void()> copy;
    std::function<void()> copySource;
    std::function<void()> copyLink;
    std::function<void()> preview;
    std::function<void()> save;
    std::function<void()> selectAll;
};
void populate(ActionPopup& popup, QWidget* owner, const Callbacks& callbacks);
// File validation / full-resolution image decoding belongs on preparation I/O.
// Only clipboard publication and failure feedback return to the surviving row.
void copyImage(const QString& path, QWidget* owner);
void copyFile(const QString& path, QWidget* owner);
}  // namespace ConversationMessageActions
