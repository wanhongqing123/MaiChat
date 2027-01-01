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
enum class Icon { Forward, Recall, Link, Preview, Download };
QIcon icon(Icon kind, const QColor& color = {});
struct Callbacks {
    // Required for business actions; a retained QWidget is not a source lease.
    std::function<bool()> isCurrent;
    std::function<void()> reply;
    std::function<void()> forward;
        std::function<void()> recall;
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
// isCurrent must be a GUI-only, side-effect-free source-generation read. It is
// checked before queuing and again after I/O, never called from the worker.
void copyImage(const QString& path, QWidget* owner, const std::function<bool()>& isCurrent);
void copyFile(const QString& path, QWidget* owner, const std::function<bool()>& isCurrent);
}  // namespace ConversationMessageActions
