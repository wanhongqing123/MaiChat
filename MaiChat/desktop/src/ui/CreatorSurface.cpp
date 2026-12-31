#include "ui/CreatorSurface.h"
#include "ui/ComposerResizeSplitter.h"
#include "ui/ComposerTextEdit.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QApplication>
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

namespace CreatorSurface {
namespace {
enum class Origin { Local, Computer, Phone, Tablet };

Origin sessionOrigin(const QString& slot) {
    if (slot.isEmpty()) return Origin::Local;
    if (slot == "ios_phone" || slot == "android_phone") return Origin::Phone;
    if (slot == "tablet") return Origin::Tablet;
    return Origin::Computer;
}

QIcon makeSessionIcon(Origin origin) {
    QIcon result;
    // Keep weight (On/Off) independent of presence (Normal/Disabled).
    const QColor ink("#a3a3a3");
    for (auto state : {QIcon::Off, QIcon::On}) {
        const bool selected = state == QIcon::On;
        QPixmap image(96, 96);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setWindow(0, 0, 24, 24);
        painter.setPen(QPen(ink, selected ? 2.8 : 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath detail;
        if (origin == Origin::Local) {
            QPainterPath bubble;
            bubble.moveTo(8, 19);
            bubble.lineTo(3, 21);
            bubble.lineTo(4.3, 16.6);
            bubble.cubicTo(-1, 10.4, 4.2, 3, 12, 3);
            bubble.cubicTo(17.7, 3, 22, 6.7, 22, 11.5);
            bubble.cubicTo(22, 17.6, 15.2, 21.7, 8, 19);
            bubble.closeSubpath();
            painter.drawPath(bubble);
            detail.moveTo(8, 9.5);
            detail.lineTo(16, 9.5);
            detail.moveTo(8, 13.5);
            detail.lineTo(10, 13.5);
        } else if (origin == Origin::Computer) {
            painter.drawRoundedRect(QRectF(4, 4, 16, 13), 2.5, 2.5);
            painter.setPen(QPen(ink, selected ? 3.8 : 3, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(2.5, 18.5), QPointF(21.5, 18.5));
        } else {
            const int side = origin == Origin::Phone ? 6 : 4;
            painter.drawRoundedRect(QRectF(side, 2, 24 - 2 * side, 20), 3, 3);
            detail.moveTo(10, 18);
            detail.lineTo(14, 18);
        }
        painter.setPen(QPen(ink, selected ? 2.5 : 1.8, Qt::SolidLine, Qt::RoundCap));
        painter.drawPath(detail);
        painter.end();
        result.addPixmap(image, QIcon::Normal, state);

        // Fade the completed outline once, including places where the laptop strokes meet.
        QPainter fade(&image);
        fade.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        fade.fillRect(image.rect(), QColor(0, 0, 0, 163));
        fade.end();
        result.addPixmap(image, QIcon::Disabled, state);
    }
    return result;
}
} // namespace

QIcon sessionIcon(const QString& deviceSlot) {
    // Cache both weights and presence modes per shape for scrolling and header updates.
    switch (sessionOrigin(deviceSlot)) {
        case Origin::Phone: {
            static const auto icon = makeSessionIcon(Origin::Phone);
            return icon;
        }
        case Origin::Tablet: {
            static const auto icon = makeSessionIcon(Origin::Tablet);
            return icon;
        }
        case Origin::Computer: {
            static const auto icon = makeSessionIcon(Origin::Computer);
            return icon;
        }
        default: {
            static const auto icon = makeSessionIcon(Origin::Local);
            return icon;
        }
    }
}

void setSessionOrigin(QLabel* label, const QString& deviceSlot, bool online) {
    QString name;
    switch (sessionOrigin(deviceSlot)) {
        case Origin::Local: name = QObject::tr("本机会话"); break;
        case Origin::Phone: name = QObject::tr("远端手机会话"); break;
        case Origin::Tablet: name = QObject::tr("远端平板会话"); break;
        case Origin::Computer: name = QObject::tr("远端电脑会话"); break;
    }
    if (!online) name += QObject::tr("（离线）");
    const int size = UiZoom::s(20);
    if (label->accessibleName() == name && label->width() == size) return;
    label->setObjectName("sessionOriginIcon");
    label->setAccessibleName(name);
    label->setToolTip(name);
    label->setFixedSize(size, size);
    label->setPixmap(sessionIcon(deviceSlot).pixmap(QSize(size, size), label->devicePixelRatioF(),
                online ? QIcon::Normal : QIcon::Disabled, QIcon::On));
}

static QIcon makeComposerActionIcon(bool stop, const QColor& color) {
    constexpr int kRender = 48;
    QPixmap pixmap(kRender, kRender);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    if (stop) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(14, 14, 20, 20), 3, 3);
    } else {
        // 与 IM 输入栏和移动端保持一致；18px 简单上箭头比复杂纸飞机更容易识别为发送。
        painter.drawLine(QPointF(24, 38), QPointF(24, 10));
        painter.drawLine(QPointF(13, 21), QPointF(24, 10));
        painter.drawLine(QPointF(35, 21), QPointF(24, 10));
    }
    painter.end();
    return QIcon(pixmap);
}

QString contextProgressStyle(int usedPercent) {
    const QString fill = usedPercent >= 90 ? QStringLiteral("#c62828")
        : usedPercent >= 70 ? QStringLiteral("#737373")
        : QStringLiteral("qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #1597d4, stop:1 #2563db)");
    return QStringLiteral("QProgressBar{background:#ededed;border:0;border-radius:2px;}"
                          "QProgressBar::chunk{background:%1;border-radius:2px;}").arg(fill);
}

int headerHeight() { return UiZoom::s(54); }

QWidget* headerDivider(QWidget* parent, const QString& name) {
    auto* line = new QFrame(parent);
    line->setObjectName(name);
    line->setFixedHeight(UiZoom::s(1));
    UiPalette::setStyleSheet(line, QStringLiteral("background:#dedede;border:0;"));
    return line;
}

QHBoxLayout* header(QWidget* head) {
    UiZoom::setStyle(head,
                     QStringLiteral("QWidget#%1{background:#ffffff;border-bottom:1px solid #dedede;}").arg(head->objectName()));
    auto* headRow = new QHBoxLayout(head);
    head->setFixedHeight(headerHeight());
    headRow->setContentsMargins(UiZoom::s(16), UiZoom::s(8), UiZoom::s(16), UiZoom::s(8));
    headRow->setSpacing(UiZoom::s(8));
    return headRow;
}
QPushButton* more(QWidget* parent) {
    auto* moreButton = new QPushButton(QStringLiteral("⋯"), parent);
    moreButton->setObjectName(QStringLiteral("agentMoreActions"));
    moreButton->setAccessibleName(QStringLiteral("更多"));
    moreButton->setCursor(Qt::PointingHandCursor);
    moreButton->setFixedSize(UiZoom::s(34), UiZoom::s(34));
    UiPalette::setStyleSheet(moreButton,
        UiZoom::scaleQss(QStringLiteral("QPushButton{background:#f5f5f5;border:none;border-radius:8px;"
                                        "color:%1;padding:5px 9px;}QPushButton:hover{background:#f0f0f0;}")
                             .arg(QStringLiteral("#737373"))));
    return moreButton;
}
void editor(ComposerTextEdit* editor) {
    // Keep the empty composer visually blank while labelling it for screen readers.
    editor->setAccessibleName(QStringLiteral("消息输入框"));
    editor->setMinimumHeight(UiZoom::s(96));
    editor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    UiZoom::setStyle(editor, QStringLiteral(R"(
        QTextEdit {
            border:1px solid %1;
            border-radius:14px;
            background:#ffffff;
            color:%2;
            padding:10px 52px 10px 13px;
        }
        QTextEdit:focus { border-color:#b3b3b3; }
    )")
                                           .arg(QStringLiteral("#d4d4d4"), QStringLiteral("#171717")));
    QFont editorFont = editor->font();
    editorFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
    UiZoom::setFont(editor, UiZoom::TextRole::Body, editorFont);
}
void attach(QPushButton* attachMedia) {
    attachMedia->setAccessibleName(QStringLiteral("添加文件"));
    attachMedia->setToolTip(QStringLiteral("添加文件"));
    attachMedia->setCursor(Qt::PointingHandCursor);
    attachMedia->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    UiZoom::setStyle(
        attachMedia,
        QStringLiteral("QPushButton{border:0;border-radius:18px;background:#f5f5f5;color:#171717;font-size: @heading1;}"
                       "QPushButton:hover{background:#ededed;}"
                       "QPushButton::menu-indicator{image:none;width:0px;}"));
}
QVBoxLayout* actionPanel(QFrame* actionPanel) {
    actionPanel->setProperty("creatorActions", true);
    actionPanel->setProperty("maichatPopupSurface", true);
    actionPanel->setProperty("maichatPopupRole", QStringLiteral("message"));
    actionPanel->setFixedWidth(UiZoom::s(288));
    UiZoom::setStyle(actionPanel, QStringLiteral(R"(
        QFrame[creatorActions="true"] { background:#ffffff; border:1px solid #dedede; border-radius:12px; }
        QFrame[creatorActions="true"] QPushButton { background:transparent; border:0; color:#171717;
                                             text-align:left; padding:0 12px; font-size: @detail;
                                             border-radius:8px; }
        QFrame[creatorActions="true"] QPushButton:hover { background:#f5f5f5; }
        QFrame[creatorActions="true"] QPushButton:focus { border:1px solid #171717; }
        QFrame[creatorActions="true"] QPushButton#agentEffortSection,
        QFrame[creatorActions="true"] QPushButton#agentPolicySection,
        QFrame[creatorActions="true"] QPushButton#agentChooseWorkspaceButton { padding:0; }
        QFrame[creatorActions="true"] QPushButton#agentChooseWorkspaceButton {
            color:#171717;
        }
        QFrame[creatorActions="true"] QPushButton#agentChooseWorkspaceButton:hover {
            background:#f5f5f5;
        }
        QFrame[creatorActions="true"] QPushButton#agentOpenWorkspaceButton {
            color:#525252; text-align:center; padding:0; font-size: @body;
        }
        QFrame[creatorActions="true"] QPushButton:checked {
            background:#f0f0f0; color:#171717; font-weight:600;
        }
        QFrame[creatorActions="true"] QPushButton#agentClearConversation { color:#c62828; }
        QFrame[creatorActions="true"] QPushButton#agentClearConversation:hover { background:#f5f5f5; }
        QPushButton:disabled { color:#a3a3a3; }
    )"));
    auto* actionLayout = new QVBoxLayout(actionPanel);
    actionLayout->setContentsMargins(UiZoom::s(8), UiZoom::s(8), UiZoom::s(8), UiZoom::s(8));
    actionLayout->setSpacing(UiZoom::s(2));
    return actionLayout;
}
QPushButton* summary(QFrame* actionPanel, const QString& name, const QString& title, const QString& initial,
                                     QLabel** currentValue) {
        auto* row = new QPushButton(actionPanel);
        row->setObjectName(name);
        row->setAccessibleName(title + QStringLiteral("：") + initial);
        row->setCursor(Qt::PointingHandCursor);
        row->setFixedHeight(UiZoom::s(54));
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(12), 0);
        layout->setSpacing(UiZoom::s(10));
        auto* textColumn = new QVBoxLayout;
        textColumn->setContentsMargins(0, 0, 0, 0);
        textColumn->setSpacing(UiZoom::s(2));
        auto* label = new QLabel(title, row);
        UiZoom::setStyle(
            label, QStringLiteral(
                       "QLabel{background:transparent;border:0;color:#171717;font-size: @detail;font-weight:600;}"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        textColumn->addWidget(label);
        auto* value = new QLabel(initial, row);
        UiZoom::setStyle(value,
                         QStringLiteral("QLabel{background:transparent;border:0;color:#737373;font-size: @metadata;}"));
        value->setAttribute(Qt::WA_TransparentForMouseEvents);
        textColumn->addWidget(value);
        layout->addLayout(textColumn, 1);
        auto* arrow = new QLabel(QStringLiteral("›"), row);
        UiZoom::setStyle(arrow,
                         QStringLiteral("QLabel{background:transparent;border:0;color:#a3a3a3;font-size: @heading3;}"));
        arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(arrow);
        *currentValue = value;
        return row;
    }
void position(QFrame* actionPanel, QPushButton* moreButton) {
        actionPanel->adjustSize();
        QPoint position = moreButton->mapToGlobal(
            QPoint(moreButton->width() - actionPanel->width(), moreButton->height() + UiZoom::s(6)));
        QScreen* screen = QGuiApplication::screenAt(position);
        if (!screen) screen = QGuiApplication::primaryScreen();
        if (screen) {
            const QRect available = screen->availableGeometry();
            position.setX(qBound(available.left(), position.x(), available.right() - actionPanel->width() + 1));
            if (position.y() + actionPanel->height() > available.bottom())
                position.setY(moreButton->mapToGlobal(QPoint(0, 0)).y() - actionPanel->height() - UiZoom::s(6));
        }
        actionPanel->move(position);
    }
void send(QPushButton* button) {
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    button->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
    button->setText(QString());
    button->setIcon(makeComposerActionIcon(false, UiPalette::resolveColor(QColor(QStringLiteral("#ffffff")))));
    button->setToolTip(QStringLiteral("发送消息"));
    button->setAccessibleName(button->toolTip());
    UiPalette::setStyleSheet(button,
        UiZoom::scaleQss(QStringLiteral("QPushButton{background:%1;color:#ffffff;"
                                        "border:none;border-radius:18px;padding:0;}"
                                        "QPushButton:hover{background:#171717;}"
                                        "QPushButton:pressed{background:#171717;}"
                                        "QPushButton:disabled{background:#d4d4d4;"
                                        "color:#f5f5f5;}")
                             .arg(QStringLiteral("#171717"))));
}
void stop(QPushButton* button) {
    button->setAccessibleName(QStringLiteral("停止当前任务"));
    button->setToolTip(QStringLiteral("停止当前任务"));
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    button->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
    button->setIcon(makeComposerActionIcon(true, QColor(QStringLiteral("#c62828"))));
    UiPalette::setStyleSheet(button, UiZoom::scaleQss(
        QStringLiteral("QPushButton{background:#f5f5f5;border:1px solid #d4d4d4;border-radius:18px;}"
                       "QPushButton:hover{background:#ededed;}")));
}

bool isCornerStop(const QPushButton* button) {
    return button->property("cornerStop").toBool();
}

void setCornerStop(QPushButton* button, bool stopping) {
    if (isCornerStop(button) == stopping) return;
    // A receipt can change the action while the pointer is pressed.
    // Never turn release of a pending send into a click on Stop.
    button->setDown(false);
    if (stopping) stop(button);
    else send(button);
    button->setProperty("cornerStop", stopping);
}

ComposerResizeSplitter* splitter(QWidget* parent, QWidget* conversationSurface, QWidget* composerHost) {
    auto* messageComposerSplitter = new ComposerResizeSplitter(parent);
    messageComposerSplitter->setChildrenCollapsible(false);
    UiPalette::setStyleSheet(messageComposerSplitter,
        QStringLiteral("QSplitter::handle{background:transparent;}"
                       "QSplitter::handle:vertical{height:1px;}"
                       "QSplitter::handle:hover{background:transparent;}"));
    messageComposerSplitter->addWidget(conversationSurface);
    messageComposerSplitter->addWidget(composerHost);
    messageComposerSplitter->setStretchFactor(0, 1);
    messageComposerSplitter->setStretchFactor(1, 0);
    messageComposerSplitter->setSizes(QList<int>() << UiZoom::s(620) << UiZoom::s(140));
    return messageComposerSplitter;
}
}  // namespace CreatorSurface
