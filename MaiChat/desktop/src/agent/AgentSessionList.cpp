// 文件作用：桌面端创作中心和 Agent 会话；AgentSessionList 负责列表内容、选择状态和滚动行为，本文件给出其实现。
// 主要入口：refresh、setCurrent。
// 直接依赖：agent/AgentController.h、ui/UiZoom.h；实现与这些接口协作。
#include "ui/UiPalette.h"
#include "agent/AgentSessionList.h"

#include <utility>
#include <QDir>
#include <QFrame>
#include <QHash>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <QHBoxLayout>

#include "agent/AgentController.h"
#include "ui/CreatorSurface.h"
#include "ui/UiZoom.h"
#include "ui/MessageContextMenu.h"
#include "widgets/ActionPopup.h"

namespace {

// 配色取自 MainWindow.cpp，别在这儿另起一套。
const char* const kInkFaint = "#a3a3a3";
const char* const kLine = "#dedede";
const char* const kAccent = "#171717";
const char* const kAccentWash = "#f5f5f5";

// 来源标记只影响绘制，本机任务状态、会话归属和菜单路由保持独立。
constexpr int kConnectorDepth = Qt::UserRole + 14;
constexpr int kSessionOriginRole = Qt::UserRole + 13;

void setSessionIcon(QListWidgetItem& item, const QString& slot = {}) {
    item.setIcon(CreatorSurface::sessionIcon(slot));
    item.setData(kSessionOriginRole, true);
}

QRect sessionMenuRect(const QRect& itemRect) {
    const QRect row = itemRect.adjusted(UiZoom::s(30), UiZoom::s(2),
                                       -UiZoom::s(7), -UiZoom::s(2));
    return QRect(row.right() - UiZoom::s(32), row.center().y() - UiZoom::s(13),
                 UiZoom::s(27), UiZoom::s(27));
}

QRect deviceCreateRect(const QRect& itemRect) {
    const QRect card = itemRect.adjusted(UiZoom::s(7), UiZoom::s(3),
                                        -UiZoom::s(7), -UiZoom::s(3));
    return QRect(card.right() - UiZoom::s(110), card.center().y() - UiZoom::s(13),
                 UiZoom::s(24), UiZoom::s(27));
}

class SessionItemDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const bool header = !index.data(Qt::UserRole + 3).toString().isEmpty();
        const int depth = index.data(kConnectorDepth).toInt();
        if (header && depth) {
            // Connector-local rows have a shallow device / provider / session tree.
            // Only the provider rows reserve a trailing create button.
            const int y = option.rect.center().y();
            const int x = option.rect.left() + UiZoom::s(depth == 1 ? 27 : 45);
            if (option.state & QStyle::State_MouseOver) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(UiPalette::resolveColor(QColor("#eeeeee")));
                painter->drawRoundedRect(option.rect.adjusted(x - option.rect.left() - UiZoom::s(13),
                    UiZoom::s(2), -UiZoom::s(8), -UiZoom::s(2)), UiZoom::s(6), UiZoom::s(6));
            }
            if (depth == 2) {
                painter->setPen(UiPalette::resolveColor(QColor(kLine)));
                painter->drawLine(option.rect.left()+UiZoom::s(27), option.rect.top(),
                                  option.rect.left()+UiZoom::s(27), option.rect.bottom());
            }
            painter->save();
            painter->translate(x, y);
            if (index.data(Qt::UserRole + 8).toBool()) painter->rotate(-90);
            painter->setPen(QPen(UiPalette::resolveColor(QColor("#737373")), UiZoom::s(1.5),
                                 Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const int step = UiZoom::s(2);
            painter->drawPolyline(QPolygon{QPoint(-2*step,-step), QPoint(0, step), QPoint(2*step,-step)});
            painter->restore();
            int left = x + UiZoom::s(14);
            if (depth == 2) {
                const int size = UiZoom::s(18);
                qvariant_cast<QIcon>(index.data(Qt::DecorationRole)).paint(painter, left, y-size/2, size, size);
                left += size + UiZoom::s(8);
            }
            auto font = option.font;
            font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Detail));
            font.setWeight(QFont::DemiBold);
            painter->setFont(font);
            painter->setPen(UiPalette::resolveColor(QColor("#171717")));
            const auto title = option.rect.adjusted(left-option.rect.left(), 0,-UiZoom::s(48), 0);
            painter->drawText(title, Qt::AlignVCenter|Qt::AlignLeft,
                painter->fontMetrics().elidedText(index.data(Qt::UserRole+4).toString(), Qt::ElideRight, title.width()));
        } else if (header) {
            const QRect card = option.rect.adjusted(UiZoom::s(7), UiZoom::s(3),
                                                     -UiZoom::s(7), -UiZoom::s(3));
            painter->setPen(Qt::NoPen);
            painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f0f0f0"))));
            painter->drawRoundedRect(card, UiZoom::s(7), UiZoom::s(7));
            const bool collapsed = index.data(Qt::UserRole + 8).toBool();
            const int arrowX = card.left() + UiZoom::s(14);
            const int centerY = card.center().y();
            painter->setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))), UiZoom::s(2)));
            if (collapsed) {
                painter->drawLine(arrowX - UiZoom::s(2), centerY - UiZoom::s(3),
                                  arrowX + UiZoom::s(2), centerY);
                painter->drawLine(arrowX + UiZoom::s(2), centerY,
                                  arrowX - UiZoom::s(2), centerY + UiZoom::s(3));
            } else {
                painter->drawLine(arrowX - UiZoom::s(3), centerY - UiZoom::s(2),
                                  arrowX, centerY + UiZoom::s(2));
                painter->drawLine(arrowX, centerY + UiZoom::s(2),
                                  arrowX + UiZoom::s(3), centerY - UiZoom::s(2));
            }
            const int count = index.data(Qt::UserRole + 5).toInt();
            const bool remote = index.data(Qt::UserRole + 7).toBool();
            QFont font = option.font;
            if (remote && index.data(Qt::UserRole + 6).toBool()) {
                const QRect add = deviceCreateRect(option.rect);
                painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#171717"))));
                font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Title));
                font.setBold(false);
                painter->setFont(font);
                painter->drawText(add, Qt::AlignCenter, QStringLiteral("+"));
            }
            const int countWidth = UiZoom::s(count >= 10 ? 26 : 22);
            const QRect badge(card.right() - countWidth - UiZoom::s(8),
                              centerY - UiZoom::s(10), countWidth, UiZoom::s(20));
            painter->setPen(Qt::NoPen);
            painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#dedede"))));
            painter->drawRoundedRect(badge, UiZoom::s(10), UiZoom::s(10));
            font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
            font.setBold(true);
            painter->setFont(font);
            painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))));
            painter->drawText(badge, Qt::AlignCenter, QString::number(count));
            int textRight = badge.left() - UiZoom::s(8);
            if (remote) {
                const bool online = index.data(Qt::UserRole + 6).toBool();
                // Presence is a small semantic dot, separate from the neutral count.
                const int diameter = UiZoom::s(4);
                const QRect status(textRight - diameter, centerY - diameter / 2,
                                   diameter, diameter);
                painter->setPen(Qt::NoPen);
                const bool reconnecting = index.data(Qt::UserRole + 9).toJsonObject()["syncReconnecting"].toBool();
                painter->setBrush(online ? QColor(QStringLiteral("#34c759")) :
                    reconnecting ? QColor(QStringLiteral("#e59b24")) :
                                   UiPalette::resolveColor(QColor(QStringLiteral("#a3a3a3"))));
                painter->drawEllipse(status);
                textRight = status.left() - UiZoom::s(8);
                if (online) textRight = deviceCreateRect(option.rect).left() - UiZoom::s(5);
            } else {
                textRight = deviceCreateRect(option.rect).left() - UiZoom::s(5);
            }
            const QRect title(card.left() + UiZoom::s(28), card.top(),
                              textRight - card.left() - UiZoom::s(28), card.height());
            font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
            font.setBold(true);
            painter->setFont(font);
            painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#171717"))));
            // The row icons identify the source. Keep the header width for the device name.
            painter->drawText(title, Qt::AlignVCenter | Qt::AlignLeft,
                              painter->fontMetrics().elidedText(index.data(Qt::UserRole + 4).toString(),
                                                                 Qt::ElideRight, title.width()));
        } else {
            const bool selected = option.state & QStyle::State_Selected;
            const bool hovered = option.state & QStyle::State_MouseOver;
            const auto icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
            const bool originIcon = index.data(kSessionOriginRole).toBool();
            const auto session = index.data(Qt::UserRole + 2).toJsonObject();
            const bool disabled = index.data(Qt::UserRole + 12).toBool();
            // 创作中心离线后仍有本地菜单操作，图标置灰不改变原来的命中范围和权限。
            const bool offline = disabled || !session["online"].toBool(true);
            const QRect row = option.rect.adjusted(UiZoom::s(depth == 3 ? 53 : 30), UiZoom::s(2),
                                                   -UiZoom::s(7), -UiZoom::s(2));
            painter->setPen(Qt::NoPen);
            if (selected || hovered) {
                // Use the standard row highlight. Only the outline weight marks the active source.
                painter->setBrush(UiPalette::resolveColor(QColor(selected ? "#ededed" : "#f5f5f5")));
                painter->drawRoundedRect(row, UiZoom::s(7), UiZoom::s(7));
            }
            painter->setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#dedede"))), UiZoom::s(1)));
            const int railX = option.rect.left() + UiZoom::s(depth == 3 ? 27 : 22);
            painter->drawLine(railX, option.rect.top(), railX, option.rect.bottom());
            QFont font = option.font;
            // 会话名称是主要内容，与聊天正文共用字体和字号基准，不能套次要说明角色。
            font.setFamilies(UiZoom::fontFamilies());
            font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
            font.setBold(selected);
            painter->setFont(font);
            painter->setPen(offline ? UiPalette::resolveColor(QColor("#737373")) : QColor("#171717"));
            const bool hasMenu = !disabled &&
                                 (!index.data(Qt::UserRole + 10).toString().isEmpty() ||
                                 !index.data(Qt::UserRole).toString().isEmpty() ||
                                 index.data(Qt::UserRole + 1).toBool());
            QRect title = row.adjusted(UiZoom::s(11), 0, -UiZoom::s(hasMenu ? 39 : 9), 0);
            // 来源图标自带留白，向外扩展绘制区域，中心和标题起点仍与本机状态图标对齐。
            if (!icon.isNull()) {
                const int size = UiZoom::s(16);
                const int pad = originIcon ? UiZoom::s(2) : 0;
                const QRect slot(title.left(), title.center().y() - size / 2, size, size);
                const auto mode = offline ? QIcon::Disabled : QIcon::Normal;
                const auto state = originIcon && selected ? QIcon::On : QIcon::Off;
                icon.paint(painter, slot.adjusted(-pad, -pad, pad, pad), Qt::AlignCenter, mode, state);
                title.setLeft(title.left() + size + UiZoom::s(8));
            }
            // Keep the actual title unchanged for rename and selection.
            const int unread = session["unread_count"].toInt();
            if (unread > 0) {
                painter->save();
                const auto label = unread > 99 ? QStringLiteral("99+") : QString::number(unread);
                auto badgeFont = font;
                badgeFont.setPixelSize(UiZoom::s(11));
                badgeFont.setBold(true);
                painter->setFont(badgeFont);
                const int height = UiZoom::s(18);
                const int width = qMax(height, painter->fontMetrics().horizontalAdvance(label) + UiZoom::s(10));
                const QRect badge(title.right() - width, title.center().y() - height/2, width, height);
                painter->setPen(Qt::NoPen);
                painter->setBrush(QColor(QStringLiteral("#d83238")));
                painter->drawRoundedRect(badge, height/2, height/2);
                painter->setPen(Qt::white);
                painter->drawText(badge, Qt::AlignCenter, label);
                painter->restore();
                title.setRight(badge.left() - UiZoom::s(6));
            }
            painter->drawText(title, Qt::AlignVCenter | Qt::AlignLeft,
                              painter->fontMetrics().elidedText(index.data().toString(),
                                                                 Qt::ElideRight, title.width()));
            if (hasMenu) {
                const QRect menu = sessionMenuRect(option.rect);
                painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))));
                font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Heading3));
                font.setBold(true);
                painter->setFont(font);
                painter->drawText(menu, Qt::AlignCenter, QStringLiteral("⋯"));
            }
        }
        painter->restore();
    }
};

QString fromUtf8(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

QString remoteKey(const QJsonObject& session) {
    return session.value(QStringLiteral("device_slot")).toString() + QLatin1Char(':') +
           session.value(QStringLiteral("device_id")).toString() + QLatin1Char(':') +
           session.value(QStringLiteral("id")).toString();
}

QString deviceGroupKey(const QJsonObject& session) {
    return QStringLiteral("device:") + session.value(QStringLiteral("device_slot")).toString() +
           QLatin1Char(':') + session.value(QStringLiteral("device_id")).toString();
}

QString slotLabel(const QString& slot) {
    if (slot == QStringLiteral("ios_phone")) return QStringLiteral("iPhone");
    if (slot == QStringLiteral("android_phone")) return QStringLiteral("Android 手机");
    if (slot == QStringLiteral("mac")) return QStringLiteral("Mac");
    if (slot == QStringLiteral("windows")) return QStringLiteral("Windows 电脑");
    if (slot == QStringLiteral("tablet")) return QStringLiteral("平板");
    return QStringLiteral("其他设备");
}

QString deviceLabel(const QJsonObject& session) {
    const QString slot = session.value(QStringLiteral("device_slot")).toString();
    const QString type = slotLabel(slot);
    const QString name = session.value(QStringLiteral("device_name")).toString().trimmed();
    if (name.isEmpty()) return type;
    return name.contains(type, Qt::CaseInsensitive) ? name : type + QStringLiteral(" · ") + name;
}

// 目录可能因为打开、已读或在线状态改变而重排。只记本侧栏的展示顺序，
// 每次使用最新记录。新增和翻页项保留传入位置，消失的 ID 随快照移除。
template <class Rows, class Key>
void keepSidebarOrder(Rows& rows, QStringList& previous, Key key) {
    QStringList ids;
    ids.reserve(rows.size());
    for (const auto& row : rows) ids.append(key(row));
    if (ids == previous) return;
    if (!previous.isEmpty() && !ids.isEmpty()) {
        QHash<QString, qsizetype> positions;
        for (qsizetype i = 0; i < ids.size(); ++i) positions.insert(ids[i], i);
        // 只交换已存在的行。按 ID 查找而非按标题，新旧同名会话不会串行。
        qsizetype next = 0;
        const QSet<QString> known(previous.cbegin(), previous.cend());
        for (const auto& id : std::as_const(previous)) {
            const auto source = positions.value(id, -1);
            if (source < 0) continue;
            while (next < ids.size() && !known.contains(ids[next])) ++next;
            if (next >= ids.size()) break;
            if (source != next) {
                std::swap(rows[next], rows[source]);
                ids.swapItemsAt(next, source);
                positions[ids[source]] = source;
            }
            ++next;
        }
    }
    previous = std::move(ids);
}

struct DeviceGroup {
    QString key;
    QString label;
    bool online = false;
    QJsonObject device;
    QList<QJsonObject> sessions;
};

}  // namespace

struct AgentSessionList::Runtime {
    AgentController* controller = nullptr;
    QListWidget* list = nullptr;
    QWidget* toolbar = nullptr;
    struct Group {
        QString key, name;
        QIcon icon;
        QPushButton* create;
        int row = -1;
    };
    QList<Group> groups;
    QPushButton* localCreate = nullptr;
    QString current;
    QString currentRemote;
    QString currentCodex;
    std::vector<MaiConversationSessionInfo> codexSessions;
    QHash<QString, Indicator> indicators;
    bool moreCodexSessions = false;
    bool connector = false;
    QJsonArray remoteSessions;
    QJsonArray remoteDevices;
    QSet<QString> collapsedDevices;
    QStringList projectedLocalRoots;
    QStringList localOrder;
    QStringList codexOrder;
    QStringList deviceOrder;
    QHash<QString, QStringList> remoteOrder;
};

AgentSessionList::AgentSessionList(AgentController& controller, QWidget* parent)
    : AgentSessionList(parent) {
    runtime_->controller = &controller;
}

// The desktop device owns one catalog. The standalone MaiAgent panel can
// still supply its controller without constructing one for a Codex window.
AgentSessionList::AgentSessionList(QWidget* parent)
    : QWidget(parent), runtime_(std::make_unique<Runtime>()) {
    setObjectName(QStringLiteral("agentSessionList"));
    setMinimumWidth(UiZoom::s(210));
    UiZoom::setStyle(this,
        QStringLiteral("QWidget#agentSessionList{background:#fafafa;"
                       "border-right:1px solid %1;}").arg(kLine));

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    // Keep the device groups below the conversation header on both pages.
    // The connector's return action stays fixed while the list scrolls.
    auto* toolbar = runtime_->toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("agentSessionToolbar"));
    auto* divider = CreatorSurface::headerDivider(this, QStringLiteral("agentSessionHeaderDivider"));
    toolbar->setFixedHeight(CreatorSurface::headerHeight() - divider->height());
    column->addWidget(toolbar);
    column->addWidget(divider);

    // ---- 会话 ----
    runtime_->list = new QListWidget(this);
    runtime_->list->setObjectName(QStringLiteral("agentSessionEntries"));
    runtime_->list->setFrameShape(QFrame::NoFrame);
    runtime_->list->setSelectionMode(QAbstractItemView::SingleSelection);
    runtime_->list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    runtime_->list->setItemDelegate(new SessionItemDelegate(runtime_->list));
    runtime_->list->setMouseTracking(true);
    runtime_->list->viewport()->installEventFilter(this);
    runtime_->list->viewport()->setContextMenuPolicy(Qt::CustomContextMenu);
    // 主窗口的细滚动条规则仅覆盖联系人/IM 列表；创作中心在自己的列表作用域内复用
    // 同一配色与尺寸，避免设备展开后露出系统箭头和粗轨道。UiZoom 保留逻辑像素来源。
    UiZoom::setStyle(runtime_->list, QStringLiteral(
        "QListWidget{background:transparent;border:none;outline:none;}"
        "QListWidget::item{background:transparent;}"
        "QListWidget#agentSessionEntries QScrollBar:vertical{"
        "background:transparent;width:8px;margin:0;}"
        "QListWidget#agentSessionEntries QScrollBar::handle:vertical{"
        "background:#dedede;border-radius:4px;min-height:24px;}"
        "QListWidget#agentSessionEntries QScrollBar::handle:vertical:hover{background:#b3b3b3;}"
        "QListWidget#agentSessionEntries QScrollBar::add-line:vertical,"
        "QListWidget#agentSessionEntries QScrollBar::sub-line:vertical{"
        "height:0;border:0;background:transparent;}"
        "QListWidget#agentSessionEntries QScrollBar::add-page:vertical,"
        "QListWidget#agentSessionEntries QScrollBar::sub-page:vertical{background:transparent;}"));
    column->addWidget(runtime_->list, 1);

    // 本机与远端的新建入口都放在设备标题中。使用真实按钮保留键盘与辅助功能，
    // 但它跟随 viewport 内的标题位置，不再占据列表上方的独立一行。
    runtime_->localCreate = new QPushButton(QStringLiteral("+"), runtime_->list->viewport());
    runtime_->localCreate->setObjectName(QStringLiteral("agentLocalCreateSessionButton"));
    runtime_->localCreate->setAccessibleName(QStringLiteral("在此电脑新建对话"));
    runtime_->localCreate->setToolTip(QStringLiteral("新建对话"));
    runtime_->localCreate->setCursor(Qt::PointingHandCursor);
    UiZoom::setFont(runtime_->localCreate, UiZoom::TextRole::Title, runtime_->localCreate->font());
    UiZoom::setStyle(runtime_->localCreate, QStringLiteral(
        "QPushButton{background:transparent;border:none;padding:0;color:%1;border-radius:4px;}"
        "QPushButton:hover,QPushButton:focus{background:%2;}"
        "QPushButton:pressed{background:#dedede;}").arg(kAccent, kAccentWash));
    runtime_->localCreate->hide();
    connect(runtime_->localCreate, &QPushButton::clicked, this,
            [this] { emit newSessionRequested(); });
    connect(runtime_->list->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this] { updateLocalCreateButton(); });
    connect(runtime_->list->verticalScrollBar(), &QScrollBar::rangeChanged, this,
            [this] { updateLocalCreateButton(); });
    connect(runtime_->list->viewport(), &QWidget::customContextMenuRequested, this,
            &AgentSessionList::showSessionMenu);
    connect(runtime_->list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        const QString group = item->data(Qt::UserRole + 3).toString();
        if (!group.isEmpty()) {
            if (runtime_->collapsedDevices.contains(group)) runtime_->collapsedDevices.remove(group);
            else runtime_->collapsedDevices.insert(group);
            refresh();
            return;
        }
        if (item->data(Qt::UserRole + 11).toBool()) { emit moreCodexSessionsRequested(); return; }
        const QString codex = item->data(Qt::UserRole + 10).toString();
        if (!codex.isEmpty()) {
            if (runtime_->currentCodex == codex) return;
            // Commit selection only on sessionReady so a failed open can be retried.
            emit codexSelected(codex);
            return;
        }
        runtime_->currentCodex.clear();
        if (item->data(Qt::UserRole + 1).toBool()) {
            const QJsonObject session = item->data(Qt::UserRole + 2).toJsonObject();
            const QString key = remoteKey(session);
            if (key.isEmpty() || key == runtime_->currentRemote) return;
            runtime_->currentRemote = key;
            runtime_->current.clear();
            emit remoteSelected(session);
            return;
        }
        const QString sessionId = item->data(Qt::UserRole).toString();
        if (sessionId.isEmpty() || (sessionId == runtime_->current && runtime_->currentRemote.isEmpty())) return;
        runtime_->current = sessionId;
        runtime_->currentRemote.clear();
        emit selected(sessionId);
    });
}

AgentSessionList::~AgentSessionList() = default;

QWidget* AgentSessionList::connectorToolbar() const { return runtime_->toolbar; }

QPushButton* AgentSessionList::addConnectorGroup(const QString& key, const QString& name, const QIcon& icon) {
    auto* create = new QPushButton(QStringLiteral("+"), runtime_->list->viewport());
    create->setToolTip(tr("新建 %1 会话").arg(name));
    create->setAccessibleName(create->toolTip());
    create->setCursor(Qt::PointingHandCursor);
    UiZoom::setStyle(create, QStringLiteral(
        "QPushButton{background:transparent;color:#545963;font-size:21px;border:none;border-radius:6px;}"
        "QPushButton:hover, QPushButton:focus{background:#e8eaed;color:#147bef;}"
        "QPushButton:disabled{background:transparent;color:#bfc3ca;}"));
    create->hide();
    runtime_->groups.append(Runtime::Group{key, name, icon, create});
    return create;
}

void AgentSessionList::updateLocalCreateButton() {
    if (!runtime_->groups.isEmpty()) {
        runtime_->localCreate->hide();
        for (const auto& group : std::as_const(runtime_->groups)) {
            const auto* item = runtime_->list->item(group.row);
            if (!item || item->data(Qt::UserRole+3).toString() != group.key) {
                group.create->hide();
                continue;
            }
            const auto row = runtime_->list->visualItemRect(item);
            const int size = UiZoom::s(30);
            const QRect rect(row.right()-UiZoom::s(43), row.center().y()-size/2, size, size);
            group.create->setGeometry(rect);
            group.create->setVisible(runtime_->list->viewport()->rect().intersects(rect));
        }
        return;
    }
    if (!runtime_->localCreate) return;
    QListWidgetItem* header = runtime_->list->item(0);
    if (!header || header->data(Qt::UserRole + 3).toString() != QStringLiteral("local")) {
        runtime_->localCreate->hide();
        return;
    }
    // 与远端标题复用同一命中矩形；滚动出视口时隐藏，避免按钮浮在别的会话上。
    const QRect geometry = deviceCreateRect(runtime_->list->visualItemRect(header));
    runtime_->localCreate->setGeometry(geometry);
    runtime_->localCreate->setVisible(runtime_->list->viewport()->rect().intersects(geometry));
}

bool AgentSessionList::eventFilter(QObject* watched, QEvent* event) {
    if (watched == runtime_->list->viewport() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::Paint))
        updateLocalCreateButton();
    if (watched == runtime_->list->viewport() &&
        (event->type() == QEvent::MouseButtonPress ||
         event->type() == QEvent::MouseButtonRelease)) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) {
            QListWidgetItem* item = runtime_->list->itemAt(mouse->pos());
            if (item) {
                const bool session = !item->data(Qt::UserRole).toString().isEmpty() ||
                                     item->data(Qt::UserRole + 1).toBool() ||
                                     !item->data(Qt::UserRole + 10).toString().isEmpty();
                if (session && !item->data(Qt::UserRole + 12).toBool() &&
                    sessionMenuRect(runtime_->list->visualItemRect(item)).contains(mouse->pos())) {
                    if (event->type() == QEvent::MouseButtonRelease) showSessionMenu(mouse->pos());
                    return true;
                }
                if (item->data(Qt::UserRole + 7).toBool() &&
                    item->data(Qt::UserRole + 6).toBool() &&
                    deviceCreateRect(runtime_->list->visualItemRect(item)).contains(mouse->pos())) {
                    if (event->type() == QEvent::MouseButtonRelease)
                        emit remoteCreateRequested(item->data(Qt::UserRole + 9).toJsonObject());
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// Right-click and the row's ellipsis must expose the same actions.
void AgentSessionList::showSessionMenu(const QPoint& position) {
    const auto* item = runtime_->list->itemAt(position);
    if (!item || item->data(Qt::UserRole + 12).toBool()) return;
    const auto global = runtime_->list->viewport()->mapToGlobal(position);
    const auto thread = item->data(Qt::UserRole + 10).toString();
    const auto remote = item->data(Qt::UserRole + 2).toJsonObject();
    if (runtime_->connector) {
        // Capture identities before exec(): presence can rebuild the list.
        if (thread.isEmpty() && (!remote["id"].toString().startsWith("hcx_") || !remote["online"].toBool())) return;
        QPointer<AgentSessionList> guard(this);
        ActionPopup popup(this);
        MessageContextMenu::applyStyle(popup);
        auto* rename = popup.addAction(tr("重命名对话"));
        const auto sharing = runtime_->indicators.value(thread).sharing;
        auto* share = sharing ? popup.addAction(*sharing ? tr("停止共享此会话") : tr("允许我的其他设备访问此会话")) : nullptr;
        // A remote room is not a local CLI thread. Never offer deletion there.
        auto* remove = thread.isEmpty() ? nullptr : popup.addAction(thread.startsWith("agy:") ? tr("移除会话") : tr("删除对话"));
        const auto* chosen = popup.exec(global);
        if (!guard || !chosen) return;
        if (chosen == rename) emit connectorRenameRequested(thread, remote);
        else if (chosen == share && sharing) emit connectorSharingRequested(thread, !*sharing);
        else if (chosen == remove) emit connectorDeleteRequested(thread);
        return;
    }
    const auto session = item->data(Qt::UserRole).toString();
    if (!thread.isEmpty()) showCodexSessionMenu(thread, item->text(), global);
    else if (!session.isEmpty()) showLocalSessionMenu(session, global);
    else if (item->data(Qt::UserRole + 1).toBool()) showRemoteSessionMenu(remote, global);
    else if (item->data(Qt::UserRole + 7).toBool())
        showRemoteDeviceMenu(item->data(Qt::UserRole + 9).toJsonObject(), global);
}

void AgentSessionList::showRemoteSessionMenu(const QJsonObject& session, const QPoint& position) {
    if (!session.value(QStringLiteral("online")).toBool()) return;
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("agentRemoteSessionMenu"));
    menu->setProperty("maichatPopupSurface", true);
    menu->setProperty("maichatPopupRole", QStringLiteral("message"));
    menu->setWindowFlags(menu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    menu->setAttribute(Qt::WA_TranslucentBackground);
    UiZoom::setStyle(menu, QStringLiteral(
        "QMenu{background:#ffffff;border:1px solid #dedede;border-radius:16px;padding:4px;}"
        "QMenu::item{color:#171717;padding:8px 16px;border-radius:5px;}"
        "QMenu::item:selected{background:#f5f5f5;}"));
    const auto slot = session.value("device_slot").toString();
    if (slot == "mac" || slot == "windows") {
        auto* rename = menu->addAction(tr("重命名对话"));
        auto* change = menu->addAction(tr("更换工作目录"));
        for (auto* action : {rename, change}) {
            action->setEnabled(!session.value("busy").toBool());
            connect(action, &QAction::triggered, this, [this, session, workspace = action == change] {
                emit remoteEditRequested(session, workspace);
            });
        }
    }
    QAction* remove = menu->addAction(QStringLiteral("删除对话"));
    remove->setObjectName(QStringLiteral("agentRemoteDeleteSessionAction"));
    connect(remove, &QAction::triggered, this,
            [this, session] { emit remoteDeleteRequested(session); });
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(position);
}

void AgentSessionList::showRemoteDeviceMenu(const QJsonObject& device, const QPoint& position) {
    if (!device.value(QStringLiteral("online")).toBool()) return;
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("agentRemoteDeviceMenu"));
    menu->setProperty("maichatPopupSurface", true);
    menu->setProperty("maichatPopupRole", QStringLiteral("message"));
    menu->setWindowFlags(menu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    menu->setAttribute(Qt::WA_TranslucentBackground);
    UiZoom::setStyle(menu, QStringLiteral(
        "QMenu{background:#ffffff;border:1px solid #dedede;border-radius:16px;padding:4px;}"
        "QMenu::item{color:#171717;padding:8px 16px;border-radius:5px;}"
        "QMenu::item:selected{background:#f5f5f5;color:#171717;}"));
    QAction* create = menu->addAction(QStringLiteral("在此设备新建对话"));
    create->setObjectName(QStringLiteral("agentRemoteCreateSessionAction"));
    connect(create, &QAction::triggered, this,
            [this, device] { emit remoteCreateRequested(device); });
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(position);
}

void AgentSessionList::showCodexSessionMenu(const QString& thread, const QString& title, const QPoint& position) {
    // A catalog refresh can replace every list item during the popup's nested event loop.
    const QString captured = title;
    QPointer<AgentSessionList> guard(this);
    ActionPopup popup(this);
    MessageContextMenu::applyStyle(popup);
    auto* rename = popup.addAction(tr("重命名对话"));
    auto* remove = popup.addAction(tr("删除对话"));
    const auto* selected = popup.exec(position);
    if (!guard || !selected) return;
    if (selected == rename || selected == remove)
        emit codexSessionAction(thread, captured, selected == rename ? "rename" : "delete");
}

void AgentSessionList::showLocalSessionMenu(const QString& sessionId,
                                            const QPoint& position) {
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("agentSessionMenu"));
    menu->setProperty("maichatPopupSurface", true);
    menu->setProperty("maichatPopupRole", QStringLiteral("message"));
    menu->setWindowFlags(menu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    menu->setAttribute(Qt::WA_TranslucentBackground);
    UiZoom::setStyle(menu, QStringLiteral(
        "QMenu{background:#ffffff;border:1px solid #dedede;border-radius:16px;padding:4px;}"
        "QMenu::item{color:#c62828;padding:8px 16px;border-radius:5px;}"
        "QMenu::item:selected{background:#f5f5f5;}"));
    QAction* remove = menu->addAction(QStringLiteral("删除对话"));
    remove->setObjectName(QStringLiteral("agentDeleteSessionAction"));
    connect(remove, &QAction::triggered, this,
            [this, sessionId] { emit deleteSessionRequested(sessionId); });
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(position);
}

QStringList AgentSessionList::projectedLocalRootIds() const { return runtime_->projectedLocalRoots; }

void AgentSessionList::refresh() {
    const int scroll = runtime_->list->verticalScrollBar()->value();
    runtime_->list->clear();
    const auto addHeader = [this](const QString& key, const QString& label,
                                  int count, bool remote, bool online = false,
                                  const QJsonObject& device = {}) {
        const bool collapsed = runtime_->collapsedDevices.contains(key);
        auto* item = new QListWidgetItem(
            QStringLiteral("%1 · %2").arg(label).arg(count));
        item->setData(Qt::UserRole + 3, key);
        item->setData(Qt::UserRole + 4, label);
        item->setData(Qt::UserRole + 5, count);
        item->setData(Qt::UserRole + 6, online);
        item->setData(Qt::UserRole + 7, remote);
        item->setData(Qt::UserRole + 8, collapsed);
        item->setData(Qt::UserRole + 9, device);
        const QString presence = !remote ? tr("本机") : online ? tr("在线") :
            device["syncReconnecting"].toBool() ? tr("本机正在重连同步服务") : tr("离线");
        item->setData(Qt::AccessibleTextRole,
            QStringLiteral("%1，%2，%3 个对话").arg(label, presence).arg(count));
        item->setToolTip(!remote || online ? presence + QStringLiteral("；点 + 可在此设备新建对话") : presence);
        if (!remote && runtime_->connector) item->setToolTip(runtime_->localCreate->toolTip());
        item->setFlags(Qt::ItemIsEnabled);
        item->setSizeHint(QSize(0, UiZoom::s(42)));
        runtime_->list->addItem(item);
    };
    // 首次展示使用核心目录顺序；同一侧栏内的选择和刷新不将旧会话置顶。
    auto localSessions = runtime_->controller ? runtime_->controller->agent().listSessions()
                                              : std::vector<MaiSession>{};
    keepSidebarOrder(localSessions, runtime_->localOrder, [](const auto& session) {
        return fromUtf8(session.id);
    });
    const int localCount = int(localSessions.size() + runtime_->codexSessions.size());
    const auto previousRoots = runtime_->projectedLocalRoots;
    runtime_->projectedLocalRoots.clear();
    for (const auto& session : localSessions)
        if (session.isRoot()) runtime_->projectedLocalRoots.append(fromUtf8(session.id));
    if (previousRoots != runtime_->projectedLocalRoots) emit localRootIdsProjected(runtime_->projectedLocalRoots);
    const QString localGroup = QStringLiteral("local");
    for (auto& group : runtime_->groups) group.row = -1;
    if (!runtime_->groups.isEmpty()) {
        addHeader(localGroup, tr("本机"), localCount, false);
        auto* root = runtime_->list->item(0);
        root->setData(kConnectorDepth, 1);
        root->setToolTip(tr("展开或收起本机连接器"));
    } else {
#ifdef Q_OS_WIN
        addHeader(localGroup, QStringLiteral("Windows 电脑"), localCount, false);
#else
        addHeader(localGroup, QStringLiteral("Mac"), localCount, false);
#endif
    }
    if (!runtime_->collapsedDevices.contains(localGroup)) {
        for (const MaiSession& session : localSessions) {
            const QString sessionId = fromUtf8(session.id);
            const QString directory = fromUtf8(session.directory);
            // 未命名的会话核心会填一个占位标题，第一轮结束后换成用户那句话。
            const auto displayTitle = runtime_->controller->sessionDisplayTitle(session);
            const QString title = session.isUntitled() || displayTitle.isEmpty()
                ? QStringLiteral("新对话") : displayTitle;

            auto* item = new QListWidgetItem(title);
            item->setData(Qt::UserRole, sessionId);
            setSessionIcon(*item);
            // 工作目录留在 tooltip，避免几十条会话都变成两行。
            item->setToolTip(directory);
            item->setSizeHint(QSize(0, UiZoom::s(42)));
            runtime_->list->addItem(item);
            if (sessionId == runtime_->current && runtime_->currentRemote.isEmpty() && runtime_->currentCodex.isEmpty())
                runtime_->list->setCurrentItem(item);
        }
    }
    if (!runtime_->collapsedDevices.contains(localGroup)) {
        const auto appendSessions = [this](const QString& key) {
            for (const auto& session : runtime_->codexSessions) {
                const auto id = fromUtf8(session.id);
                const auto indicator = runtime_->indicators.value(id);
                if (!key.isEmpty() && indicator.group != key) continue;
                auto* item = new QListWidgetItem(session.title.empty() ? QStringLiteral("新对话") : fromUtf8(session.title));
                item->setData(Qt::UserRole + 10, id);
                if (!key.isEmpty()) item->setData(kConnectorDepth, 3);
                auto hint = fromUtf8(session.model);
                if (!indicator.icon.isNull()) {
                    item->setIcon(indicator.icon);
                    item->setData(Qt::AccessibleDescriptionRole, indicator.description);
                    hint = hint.isEmpty() ? indicator.description : indicator.description + "\n" + hint;
                } else {
                    setSessionIcon(*item);
                }
                item->setToolTip(hint);
                item->setSizeHint(QSize(0, UiZoom::s(42)));
                runtime_->list->addItem(item);
                if (id == runtime_->currentCodex) runtime_->list->setCurrentItem(item);
            }
        };
        if (runtime_->groups.isEmpty()) appendSessions({});
        for (auto& group : runtime_->groups) {
            group.row = runtime_->list->count();
            addHeader(group.key, group.name, 0, false);
            auto* item = runtime_->list->item(group.row);
            item->setIcon(group.icon);
            item->setData(kConnectorDepth, 2);
            item->setData(Qt::AccessibleTextRole, group.name);
            item->setText(group.name);
            item->setToolTip(group.name);
            if (!runtime_->collapsedDevices.contains(group.key)) appendSessions(group.key);
        }
        if (runtime_->moreCodexSessions) {
            auto* more = new QListWidgetItem(QStringLiteral("加载更多 Codex 对话"));
            more->setData(Qt::UserRole + 11, true);
            more->setSizeHint(QSize(0, UiZoom::s(42)));
            runtime_->list->addItem(more);
        }
    }
    QList<DeviceGroup> groups;
    QHash<QString, int> groupIndex;
    for (const QJsonValue& value : runtime_->remoteDevices) {
        const QJsonObject device = value.toObject();
        const QString key = deviceGroupKey(device);
        if (device.value(QStringLiteral("device_slot")).toString().isEmpty() ||
            device.value(QStringLiteral("device_id")).toString().isEmpty() ||
            groupIndex.contains(key)) continue;
        groupIndex.insert(key, groups.size());
        groups.append({key, deviceLabel(device), device.value(QStringLiteral("online")).toBool(),
                       device, {}});
    }
    for (const QJsonValue& value : runtime_->remoteSessions) {
        const QJsonObject session = value.toObject();
        const QString id = session.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;
        const QString key = deviceGroupKey(session);
        if (!groupIndex.contains(key)) {
            groupIndex.insert(key, groups.size());
            groups.append({key, deviceLabel(session), false, session, {}});
        }
        DeviceGroup& group = groups[groupIndex.value(key)];
        group.online |= session.value(QStringLiteral("online")).toBool();
        if (group.device.isEmpty()) group.device = session;
        group.sessions.append(session);
    }
    keepSidebarOrder(groups, runtime_->deviceOrder, [](const DeviceGroup& group) { return group.key; });
    // 不同设备可能拥有同名或同 ID 的会话。折叠不丢顺序，移除设备则释放其顺序。
    runtime_->remoteOrder.removeIf([&](const auto& entry) { return !groupIndex.contains(entry.key()); });
    for (auto& group : groups) {
        keepSidebarOrder(group.sessions, runtime_->remoteOrder[group.key], [](const QJsonObject& row) {
            return row.value(QStringLiteral("id")).toString();
        });
    }
    QHash<QString, int> labelTotals;
    for (const DeviceGroup& group : groups) ++labelTotals[group.label];
    QHash<QString, int> labelNumbers;
    for (const DeviceGroup& group : groups) {
        QString label = group.label;
        if (labelTotals.value(group.label) > 1)
            label += QStringLiteral("（设备 %1）").arg(++labelNumbers[group.label]);
        addHeader(group.key, label, group.sessions.size(), true, group.online, group.device);
        if (runtime_->collapsedDevices.contains(group.key)) continue;
        for (const QJsonObject& session : group.sessions) {
            QString title = session.value(QStringLiteral("title")).toString();
            if (title.isEmpty() || title == QStringLiteral("New session")) title = QStringLiteral("新对话");
            auto* item = new QListWidgetItem(title);
            item->setData(Qt::UserRole + 1, true);
            item->setData(Qt::UserRole + 2, session);
            // 只有离线连接器禁用菜单。创作中心保留离线会话操作。
            const bool offline = runtime_->connector && !session["online"].toBool();
            item->setData(Qt::UserRole + 12, offline);
            setSessionIcon(*item, session["device_slot"].toString());
            if (runtime_->connector) {
                item->setData(Qt::AccessibleDescriptionRole,
                              offline ? tr("远端 Codex 会话，设备离线") : tr("远端 Codex 会话，设备在线"));
            }
            item->setToolTip(QStringLiteral("<qt>%1<br>%2</qt>")
                                 .arg(title.toHtmlEscaped(), label.toHtmlEscaped()));
            item->setSizeHint(QSize(0, UiZoom::s(42)));
            runtime_->list->addItem(item);
            if (remoteKey(session) == runtime_->currentRemote) runtime_->list->setCurrentItem(item);
        }
    }

    if (runtime_->groups.isEmpty() && localSessions.empty() && runtime_->codexSessions.empty() && groups.isEmpty() && !runtime_->collapsedDevices.contains(localGroup)) {
        auto* empty = new QListWidgetItem(QStringLiteral("还没有对话"));
        empty->setFlags(Qt::NoItemFlags);
        empty->setForeground(QColor(kInkFaint));
        runtime_->list->addItem(empty);
    }
    // clear() 后 Qt 会延迟重算范围。先完成布局再恢复，避免滚动值被临时的 0 截断。
    runtime_->list->doItemsLayout();
    runtime_->list->verticalScrollBar()->setValue(scroll);
    updateLocalCreateButton();
}

void AgentSessionList::setConnectorReady(bool ready) {
    runtime_->connector = true;
    Q_UNUSED(ready);
    const auto label = tr("选择本机连接器");
    runtime_->localCreate->setToolTip(label);
    runtime_->localCreate->setAccessibleName(label);
}

void AgentSessionList::setRemoteDevices(const QJsonArray& devices) {
    if (runtime_->remoteDevices == devices) return;
    runtime_->remoteDevices = devices;
    refresh();
}

void AgentSessionList::setRemoteSessions(const QJsonArray& sessions) {
    if (runtime_->remoteSessions == sessions) return;
    runtime_->remoteSessions = sessions;
    refresh();
}

void AgentSessionList::setCodexSessions(const std::vector<MaiConversationSessionInfo>& sessions, bool hasMore,
                                       const QHash<QString, Indicator>& indicators) {
    runtime_->indicators = indicators;
    runtime_->codexSessions = sessions;
    keepSidebarOrder(runtime_->codexSessions, runtime_->codexOrder, [](const auto& row) {
        return fromUtf8(row.id);
    });
    runtime_->moreCodexSessions = hasMore;
    refresh();
}
void AgentSessionList::setCurrentCodex(const QString& thread) {
    runtime_->current.clear();
    runtime_->currentRemote.clear();
    runtime_->currentCodex = thread;
    // 两个入口的 sessionReady 只确认当前项，不能为一次点击重建目录。
    if (thread.isEmpty()) {
        runtime_->list->clearSelection();
        return;
    }
    const bool revealLocal = runtime_->collapsedDevices.remove(QStringLiteral("local"));
    if (runtime_->collapsedDevices.remove(runtime_->indicators.value(thread).group) || revealLocal) refresh();
    for (int row = 0; row < runtime_->list->count(); ++row) {
        auto* item = runtime_->list->item(row);
        if (item->data(Qt::UserRole + 10).toString() == thread) {
            runtime_->list->setCurrentItem(item);
            return;
        }
    }
    runtime_->list->clearSelection();
}
void AgentSessionList::setCurrent(const QString& sessionId) {
    runtime_->currentCodex.clear();
    runtime_->current = sessionId;
    runtime_->currentRemote.clear();
    if (!sessionId.isEmpty() && runtime_->collapsedDevices.remove(QStringLiteral("local"))) refresh();
    if (sessionId.isEmpty()) {
        runtime_->list->clearSelection();
        return;
    }
    for (int row = 0; row < runtime_->list->count(); ++row) {
        QListWidgetItem* item = runtime_->list->item(row);
        if (item->data(Qt::UserRole).toString() != sessionId) continue;
        runtime_->list->setCurrentItem(item);
        return;
    }
}

void AgentSessionList::revealRemoteGroup(const QJsonObject& device) {
    if (runtime_->collapsedDevices.remove(deviceGroupKey(device))) refresh();
}

void AgentSessionList::setCurrentRemote(const QJsonObject& session) {
    runtime_->currentCodex.clear();
    runtime_->current.clear();
    runtime_->currentRemote = remoteKey(session);
    revealRemoteGroup(session);
    for (int row = 0; row < runtime_->list->count(); ++row) {
        QListWidgetItem* item = runtime_->list->item(row);
        if (item->data(Qt::UserRole + 1).toBool() &&
            remoteKey(item->data(Qt::UserRole + 2).toJsonObject()) == runtime_->currentRemote) {
            runtime_->list->setCurrentItem(item);
            return;
        }
    }
}
