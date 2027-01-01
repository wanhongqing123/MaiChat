#include "ui/ConversationMessageActions.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPolygonF>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include "ui/MessageContextMenu.h"
#include "widgets/ActionPopup.h"
#include "ui/AppMessageDialog.h"
#include "ui/DesktopRasterImage.h"

QIcon ConversationMessageActions::icon(Icon kind, const QColor& color) {
    QPixmap image(48, 48);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(color.isValid() ? color : UiPalette::resolveColor(QColor(QStringLiteral("#525252"))), 4,
                        Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    switch (kind) {
        case Icon::Recall: {
            // Circular undo arrow, distinct from the straight reply arrow.
            painter.drawArc(QRectF(9, 9, 30, 30), 150 * 16, -295 * 16);
            painter.drawPolyline(QPolygonF({QPointF(11, 7), QPointF(11, 17), QPointF(21, 17)}));
            break;
        }
        case Icon::Forward: {
            painter.drawPolyline(QPolygonF({QPointF(27, 10), QPointF(40, 22), QPointF(27, 34)}));
            painter.drawLine(QPointF(39, 22), QPointF(20, 22));
            QPainterPath bend;
            bend.moveTo(QPointF(20, 22));
            bend.cubicTo(QPointF(12, 22), QPointF(9, 28), QPointF(8, 38));
            painter.drawPath(bend);
            break;
        }
        case Icon::Link:
            painter.translate(24, 24);
            painter.rotate(-45);
            painter.drawRoundedRect(QRectF(-17, -6, 19, 12), 6, 6);
            painter.drawRoundedRect(QRectF(-2, -6, 19, 12), 6, 6);
            break;
        case Icon::Preview: {
            QPainterPath eye;
            eye.moveTo(8, 24);
            eye.quadTo(24, 8, 40, 24);
            eye.moveTo(8, 24);
            eye.quadTo(24, 40, 40, 24);
            painter.drawPath(eye);
            painter.drawEllipse(QRectF(19, 19, 10, 10));
            break;
        }
        case Icon::Download:
            painter.drawLine(QPointF(24, 9), QPointF(24, 27));
            painter.drawLine(QPointF(16, 20), QPointF(24, 28));
            painter.drawLine(QPointF(32, 20), QPointF(24, 28));
            painter.drawPolyline(QPolygonF({QPointF(9, 30), QPointF(9, 37), QPointF(39, 37), QPointF(39, 30)}));
            break;
    }
    painter.end();
    return QIcon(image);
}

void ConversationMessageActions::populate(ActionPopup& popup, QWidget* owner, const Callbacks& actions) {
    const QPointer<QWidget> alive(owner);
    const auto add = [&](const QString& title, const QIcon& image, const char* name,
                         const std::function<void()>& callback) {
        if (!callback) return;
        auto* action = popup.addAction(image, title);
        action->setObjectName(QString::fromLatin1(name));
        QObject::connect(action, &QAction::triggered, owner, [alive, callback, current = actions.isCurrent] {
            if (alive && current && current()) callback();
        });
    };
    add(QStringLiteral("引用"), MessageContextMenu::icon(MessageContextMenu::Icon::Quote), "messageReplyAction",
        actions.reply);
    add(QStringLiteral("转发"), icon(Icon::Forward), "messageForwardAction", actions.forward);
    add(QStringLiteral("撤回"), icon(Icon::Recall), "messageRecallAction", actions.recall);
    if ((actions.reply || actions.forward) && (actions.copy || actions.copySource || actions.copyLink ||
                                               actions.preview || actions.save || actions.selectAll))
        popup.addSeparator();
    add(QStringLiteral("复制"), MessageContextMenu::icon(MessageContextMenu::Icon::Copy), "messageCopyAction",
        actions.copy);
    add(QStringLiteral("复制原始数据"), MessageContextMenu::icon(MessageContextMenu::Icon::Copy),
        "copyOriginalDataAction", actions.copySource);
    add(QStringLiteral("复制链接"), icon(Icon::Link), "messageCopyLinkAction", actions.copyLink);
    add(QStringLiteral("预览"), icon(Icon::Preview), "messagePreviewAction", actions.preview);
    if (actions.save) {
        popup.addSeparator();
        add(QStringLiteral("保存到本地…"), icon(Icon::Download), "messageSaveAction", actions.save);
    }
    if (actions.selectAll) {
        popup.addSeparator();
        add(QStringLiteral("全选"), MessageContextMenu::icon(MessageContextMenu::Icon::SelectAll),
            "messageSelectAllAction", actions.selectAll);
    }
    MessageContextMenu::applyStyle(popup);
}

void ConversationMessageActions::copyImage(const QString& path, QWidget* owner, const std::function<bool()>& current) {
    if (!owner || !current || !current()) return;
    auto* watcher = new QFutureWatcher<QImage>(owner);
    const QPointer<QWidget> alive(owner);
    QObject::connect(watcher, &QFutureWatcher<QImage>::finished, owner, [watcher, alive, path, current] {
        const QImage image = watcher->result();
        watcher->deleteLater();
        if (!alive || !current()) return;
        if (image.isNull()) {
            AppMessageDialog::show(alive->window(), AppMessageDialog::Kind::Warning, QStringLiteral("复制失败"),
                                   QStringLiteral("图片缓存已不存在，无法复制。"));
            return;
        }
        auto* mime = new QMimeData();
        mime->setImageData(image);
        mime->setUrls({QUrl::fromLocalFile(path)});
        QApplication::clipboard()->setMimeData(mime);
    });
    watcher->setFuture(QtConcurrent::run([path] { return desktopReadRasterFile(path).image; }));
}

void ConversationMessageActions::copyFile(const QString& path, QWidget* owner, const std::function<bool()>& current) {
    if (!owner || !current || !current()) return;
    auto* watcher = new QFutureWatcher<bool>(owner);
    const QPointer<QWidget> alive(owner);
    QObject::connect(watcher, &QFutureWatcher<bool>::finished, owner, [watcher, alive, path, current] {
        const bool exists = watcher->result();
        watcher->deleteLater();
        if (!alive || !current()) return;
        if (!exists) {
            AppMessageDialog::show(alive->window(), AppMessageDialog::Kind::Warning, QStringLiteral("复制失败"),
                                   QStringLiteral("文件尚未下载完成或本地缓存已被清理。"));
            return;
        }
        auto* mime = new QMimeData();
        mime->setUrls({QUrl::fromLocalFile(path)});
        QApplication::clipboard()->setMimeData(mime);
    });
    watcher->setFuture(QtConcurrent::run([path] { return !path.trimmed().isEmpty() && QFileInfo(path).isFile(); }));
}
