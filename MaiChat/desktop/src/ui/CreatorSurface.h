#pragma once

#include <QIcon>
#include <QString>
class QWidget;
class QVBoxLayout;
class QHBoxLayout;
class QPushButton;
class QLabel;
class QFrame;
class ComposerTextEdit;
class ComposerResizeSplitter;

// The Creator owns one set of geometry, typography, action icons and popup
// controls. The source supplies content and connects actions to its own leases.
namespace CreatorSurface {
// An empty slot denotes a local session. The sidebar and context header use the same symbols.
QIcon sessionIcon(const QString& deviceSlot);
void setSessionOrigin(QLabel* label, const QString& deviceSlot, bool online = true);
QString contextProgressStyle(int usedPercent);
// The header includes its bottom rule, whether painted or a separate widget.
int headerHeight();
QWidget* headerDivider(QWidget* parent, const QString& name);
QHBoxLayout* header(QWidget* head);
QPushButton* more(QWidget* parent);
QVBoxLayout* actionPanel(QFrame* panel);
QPushButton* summary(QFrame* panel, const QString& name, const QString& title, const QString& initial, QLabel** value);
void position(QFrame* panel, QPushButton* anchor);
void editor(ComposerTextEdit* editor);
void send(QPushButton* button);
void stop(QPushButton* button);
// Connector rooms use one corner action. The editor's Return shortcut
// remains a separate submit path for follow-ups during a running turn.
void setCornerStop(QPushButton* button, bool stopping);
bool isCornerStop(const QPushButton* button);
void attach(QPushButton* button);
ComposerResizeSplitter* splitter(QWidget* parent, QWidget* transcript, QWidget* composer);
}  // namespace CreatorSurface
