#include <QComboBox>
#include "connector/HostCodexPage.h"
#include "connector/AntigravityPanel.h"
#include "connector/HostCodexSource.h"
#include "connector/HostCodexTools.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/RemoteAgentPanel.h"
#include "agent/AgentSessionList.h"
#include "agent/AgentContextUsagePresentation.h"
#include <QTimer>
#include <QUuid>
#include "ui/ConversationSourceView.h"
#include "ui/AppTextInputDialog.h"
#include "ui/AppMessageDialog.h"
#include "ui/MessageContextMenu.h"
#include <QRadioButton>
#include <QRegularExpression>
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QDir>
#include <QGridLayout>
#include <QDesktopServices>
#include <QFileDialog>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QSvgRenderer>
#include <QStyle>
#include <QVBoxLayout>
#include <utility>

namespace {
// These are presentation-only. A session name or a remote title containing
// status text must never acquire an icon by matching a string prefix.
AgentSessionList::Indicator sessionIndicator(HostCodexSource::Status status) {
    using Status = HostCodexSource::Status;
    QString description;
    QColor color;
    switch (status) {
        case Status::Idle: return {};
        case Status::Completed: color = QColor("#168551"); description = QObject::tr("已完成"); break;
        case Status::Running: color = QColor("#1478db"); description = QObject::tr("执行中"); break;
        case Status::Question: color = QColor("#ac6500"); description = QObject::tr("等待回答"); break;
        case Status::Approval: color = QColor("#ac6500"); description = QObject::tr("等待审批"); break;
        case Status::Deleting: color = QColor("#737373"); description = QObject::tr("正在删除"); break;
        case Status::Stopped: color = QColor("#737373"); description = QObject::tr("已停止"); break;
        case Status::Failed: color = QColor("#cf3036"); description = QObject::tr("失败"); break;
        case Status::SendFailed: color = QColor("#cf3036"); description = QObject::tr("发送失败"); break;
    }
    static QHash<int, QIcon> icons;
    if (!icons.contains(int(status))) {
        QPixmap image(64, 64);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setWindow(0, 0, 24, 24);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QRectF(1, 1, 22, 22));
        painter.setBrush(Qt::white);
        painter.setPen(QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (status == Status::Completed) {
            painter.drawPolyline(QPolygonF{{6.5, 12}, {10.5, 16}, {17.5, 8.5}});
        } else if (status == Status::Running) {
            painter.setPen(Qt::NoPen);
            painter.drawPolygon(QPolygonF{{9, 6}, {18, 12}, {9, 18}});
        } else if (status == Status::Stopped) {
            painter.drawRoundedRect(QRectF(9, 9, 6, 6), 1, 1);
        } else if (status == Status::Approval) {
            painter.drawPolyline(QPolygonF{{12, 6}, {12, 12}, {16, 14}});
        } else if (status == Status::Question) {
            painter.setBrush(Qt::NoBrush);
            painter.drawArc(QRectF(8.5, 5.5, 7, 7), 160 * 16, -250 * 16);
            painter.drawLine(12, 13, 12, 14);
            painter.drawPoint(12, 18);
        } else if (status == Status::Deleting) {
            for (int x : {7, 12, 17}) painter.drawPoint(x, 12);
        } else {
            painter.drawLine(12, 6, 12, 13);
            painter.drawPoint(12, 17);
        }
        painter.end();
        icons.insert(int(status), QIcon(image));
    }
    return {icons.value(int(status)), description};
}

// Group marks identify providers. A badge on the home page or toolbar
// represents a live connection, independent of saved sessions and turn state.
enum class Mark { Codex, Google, Plug };
enum class Badge { None, Check, Online, Offline };

QPixmap connectorMark(Mark mark, int size, Badge badge = Badge::None) {
    QPixmap image(size * 3, size * 3);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.setWindow(0, 0, 84, 84);
    const bool dot = badge == Badge::Online || badge == Badge::Offline;
    const QRectF bounds = dot ? QRectF(0, 0, 72, 72) : QRectF(3, 3, 78, 78);
    if (mark == Mark::Google) {
        // Skip the transparent padding in the Google asset.
        painter.drawPixmap(bounds, QPixmap(":/maichat/icons/antigravity.png"), QRectF(38, 38, 200, 200));
    } else {
        QSvgRenderer renderer(mark == Mark::Plug ? QStringLiteral(":/maichat/icons/connector.svg")
                                                 : QStringLiteral(":/maichat/icons/openai-blossom.svg"));
        renderer.render(&painter, bounds);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(painter.window(), mark == Mark::Plug ? QColor("#0784ed") : UiPalette::resolveColor(Qt::black));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    }
    if (badge != Badge::None) {
        painter.setPen(QPen(UiPalette::resolveColor(Qt::white), dot ? 5 : 3));
        painter.setBrush(badge == Badge::Offline ? QColor("#a4aab2") : QColor("#00b976"));
        painter.drawEllipse(dot ? QRectF(51, 51, 30, 30) : QRectF(58, 58, 25, 25));
        if (!dot) {
            painter.setPen(QPen(Qt::white, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPolyline(QPolygonF{{65.5, 70.5}, {69, 74}, {76, 67}});
        }
    }
    painter.end();
    image.setDevicePixelRatio(3);
    return image;
}

struct ProviderCard {
    QWidget* frame;
    QLabel* logo;
    QPushButton* menu;
    QPushButton* action;
    QPushButton* dot;

    void showConnection(Mark provider, bool connected) const {
        if (!logo->pixmap().isNull() && logo->property("online").toBool() == connected) return;
        logo->setProperty("online", connected);
        // Give disconnect a quieter treatment than the primary connect action.
        action->setProperty("online", connected);
        action->style()->unpolish(action);
        action->style()->polish(action);
        logo->setPixmap(connectorMark(provider, UiZoom::s(84), connected ? Badge::Check : Badge::None));
        dot->setIcon(QIcon(connectorMark(provider, UiZoom::s(24), connected ? Badge::Online : Badge::Offline)));
        const auto state = connected ? QObject::tr("已连接") : QObject::tr("未连接");
        logo->setAccessibleDescription(state);
        logo->setToolTip(logo->accessibleName() + " · " + state);
        dot->setToolTip(logo->toolTip());
        dot->setAccessibleDescription(state);
    }
};

ProviderCard providerCard(QWidget* parent, const QString& name, const QString& prefix, bool hasOptions = false) {
    auto* frame = new QWidget(parent);
    frame->setObjectName("connectorCard");
    frame->setAttribute(Qt::WA_StyledBackground);
    frame->setMaximumWidth(UiZoom::s(252));
    auto* grid = new QGridLayout(frame);
    grid->setContentsMargins(0, 0, 0, 0);
    auto* column = new QVBoxLayout;
    grid->addLayout(column, 0, 0);
    column->setContentsMargins(UiZoom::s(22), UiZoom::s(34), UiZoom::s(22), UiZoom::s(23));
    column->setSpacing(UiZoom::s(22));
    auto* logo = new QLabel(frame);
    logo->setFixedSize(UiZoom::s(84), UiZoom::s(84));
    logo->setObjectName(prefix + "Mark");
    logo->setAccessibleName(name);
    column->addWidget(logo, 0, Qt::AlignCenter);
    auto* title = new QLabel(name, frame);
    title->setObjectName("connectorName");
    title->setAlignment(Qt::AlignCenter);
    title->setWordWrap(true);
    column->addWidget(title, 1);
    auto* action = new QPushButton(QObject::tr("连接"), frame);
    action->setObjectName(prefix + "Connect");
    action->setCursor(Qt::PointingHandCursor);
    column->addWidget(action);
    QPushButton* menu = nullptr;
    if (hasOptions) {
        menu = new QPushButton(QStringLiteral("•••"), frame);
        menu->setObjectName(prefix + "Options");
        menu->setAccessibleName(QObject::tr("管理 %1").arg(name));
        menu->setToolTip(menu->accessibleName());
        menu->setCursor(Qt::PointingHandCursor);
        menu->setProperty("connectorAction", true);
        menu->setFixedSize(UiZoom::s(34), UiZoom::s(28));
        // Overlay the menu so a connection change never moves the logo or button.
        auto* overlay = new QHBoxLayout;
        overlay->setContentsMargins(0, UiZoom::s(8), UiZoom::s(8), 0);
        overlay->addWidget(menu, 0, Qt::AlignRight);
        grid->addLayout(overlay, 0, 0, Qt::AlignTop | Qt::AlignRight);
    }
    return {frame, logo, menu, action, new QPushButton(frame)};
}

// Both the Creator and connector tabs send the same request. Validate the
// path in the destination's syntax; only that computer can check existence.
class RemoteCodexDialog final : public AppTextInputDialog {
public:
    RemoteCodexDialog(AgentSessionList* tree, DesktopSessionSyncCoordinator* sync, const QJsonObject& device)
        : AppTextInputDialog(options(device), tree), tree_(tree), sync_(sync), device_(device) {
        setObjectName("remoteCodexDialog");
        setAttribute(Qt::WA_DeleteOnClose);
        provider_ = new QComboBox(this);
        provider_->setObjectName("remoteConnectorProvider");
        provider_->addItem("Codex","host-codex");
        provider_->addItem("Google Antigravity","host-antigravity");
        panelLayout_->insertWidget(panelLayout_->indexOf(input_),provider_);
        auto* choices = new QHBoxLayout;
        auto* standard = new QRadioButton(tr("默认目录"), this);
        standard->setObjectName("remoteCodexDefault");
        custom_ = new QRadioButton(tr("指定目录"), this);
        custom_->setObjectName("remoteCodexCustom");
        choices->addWidget(standard);
        choices->addWidget(custom_);
        choices->addStretch();
        panelLayout_->insertLayout(panelLayout_->indexOf(input_), choices);
        error_ = new QLabel(this);
        error_->setObjectName("remoteCodexError");
        error_->setTextFormat(Qt::PlainText);
        error_->setWordWrap(true);
        UiZoom::setStyle(error_, "color:#b54708;font-size:@detail;");
        panelLayout_->insertWidget(panelLayout_->indexOf(input_) + 1, error_);
        standard->setChecked(true);
        connect(custom_, &QRadioButton::toggled, this, [this](bool checked) {
            updateControls();
            if (checked) input_->setFocus();
        });
        connect(input_, &QLineEdit::textChanged, this, [this] { updateControls(); });
        connect(sync, &QObject::destroyed, this, &QDialog::reject);
        updateControls();
    }

private:
    static Options options(const QJsonObject& device) {
        Options options;
        options.title = tr("新建连接器对话");
        const bool windows = device["device_slot"] == "windows";
        const auto name = device["device_name"].toString(windows ? "Windows" : "Mac");
        options.description = tr("在“%1”上创建。创建后无法更换工作目录。").arg(name);
        options.placeholder = windows ? QStringLiteral("D:\\Projects\\app") : QStringLiteral("/Users/me/Projects/app");
        options.confirmText = tr("新建");
        return options;
    }

    bool validPath() const {
        const auto path = text().trimmed();
        static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1f\\x7f-\\x9f]"));
        if (path.toUtf8().size() > 4096 || path.contains(controls)) return false;
        if (device_["device_slot"] == "windows") {
            static const QRegularExpression absolute(QStringLiteral("^(?:[A-Za-z]:/+[^/]|//[^/]+/[^/]+)"));
            return absolute.match(QString(path).replace('\\', '/')).hasMatch();
        }
        return path.startsWith('/') && QDir::cleanPath(path) != "/";
    }

    void updateControls(const QString& failure = {}) {
        const bool custom = custom_->isChecked();
        const bool valid = !custom || validPath();
        input_->setVisible(custom);
        confirm_->setEnabled(valid && !pending_);
        auto message = failure;
        if (message.isEmpty() && !valid && !text().trimmed().isEmpty())
            message = tr("请填写目标电脑上已有目录的绝对路径，不能使用根目录");
        error_->setText(message);
        error_->setVisible(!message.isEmpty());
        adjustSize();
    }

    void accept() override {
        if (!sync_ || pending_ || (custom_->isChecked() && !validPath())) return;
        QJsonObject payload{{"action", "session_create"}, {"backend", provider_->currentData().toString()}};
        if (custom_->isChecked()) payload.insert("workspace_path", text().trimmed());
        pending_ = true;
        setEnabled(false);
        confirm_->setText(tr("创建中…"));
        // Session Sync rechecks the captured slot, installation and login on
        // every submission. A replacement device must not receive a retry.
        sync_->sendRemoteLifecycle(device_, payload,
            [self = QPointer<RemoteCodexDialog>(this)](const QJsonObject& result, const QString& error) {
                if (!self || !self->sync_) return;
                self->pending_ = false;
                if (error.isEmpty() && result["ok"].toBool() && result["session_id"].toString().startsWith("hcx_")) {
                    self->tree_->revealRemoteGroup(self->device_);
                    self->QDialog::accept();
                    return;
                }
                self->setEnabled(true);
                self->confirm_->setText(tr("新建"));
                self->updateControls(error.isEmpty() ? tr("未确认连接器会话，请先查看所属电脑的会话列表") : error);
            });
    }

    AgentSessionList* tree_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QJsonObject device_;
    QComboBox* provider_ = nullptr;
    QRadioButton* custom_ = nullptr;
    QLabel* error_ = nullptr;
    bool pending_ = false;
};
} // namespace

HostCodexPage::~HostCodexPage() {
    setSessionSync(nullptr);
    delete tools_;
}

void HostCodexPage::setToolbarBackground(const QColor& color) {
    auto* bar = tree_->connectorToolbar();
    auto palette = bar->palette();
    palette.setColor(QPalette::Window, color);
    bar->setPalette(palette);
    bar->setAutoFillBackground(true);
}

void HostCodexPage::setToolService(std::shared_ptr<MaiSharedToolService> service, std::function<bool()> current,
                                   std::function<QString(const QString&)> groupName) {
    if (tools_ || !service) return;
    tools_ = new HostCodexTools(connection_, std::move(service), std::move(current), this);
    tools_->groupName = std::move(groupName);
    tools_->setSync(sync_);
    google_->setTools(tools_);
}

void HostCodexPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // Also catch changes made while another page was in front. refresh()
    // never starts a disconnected CLI or resumes a conversation.
    connection_->refresh();
}

void HostCodexPage::projectCatalog() {
    std::vector<MaiConversationSessionInfo> rows;
    rows.reserve(order_.size());
    QHash<QString, AgentSessionList::Indicator> indicators;
    for (const auto& id : std::as_const(order_)) {
        const auto source = connection_->source(id);
        auto indicator = sessionIndicator(source ? source->status() : ConnectorStatus::Idle);
        indicator.group = "host-codex";
        indicators.insert(id, indicator);
        rows.push_back({id.toStdString(), titles_.value(id).toStdString(), directories_.value(id).toStdString()});
    }
    if (google_) {
        const auto first = rows.size();
        google_->appendRows(rows);
        for (auto i = first; i < rows.size(); ++i) {
            const auto id = QString::fromStdString(rows[i].id);
            auto indicator = sessionIndicator(google_->status(id));
            indicator.group = "host-antigravity";
            if (google_->canShare(id)) indicator.sharing = google_->sharing(id);
            indicators.insert(id, indicator);
        }
    }
    tree_->setCodexSessions(rows, false, indicators);
}

void HostCodexPage::setRemoteDevices(const QJsonArray& devices) {
    // Desktops can receive a first session_create even with an empty catalog.
    QJsonArray hosts;
    for (const auto& value : devices) {
        const auto slot = value.toObject()["device_slot"].toString();
        if (slot == "mac" || slot == "windows") hosts.append(value);
    }
    hasRemoteDevices_ = !hosts.isEmpty();
    tree_->setRemoteDevices(hosts);
    refreshSidebar_();
}

// The list can rename a room that has never opened a RemoteAgentPanel.
void HostCodexPage::receiveCommandResult(const QJsonObject& session, const QJsonObject& payload) {
    if (tools_) tools_->receiveResult(session, payload);
    if (payload["type"] != "command_result") return;
    const auto id = payload["command_id"].toString();
    const auto target = pendingRenames_.value(id);
    if (target.isEmpty()) return;
    for (const auto key : {"id", "device_slot", "login_session_id", "invoke_epoch"})
        if (session[key] != target[key]) return;
    pendingRenames_.remove(id);
    const auto result = payload["result"].toObject();
    if (!result["ok"].toBool()) {
        notice_->setText(result["error"].toString(tr("所属电脑未确认改名")));
        notice_->show();
    }
}

void HostCodexPage::setRemoteSessions(const QJsonArray& rows) {
    updateRemoteRows_(rows);
}

// Both the device tree and the IM shortcut use this panel and its outbox.
void HostCodexPage::openRemoteSession(const QJsonObject& row) {
    if (!sync_ || !makeRemotePanel || !row["id"].toString().startsWith("hcx_")) return;
    if (!remote_) {
        remote_ = makeRemotePanel(pages_);
        pages_->addWidget(remote_);
    }
    tree_->setCurrentRemote(row);
    notice_->hide();
    pages_->setCurrentWidget(remote_);
    remote_->openSession(row);
}

void HostCodexPage::bindCreation() {
    if (!sync_) return;
    if (!connection_->ready() && !google_->connected()) return sync_->setConnectorCreateHandler({});
    const QPointer<HostCodexPage> owner(this);
    sync_->setConnectorCreateHandler([owner](const QString& backend, const QString& dir,
                                            bool remote, std::function<bool()> current, std::function<void(QString)> done) {
        if (!owner || !owner->sync_ || !current()) return done({});
        const auto sync = owner->sync_;
        // The owner authorizes this specific provider and workspace. A
        // delayed response cannot publish a grant under a replacement login.
        const bool google = backend == "host-antigravity";
        if (google ? (!owner->tools_ || !owner->google_->connected()) :
                     (backend != "host-codex" || !owner->connection_->ready())) return done({});
        if (remote) {
            const auto service = google ? QStringLiteral("Google Antigravity") : QStringLiteral("Codex");
            if (!AppMessageDialog::confirm(owner,tr("新建并共享会话"),
                    tr("允许同账号设备在以下目录创建并共享 %1 会话？\n%2").arg(service,dir),tr("允许"),false) ||
                !owner || !sync || owner->sync_ != sync || !current()) return done({});
        }
        if (google) {
            if (!owner->tools_ || !owner->google_->connected()) return done({});
            owner->tools_->create(backend,dir,{},[owner,sync,current,done = std::move(done)](QString id) {
                if (!owner || !sync || owner->sync_ != sync || id.isEmpty() ||
                    !owner->tools_ || !owner->tools_->authorized() || !current()) return done({});
                owner->google_->setSharing(id,true);
                const auto room = owner->google_->room(id);
                if (room.isEmpty()) owner->google_->setSharing(id,false);
                done(room);
            });
            return;
        }
        if (backend != "host-codex" || !owner->connection_->ready()) return done({});
        owner->connection_->createThread(dir, [owner, sync, done = std::move(done)](const QString& id) {
            // The creation signal registers the very same session before this
            // callback. A replaced account cannot publish the old request.
            done(owner && sync && owner->sync_ == sync ? owner->shares_.value(id) : QString());
        });
    }, [owner](QString id, QString name, QString arg, auto reply) {
        // This owner callback is bound only to authenticated, shared sessions.
        if (owner && owner->sync_ && id.startsWith("agy:") && name == "mode")
            return owner->google_->sharedMode(id, arg, std::move(reply));
        if (!owner || !owner->sync_ || !owner->shares_.contains(id))
            return reply({{"ok", false}, {"error", tr("会话已停止共享")}});
        owner->runCommand(id, name, arg, std::move(reply));
    }, [owner](const QString& id) {
        if (!owner || !owner->sync_ || !owner->shares_.contains(id)) return QString();
        const auto source = owner->connection_->source(id);
        return source ? source->workspace() : QString();
    }, connection_->defaultWorkspace());
}

void HostCodexPage::runCommand(const QString& id, const QString& name, const QString& arg,
                               std::function<void(QJsonObject)> reply) {
    auto source = connection_->source(id);
    if (!source) return reply({{"ok", false}, {"error", tr("会话已断开")}});
    // Both callers are owner-only. DesktopCodexSyncHost verifies the login
    // and room and excludes friend commands before entering bindCreation().
    if (name == "status" || name == "rename")
        return source->runCommand(name, arg, std::move(reply), HostCodexSource::Audience::Owner);
    source->runCommand(name, arg, [owner = QPointer<HostCodexPage>(this), id, reply = std::move(reply)](QJsonObject result) {
        if (!owner) return;
        if (!result["cleared"].toBool()) return reply(result);
        if (auto* view = owner->views_.value(id)) view->historyCleared(id);
        if (!owner->sync_ || !owner->shares_.contains(id)) return reply(result);
        owner->sync_->clearConnectorHistory(owner->shares_.value(id),
            [reply, result](const QJsonObject&, const QString& error) mutable {
                if (!error.isEmpty()) result["text"] = tr("本机会话已清空，其他设备的历史尚未确认清空");
                reply(result);
            });
    });
}

void HostCodexPage::revokeShares() {
    const auto active = std::exchange(shares_, {});
    if (sync_)
        for (const auto& id : active)
            sync_->unshareConversation(id);
}

void HostCodexPage::setSessionSync(DesktopSessionSyncCoordinator* sync) {
    if (sync_ == sync) return;
    if (sync_) sync_->setConnectorCreateHandler({});
    revokeShares();
    pendingRenames_.clear();
    sync_ = sync;
    google_->setSync(sync);
    if (tools_) tools_->setSync(sync);
    bindCreation();
    setRemoteDevices(sync_ ? sync_->remoteDevices() : QJsonArray{});
    setRemoteSessions(sync_ ? sync_->remoteSessions() : QJsonArray{});
}

HostCodexPage::HostCodexPage(const QString& account, QWidget* parent,
                             ConversationMessageView::HostBinder localHost) : QWidget(parent) {
    setObjectName("hostCodexPage");
    auto* connection = new HostCodexConnection(account, this);
    connection_ = connection;
    connection->formatUsage = formatCodexContextUsage;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* welcome = new QWidget(this);
    auto* center = new QVBoxLayout(welcome);
    const auto codexCard = providerCard(welcome, "Codex", "hostCodex");
    const auto googleCard = providerCard(welcome, "Google Antigravity", "antigravity", true);
    auto* centered = new QHBoxLayout;
    centered->setSpacing(UiZoom::s(22));
    centered->addStretch();
    centered->addWidget(codexCard.frame, 1);
    centered->addWidget(googleCard.frame, 1);
    centered->addStretch();
    center->addStretch();
    center->addLayout(centered);
    auto* status = new QLabel(welcome);
    status->setObjectName("hostCodexStatus");
    status->setAlignment(Qt::AlignCenter);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    center->addWidget(status);
    center->addStretch();
    auto* start = codexCard.action;
    const auto description = tr("连接内置 Codex。新会话可使用 MaiChat 工具，联系人、群名和工具结果可能发给模型，发送消息需逐次确认。");
    auto* googleButton = googleCard.action;
    const auto showStatus = [status](const QString& message) {
        status->setText(message);
        status->setVisible(!message.isEmpty());
    };
    const auto resetAction = [=] {
        showStatus({});
        start->setText(tr("连接"));
        start->setAccessibleName(tr("连接 Codex"));
    };
    resetAction();
    auto* split = new QSplitter(Qt::Horizontal, this);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(1);
    auto* sidebar = new QWidget(split);
    sidebar->setObjectName("hostCodexSidebar");
    auto* side = new QVBoxLayout(sidebar);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(0);
    tree_ = new AgentSessionList(sidebar);
    tree_->setConnectorReady(false);
    side->addWidget(tree_, 1);
    auto* retry = new QPushButton(tr("会话加载失败，点击重试"), sidebar);
    retry->setObjectName("hostCodexRetry");
    retry->hide();
    side->addWidget(retry);
    // The home button only changes the visible page. Both providers retain
    // their subscriptions, views and drafts until explicitly disconnected.
    auto* bar = tree_->connectorToolbar();
    auto* header = new QHBoxLayout(bar);
    // Empty space belongs to the toolbar. Only the four glyphs open management,
    // so hovering a gap cannot highlight the row or show a provider tooltip.
    header->setContentsMargins(UiZoom::s(12), 0, UiZoom::s(10), 0);
    header->setSpacing(UiZoom::s(4));
    auto* home = new QPushButton(bar);
    home->setObjectName("connectorHome");
    home->setIcon(QIcon(connectorMark(Mark::Plug, UiZoom::s(24))));
    home->setAccessibleName(tr("管理连接"));
    home->setToolTip(home->accessibleName());
    auto* arrow = new QPushButton(QStringLiteral("›"), bar);
    arrow->setObjectName("connectorHomeArrow");
    arrow->setAccessibleName(home->accessibleName());
    arrow->setToolTip(home->accessibleName());
    UiZoom::setStyle(arrow, "font-size:24px;color:#87919b;");
    codexCard.dot->setAccessibleName(tr("管理 Codex 连接"));
    googleCard.dot->setAccessibleName(tr("管理 Google Antigravity 连接"));
    for (auto* button : {home, codexCard.dot, googleCard.dot, arrow}) {
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(UiZoom::s(32), UiZoom::s(32));
        button->setIconSize(QSize(UiZoom::s(24), UiZoom::s(24)));
        button->setProperty("connectorAction", true);
        // Keep one keyboard stop for the shared command, without sticky mouse focus.
        button->setFocusPolicy(button == home ? Qt::TabFocus : Qt::NoFocus);
        header->addWidget(button);
        if (button == home) header->addStretch();
        else connect(button, &QPushButton::clicked, home, &QPushButton::click);
    }
    auto* codexPlus = tree_->addConnectorGroup("host-codex", "Codex", QIcon(connectorMark(Mark::Codex, UiZoom::s(24))));
    auto* googlePlus = tree_->addConnectorGroup("host-antigravity", "Google Antigravity", QIcon(connectorMark(Mark::Google, UiZoom::s(24))));
    codexPlus->setObjectName("connectorAddCodex");
    googlePlus->setObjectName("connectorAddGoogle");
    tree_->refresh();
    auto* detail = new QWidget(split);
    auto* body = new QVBoxLayout(detail);
    body->setContentsMargins(0, 0, 0, 0);
    auto* notice = notice_ = new QLabel(detail);
    notice->setTextFormat(Qt::PlainText);
    notice->setWordWrap(true);
    notice->setObjectName("hostCodexNotice");
    notice->hide();
    body->addWidget(notice);
    auto* pages = pages_ = new QStackedWidget(detail);
    body->addWidget(pages, 1);
    split->addWidget(sidebar);
    split->addWidget(detail);
    split->setStretchFactor(1, 1);
    split->setSizes({UiZoom::s(300), UiZoom::s(820)});
    layout->addWidget(split);
    pages->addWidget(welcome);
    pages->setCurrentWidget(welcome);
    auto* google = google_ = new AntigravityPanel(account, pages, localHost);
    connect(tree_, &AgentSessionList::connectorSharingRequested, google, &AntigravityPanel::setSharing);
    sidebar->hide();
    refreshSidebar_ = [=] {
        sidebar->setVisible(connection->ready() || google->connected() || google->hasRows() || hasRemoteDevices_ || hasRemoteRows_);
        const bool ready = connection->ready();
        const bool online = google->connected();
        codexCard.showConnection(Mark::Codex, ready);
        googleCard.showConnection(Mark::Google, online);
        if (ready) {
            start->setText(tr("断开连接"));
            start->setAccessibleName(tr("断开 Codex 连接"));
        }
        start->setAccessibleDescription(ready ? QString() : description);
        start->setToolTip(ready ? QString() : description);
        googleButton->setText(google->actionTitle());
        googleButton->setAccessibleDescription(online || google->working() ? QString()
            : tr("优先使用本机安装，未安装时可下载 Google 官方 CLI。"));
        googleButton->setAccessibleName(googleButton->text() + " · Google Antigravity");
        googleCard.menu->setVisible(!online && !google->working());
        // The sidebar never starts a login, download or disconnect. Its
        // buttons only create sessions on an already connected provider.
        codexPlus->setEnabled(ready);
        googlePlus->setEnabled(online && !google->working());
        codexPlus->setToolTip(ready ? codexPlus->accessibleName() : tr("请先连接 Codex"));
        googlePlus->setToolTip(online ? googlePlus->accessibleName() : tr("请先连接 Google Antigravity"));
        home->setAccessibleDescription(codexCard.logo->toolTip() + "，" + googleCard.logo->toolTip());
    };
    refreshSidebar_();
    const auto showNotice = [notice](const QString& message) {
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
    };
    google->notice = showNotice;
    google->catalogChanged = [this] { bindCreation(); projectCatalog(); refreshSidebar_(); };
    google->selected = [tree = tree_, notice](const QString& id) { tree->setCurrentCodex(id); notice->hide(); };
    google->back = [=] {
        tree_->setCurrent({});
        pages->setCurrentWidget(welcome);
    };
    connect(googleButton, &QPushButton::clicked, this, [=] {
        if (account.isEmpty()) return showStatus(tr("请先登录 MaiChat"));
        notice->hide();
        google->activate();
    });
    if (google->hasRows()) google->catalogChanged();
    const auto showLocal = [=] {
        if (!recent_.isEmpty()) return connection->selectThread(recent_.front());
        tree_->setCurrent({});
        notice->hide();
        pages->setCurrentWidget(welcome);
    };
    // Never put a remote ID in the local CLI catalog. Each row is tied to
    // a device login and a room, including when the local CLI is disconnected.
    updateRemoteRows_ = [=](const QJsonArray& rows) {
        const auto current = remote_ ? remote_->session() : QJsonObject{};
        bool found = false;
        QJsonArray catalog;
        for (const auto& value : rows) {
            auto row = value.toObject();
            if (!row["id"].toString().startsWith("hcx_")) continue;
            auto name = row["title"].toString();
            if (name.startsWith("Codex · ")) name.remove(0, 8);
            row["title"] = name.isEmpty() ? tr("新对话") : name;
            catalog.append(row);
            if (remote_ && current["id"] == row["id"] && current["device_slot"] == row["device_slot"] &&
                current["device_id"] == row["device_id"] && current["login_session_id"] == row["login_session_id"]) {
                found = true;
                remote_->updateSession(row);
            }
        }
        hasRemoteRows_ = !catalog.isEmpty();
        tree_->setRemoteSessions(catalog);
        if (!found && remote_ && !current.isEmpty()) {
            auto offline = current;
            offline["online"] = false;
            remote_->updateSession(offline);
            if (pages->currentWidget() == remote_) showLocal();
        }
        refreshSidebar_();
    };
    const auto updateDisconnect = [=] {
        if (connection->ready()) start->setEnabled(tree_->isEnabled() && !connection->hasActiveThreads());
    };
    connect(tree_, &AgentSessionList::connectorDeleteRequested, this, [=](const QString& id) {
        if (id.startsWith("agy:")) return google->forget(id);
        const auto source = connection->source(id);
        if (!source || !titles_.contains(id)) return;
        if (source->busy()) return showNotice(tr("请等待对话空闲后再删除"));
        QPointer<HostCodexPage> owner(this);
        const auto prompt = tr("删除“%1”及其聊天记录和草稿？此操作无法恢复，工作目录中的文件会保留。")
                                .arg(titles_.value(id));
        if (!AppMessageDialog::confirm(this, tr("删除对话"), prompt, tr("删除"), true)) return;
        // The confirmation dialog can process a sign-out, new turn or reconnect.
        if (!owner || connection->source(id) != source) return;
        connection->deleteThread(id);
    });
    connect(connection, &HostCodexConnection::threadDeleted, this, [=](const QString& id) {
        if (sync_ && shares_.contains(id)) sync_->unshareConversation(shares_.take(id));
        order_.removeAll(id);
        recent_.removeAll(id);
        titles_.remove(id);
        directories_.remove(id);
        auto* view = views_.take(id);
        const bool selected = view && pages->currentWidget() == view;
        if (view) {
            view->detachSource();
            pages->removeWidget(view);
            view->deleteLater();
        }
        projectCatalog();
        if (selected) showLocal();
        updateDisconnect();
    });
    connect(tree_, &AgentSessionList::connectorRenameRequested, this,
            [=](QString id, QJsonObject remote) {
        if (id.startsWith("agy:")) return google->rename(id);
        const auto source = connection->source(id);
        const auto coordinator = sync_;
        if (id.isEmpty() ? !coordinator : !source) return;
        AppTextInputDialog::Options options;
        options.title = tr("重命名对话");
        options.placeholder = tr("对话名称");
        options.initialText = id.isEmpty() ? remote["title"].toString() : titles_.value(id);
        QPointer<HostCodexPage> owner(this);
        bool accepted = false;
        const auto title = AppTextInputDialog::getText(this, options, &accepted).simplified();
        if (!owner || !accepted || title == options.initialText) return;
        if (title.isEmpty() || title.size() > 96) return showNotice(tr("请输入 1 至 96 个字符的对话名称"));
        if (!id.isEmpty()) {
            if (connection->source(id) != source) return showNotice(tr("会话已更换，请刷新后重试"));
            return runCommand(id, "rename", title, [owner, showNotice](const QJsonObject& result) {
                if (owner) showNotice(result["error"].toString());
            });
        }
        if (!coordinator || coordinator != sync_) return;
        const auto request = QUuid::createUuid().toString(QUuid::WithoutBraces);
        pendingRenames_.insert(request, remote);
        QTimer::singleShot(35000, this, [this, request, showNotice] {
            if (pendingRenames_.remove(request)) showNotice(tr("所属电脑未确认改名，请刷新会话后重试"));
        });
        coordinator->sendRemoteCommand(remote, {{"action", "connector_command"}, {"requestId", request},
                                               {"name", "rename"}, {"argument", title}},
            [owner, request, showNotice](const QJsonObject&, const QString& error) {
                if (owner && !error.isEmpty() && owner->pendingRenames_.remove(request)) showNotice(error);
            });
    });
    connect(tree_, &AgentSessionList::remoteSelected, this, &HostCodexPage::openRemoteSession);
    connect(tree_, &AgentSessionList::remoteCreateRequested, this, [this](const QJsonObject& device) {
        if (!sync_ || !device["online"].toBool() ||
            (device["device_slot"] != "mac" && device["device_slot"] != "windows")) return;
        auto* dialog = new RemoteCodexDialog(tree_, sync_, device);
        dialog->open();
    });

    connection->openLoginUrl = [](const QUrl& url) { return QDesktopServices::openUrl(url); };
    connect(connection, &HostCodexConnection::loginPending, this, [=] {
        start->setEnabled(true);
        showStatus(tr("请在浏览器中完成 Codex 登录，成功后会自动连接。"));
        start->setText(tr("取消登录"));
        start->setAccessibleName(tr("取消 Codex 登录"));
    });
    connect(start, &QPushButton::clicked, this, [=] {
        if (connection->ready()) {
            if (connection->hasActiveThreads()) return showNotice(tr("请先停止正在执行的任务。"));
            for (const auto* view : std::as_const(views_))
                if (view->hasDraftText()) return showNotice(tr("请先处理 Codex 会话中的草稿。"));
            return connection->disconnectHost();
        }
        if (connection->awaitingLogin()) return connection->disconnectHost();
        if (account.isEmpty()) return showStatus(tr("请先登录 MaiChat"));
        const auto path = HostCodexTransport::locate();
        if (path.isEmpty()) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
            showStatus(tr("缺少 Codex 连接器，请重新安装完整的 MaiChat"));
#else
            showStatus(tr("未找到 Codex，请安装后重试"));
#endif
            start->setText(tr("重试连接"));
            return;
        }
        showStatus({});
        start->setEnabled(false);
        start->setText(tr("正在连接…"));
        // Always launch the managed process in the current account's profile.
        connection->connectHost(path, false);
    });
    connect(googleCard.menu, &QPushButton::clicked, this, [=] {
        const QPointer<HostCodexPage> owner(this);
        ActionPopup popup(googleCard.menu);
        MessageContextMenu::applyStyle(popup);
        auto* action = popup.addAction(tr("选择已有安装…"));
        auto* terms = popup.addAction(tr("Google 服务条款"));
        const auto* choice = popup.exec(googleCard.menu->mapToGlobal(QPoint(0, googleCard.menu->height())));
        if (!owner || !choice) return;
        if (choice == terms) QDesktopServices::openUrl(QUrl("https://antigravity.google/terms/"));
        else if (choice == action) google->browse();
    });
    connect(connection, &HostCodexConnection::connectedChanged, this, [=](bool ready, const QString& reason) {
        revokeShares();
        start->setEnabled(true);
        resetAction();
        if (!ready) showStatus(reason);
        notice->hide();
        order_.clear();
        titles_.clear();
        directories_.clear();
        cursors_.clear();
        pendingRows_ = {};
        retry->hide();
        tree_->setConnectorReady(ready);
        projectCatalog();
        pages->setEnabled(true);
        if (pages->currentWidget() != remote_ && !google->owns(pages->currentWidget())) {
            tree_->setCurrent({});
            pages->setCurrentWidget(welcome);
        }
        for (auto* view : std::as_const(views_)) {
            view->detachSource();
            pages->removeWidget(view);
            view->deleteLater();
        }
        views_.clear();
        recent_.clear();
        refreshSidebar_();
        bindCreation();
        tree_->setEnabled(true);
        updateDisconnect();
    });
    connect(connection, &HostCodexConnection::notice, this, showNotice);
    connect(connection, &HostCodexConnection::titleChanged, this, [=](const QString& id, const QString& title) {
        if (titles_.contains(id)) {
            // An earlier page of an in-flight refresh may still carry the old name.
            for (qsizetype i = 0; i < pendingRows_.size(); ++i) {
                auto row = pendingRows_[i].toObject();
                if (row["id"] == id) {
                    row["name"] = title;
                    pendingRows_[i] = row;
                }
            }
            titles_[id] = title;
            projectCatalog();
            if (sync_ && shares_.contains(id))
                sync_->shareConversation(connection->session(id),title);
        }
    });
    // Only serialize native create/resume requests. Generating an answer,
    // steering and deciding approvals never block selection in another row.
    connect(connection, &HostCodexConnection::openingChanged, this, [=](bool opening) {
        tree_->setEnabled(!opening);
        // A failed resume must not leave the new title selected over
        // the old composer. Only a confirmed thread takes input.
        pages->setEnabled(!opening);
        if (!opening) tree_->refresh();
        updateDisconnect();
    });
    connect(connection, &HostCodexConnection::statusChanged, this, [=](const QString& id) {
        if (titles_.contains(id)) projectCatalog();
        if (views_.value(id) == pages->currentWidget()) {
            if (auto src = connection->source(id)) showNotice(src->noticeText());
        }
        updateDisconnect();
    });
    // Register display-only catalog records. Reading their paged history
    // does not resume a thread or lock it against another Codex client.
    const auto syncRows = [this, connection] {
        if (!sync_) return;
        for (const auto& id : std::as_const(order_)) {
            if (sync_->isShared(shares_.value(id))) continue;
            const auto session = connection->session(id);
            if (!session) continue;
            const auto room = sync_->shareConversation(session, titles_.value(id));
            if (!room.isEmpty()) shares_.insert(id, room);
        }
    };
    auto* retrySync = new QTimer(this);
    retrySync->setInterval(5000);
    connect(retrySync, &QTimer::timeout, this, syncRows);
    connect(connection, &HostCodexConnection::connectedChanged, this, [retrySync](bool ready, const QString&) {
        if (ready) retrySync->start();
        else retrySync->stop();
    });
    connect(retry, &QPushButton::clicked, this, [=] {
        retry->hide();
        connection->refresh();
    });
    const auto failed = [=] {
        pendingRows_ = {};
        cursors_.clear();
        retry->show();
    };
    connect(connection, &HostCodexConnection::catalogFailed, this, failed);
    const auto record = [=](const QJsonObject& row) {
        const auto id = row["id"].toString();
        connection->registerThread(row);
        if (!connection->source(id)) return; // Deleted while a paged catalog was in flight.
        auto title = row["name"].toString().simplified();
        if (title.isEmpty()) title = row["preview"].toString().simplified();
        if (!titles_.contains(id)) order_.append(id);
        titles_[id] = title.isEmpty() ? tr("新对话") : title.left(120);
        directories_[id] = row["cwd"].toString().toHtmlEscaped();
    };
    // Remote creation may complete between pages. Publish the new room
    // immediately without treating the single row as the end of a refresh.
    connect(connection, &HostCodexConnection::remoteThreadCreated, this, [=](const QJsonObject& row) {
        record(row);
        projectCatalog();
        syncRows();
    });
    connect(connection, &HostCodexConnection::catalogPage, this,
            [=](const QJsonArray& rows, const QString& cursor, bool append) {
                if (!append) {
                    pendingRows_ = {};
                    cursors_.clear();
                }
                // An external-only first page is valid. Keep the previous
                // catalog intact until the final page succeeds.
                for (const auto& value : rows) pendingRows_.append(value);
                if (!cursor.isEmpty()) {
                    if (cursors_.contains(cursor)) return failed();
                    cursors_.insert(cursor);
                    return connection->refresh(cursor);
                }
                retry->hide();
                cursors_.clear();
                QSet<QString> seen;
                for (const auto& value : std::as_const(pendingRows_)) {
                    const auto row = value.toObject();
                    record(row);
                    seen.insert(row["id"].toString());
                }
                pendingRows_ = {};
                for (const auto& id : titles_.keys()) {
                    const auto source = connection->source(id);
                    if (seen.contains(id) || views_.contains(id) || (source && (source->busy() || source->fresh())))
                        continue;
                    order_.removeAll(id);
                    titles_.remove(id);
                    directories_.remove(id);
                    if (sync_ && shares_.contains(id)) sync_->unshareConversation(shares_.take(id));
                    connection->releaseIdleThread(id);
                }
                projectCatalog();
                syncRows();
            });
    connect(home, &QPushButton::clicked, this, [=] {
        tree_->setCurrent({});
        notice->hide();
        pages->setCurrentWidget(welcome);
    });
    connect(googlePlus, &QPushButton::clicked, google, &AntigravityPanel::createSession);
    connect(codexPlus, &QPushButton::clicked, this, [=] {
        if (!connection->ready()) return;
        const QPointer<HostCodexConnection> owner(connection);
        const auto initial = connection->defaultWorkspace();
        const auto dir = QFileDialog::getExistingDirectory(this, tr("选择工作目录"),
                                                          initial.isEmpty() ? QDir::homePath() : initial);
        if (owner && owner->ready() && !dir.isEmpty()) owner->createThread(dir);
    });
    connect(tree_, &AgentSessionList::codexSelected, this, [=](const QString& id) {
        if (id.startsWith("agy:")) return google->select(id);
        connection->selectThread(id);
    });
    connect(connection, &HostCodexConnection::selected, this, [=](const QString& id, const QString& title) {
        const auto src = connection->source(id);
        if (!src) return;
        if (!titles_.contains(id)) {
            titles_[id] = title.isEmpty() ? tr("新对话") : title;
            order_.prepend(id);
            projectCatalog();
        }
        tree_->setCurrentCodex(id);
        auto* view = views_.value(id);
        if (!view) {
            view = new ConversationSourceView(pages);
            // A local thread can replay its first page during setSource().
            // Install the same preview actions as IM before any rows arrive.
            view->setConversationHostBinder(localHost);
            views_.insert(id, view);
            pages->addWidget(view);
            const auto session = connection->session(id);
            view->setSource(session->port(MaiConversationSession::Access::Local), session->identity());
            view->setTitle(QStringLiteral("Codex"));
            // This local connector can refer to readable paths just like Creator.
            // The shared session port hides the native source from the view.
            const std::weak_ptr<HostCodexSource> source = src;
            view->enableInlineImages([source] {
                const auto active = source.lock();
                return active ? active->workspace() : QString();
            }, [source](const std::string& key) {
                const auto active = source.lock();
                return active ? active->preparedImagePath(key) : QString();
            });
            view->enableConnectorCommands([this, id](QString name, QString argument, auto reply) {
                runCommand(id, name, argument, std::move(reply));
            });
            connect(view, &ConversationSourceView::attachRequested, view, [view] {
                QPointer<ConversationSourceView> owner(view);
                const auto files = QFileDialog::getOpenFileNames(view, tr("选择图片或引用本地文件"));
                if (owner) owner->appendFiles(files);
            });
        }
        pages->setCurrentWidget(view);
        showNotice(src->noticeText());
        recent_.removeAll(id);
        recent_.prepend(id);
        syncRows();
        // Drop only cold, persisted, idle views. Never evict an active
        // subscription, outstanding approval or an unsent draft.
        for (int i = recent_.size() - 1; i >= 5; --i) {
            const auto old = recent_.at(i);
            auto* inactive = views_.value(old);
            const auto src = connection->source(old);
            if (inactive->hasDraftText() || !src || src->busy()) continue;
            if (!shares_.contains(old) && !connection->releaseIdleThread(old)) continue;
            recent_.removeAt(i);
            views_.remove(old);
            pages->removeWidget(inactive);
            inactive->deleteLater();
        }
    });
    UiZoom::setStyle(welcome, QStringLiteral(R"(
        #connectorCard { background:#ffffff; border:1px solid #dce2e9; border-radius:18px; }
        #connectorName { color:#191d23; font-size:18px; font-weight:600; }
        #hostCodexStatus { color:#b54708; font-size:14px; }
        #antigravityConnect, #hostCodexConnect { border:none; border-radius:10px; min-height:41px; background:#0783f5; color:white; font-size:15px; font-weight:600; }
        #antigravityConnect:hover, #hostCodexConnect:hover { background:#1473d3; }
        #antigravityConnect:pressed, #hostCodexConnect:pressed { background:#115cb5; }
        #antigravityConnect[online="true"], #hostCodexConnect[online="true"] { background:#eff1f4; color:#353c46; }
        #antigravityConnect[online="true"]:hover, #hostCodexConnect[online="true"]:hover { background:#ffeceb; color:#bd3332; }
        #hostCodexConnect[online="true"]:disabled { background:#f5f5f5; color:#a0a0a0; }
        #hostCodexConnect:disabled { background:#729ecd; }
        QPushButton[connectorAction="true"] { color:#848b95; font-size:14px; }
    )"));
    UiPalette::setStyleSheet(this, QStringLiteral(R"(
        #hostCodexPage { background:#ffffff; }
        #hostCodexSidebar { background:#fafafa; }
        #hostCodexNotice { color:#b54708; padding:6px; }
        QPushButton[connectorAction="true"] { border:none; border-radius:7px; background:transparent; padding:0; }
        QPushButton[connectorAction="true"]:hover, QPushButton[connectorAction="true"]:focus { background:#eaeaea; }
        QPushButton[connectorAction="true"]:pressed { background:#dedede; }
    )"));
}
