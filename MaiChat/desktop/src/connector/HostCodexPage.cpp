#include "connector/HostCodexPage.h"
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
#include <QRadioButton>
#include <QRegularExpression>
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QCheckBox>
#include <QDir>
#include <QDesktopServices>
#include <QFileDialog>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QSvgRenderer>
#include <QVBoxLayout>
#include <utility>

namespace {
// Use the desktop toolbar grid for crisp, neutral icons with a larger hit
// target. Keep disconnect away from the frequently used catalog actions.
QPushButton* disconnectButton(QWidget* parent) {
    const auto label = QObject::tr("断开本机 Codex 连接");
    QPixmap pixels(96, 96);
    pixels.fill(Qt::transparent);
    QPainter painter(&pixels);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setWindow(0, 0, 24, 24);
    painter.setPen(QPen(UiPalette::secondary(), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawArc(QRectF(4, 5, 16, 16), 130 * 16, 280 * 16);
    painter.drawLine(12, 3, 12, 12);
    painter.end();
    auto* button = new QPushButton(parent);
    button->setObjectName("hostCodexDisconnect");
    button->setProperty("connectorAction", true);
    button->setIcon(QIcon(pixels));
    button->setIconSize(QSize(UiZoom::s(21), UiZoom::s(21)));
    button->setFixedSize(UiZoom::s(32), UiZoom::s(32));
    button->setToolTip(label);
    button->setAccessibleName(label);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

// Both the Creator and connector tabs send the same request. Validate the
// path in the destination's syntax; only that computer can check existence.
class RemoteCodexDialog final : public AppTextInputDialog {
public:
    RemoteCodexDialog(AgentSessionList* tree, DesktopSessionSyncCoordinator* sync, const QJsonObject& device)
        : AppTextInputDialog(options(device), tree), tree_(tree), sync_(sync), device_(device) {
        setObjectName("remoteCodexDialog");
        setAttribute(Qt::WA_DeleteOnClose);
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
        options.title = tr("新建 Codex 对话");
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
        QJsonObject payload{{"action", "session_create"}, {"backend", "host-codex"}};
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
                self->updateControls(error.isEmpty() ? tr("未确认 Codex 会话，请先查看所属电脑的会话列表") : error);
            });
    }

    AgentSessionList* tree_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QJsonObject device_;
    QRadioButton* custom_ = nullptr;
    QLabel* error_ = nullptr;
    bool pending_ = false;
};
} // namespace

HostCodexPage::~HostCodexPage() {
    setSessionSync(nullptr);
    delete tools_;
}

void HostCodexPage::setToolService(std::shared_ptr<MaiSharedToolService> service, std::function<bool()> current,
                                   std::function<QString(const QString&)> groupName) {
    if (tools_ || !service) return;
    tools_ = new HostCodexTools(connection_, std::move(service), std::move(current), this);
    tools_->groupName = std::move(groupName);
    tools_->setSync(sync_);
    enableTools_->setChecked(tools_->enabled());
    connect(enableTools_, &QCheckBox::toggled, tools_, &HostCodexTools::setEnabled);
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
    for (const auto& id : std::as_const(order_)) {
        const auto source = connection_->source(id);
        const auto status = source ? source->statusText() : QString();
        auto title = titles_.value(id);
        if (!status.isEmpty()) title.prepend(status + " · ");
        rows.push_back({id.toStdString(), title.toStdString(), directories_.value(id).toStdString()});
    }
    tree_->setCodexSessions(rows);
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
    if (!connection_->ready()) return sync_->setConnectorCreateHandler({});
    const QPointer<HostCodexPage> owner(this);
    sync_->setConnectorCreateHandler([owner](const QString& dir, std::function<void(QString)> done) {
        if (!owner || !owner->sync_) return done({});
        const auto sync = owner->sync_;
        owner->connection_->createThread(dir, [owner, sync, done = std::move(done)](const QString& id) {
            // The creation signal registers the very same session before this
            // callback. A replaced account cannot publish the old request.
            done(owner && sync && owner->sync_ == sync ? owner->shares_.value(id) : QString());
        });
    }, [owner](QString id, QString name, QString arg, auto reply) {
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
    if (tools_) tools_->setSync(sync);
    bindCreation();
    setRemoteDevices(sync_ ? sync_->remoteDevices() : QJsonArray{});
    setRemoteSessions(sync_ ? sync_->remoteSessions() : QJsonArray{});
}

HostCodexPage::HostCodexPage(const QString& account, QWidget* parent) : QWidget(parent) {
    setObjectName("hostCodexPage");
    auto* connection = new HostCodexConnection(account, this);
    connection_ = connection;
    connection->formatUsage = formatCodexContextUsage;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* welcome = new QWidget(this);
    auto* center = new QVBoxLayout(welcome);
    auto* card = new QWidget(welcome);
    card->setMaximumWidth(UiZoom::s(332));
    auto* form = new QVBoxLayout(card);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(UiZoom::s(12));
    // Use the standalone OpenAI mark without an app tile or wordmark.
    auto* mark = new QLabel(card);
    mark->setObjectName("hostCodexMark");
    mark->setAccessibleName(tr("Codex"));
    // Keep the mark near one quarter of the button width. Render at 3x for high-DPI displays.
    const int markSize = UiZoom::s(84);
    QPixmap logo(markSize * 3, markSize * 3);
    logo.fill(Qt::transparent);
    QSvgRenderer renderer(QStringLiteral(":/maichat/icons/openai-blossom.svg"));
    QPainter painter(&logo);
    renderer.render(&painter);
    painter.end();
    logo.setDevicePixelRatio(3);
    mark->setFixedSize(markSize, markSize);
    mark->setPixmap(logo);
    form->addWidget(mark, 0, Qt::AlignHCenter);
    form->addSpacing(UiZoom::s(12));

    // Resolve on each connection attempt. Both modes use the platform
    // package and the CLI's own default socket, never a user path.
    auto* attach = new QCheckBox(tr("连接已运行的后台"), card);
    attach->setObjectName("hostCodexMode");
    attach->hide();
    form->addWidget(attach, 0, Qt::AlignHCenter);
    // Consent applies to this account's managed CLI only.
    enableTools_ = new QCheckBox(tr("允许新会话使用 MaiChat 工具"), card);
    enableTools_->setObjectName("hostCodexEnableTools");
    auto* privacy = new QLabel(tr("联系人、群名和工具结果可能发给当前模型。仅本人可操作这些会话，发送消息需逐次确认。"),card);
    privacy->setWordWrap(true);
    UiZoom::setStyle(privacy, QStringLiteral("color:#737373;font-size: @detail;"));
    enableTools_->hide();
    privacy->hide();
    form->addWidget(enableTools_, 0, Qt::AlignHCenter);
    form->addWidget(privacy);
    auto* status = new QLabel(card);
    status->setObjectName("hostCodexStatus");
    status->setAlignment(Qt::AlignCenter);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->hide();
    form->addWidget(status);
    auto* start = new QPushButton(card);
    start->setObjectName("hostCodexConnect");
    start->setAccessibleDescription(tr("连接本机 Codex。启用 MaiChat 工具的新会话只允许本人操作。"));
    start->setCursor(Qt::PointingHandCursor);
    form->addWidget(start);
    // Keep the alternate connection mode available outside the primary action.
    auto* advanced = new QPushButton(welcome);
    advanced->setObjectName("hostCodexAdvanced");
    advanced->setProperty("connectorAction", true);
    advanced->setIcon(QIcon(QStringLiteral(":/maichat/icons/settings.svg")));
    advanced->setIconSize(QSize(UiZoom::s(19), UiZoom::s(19)));
    advanced->setFixedSize(UiZoom::s(32), UiZoom::s(32));
    advanced->setCheckable(true);
    advanced->setToolTip(tr("高级设置"));
    advanced->setAccessibleName(advanced->toolTip());
    advanced->setCursor(Qt::PointingHandCursor);
    connect(advanced, &QPushButton::toggled, attach, &QCheckBox::setVisible);
    const auto showTools = [=] {
        const bool available = tools_ && advanced->isChecked() && !attach->isChecked();
        enableTools_->setVisible(available);
        privacy->setVisible(available);
    };
    connect(advanced, &QPushButton::toggled, this, showTools);
    connect(attach, &QCheckBox::toggled, this, showTools);
    const auto showStatus = [status](const QString& message) {
        status->setText(message);
        status->setVisible(!message.isEmpty());
    };
    const auto resetAction = [=] {
        showStatus({});
        start->setText(attach->isChecked() ? tr("连接后台") : tr("连接"));
    };
    resetAction();
    connect(attach, &QCheckBox::toggled, this, resetAction);
    auto* centered = new QHBoxLayout;
    centered->addStretch(1);
    centered->addWidget(card, 6);
    centered->addStretch(1);
    // Equal top and bottom space keeps the mark and button vertically centered.
    center->setSpacing(0);
    center->addWidget(advanced, 0, Qt::AlignRight);
    center->addStretch();
    center->addLayout(centered);
    center->addStretch();
    center->addSpacing(advanced->height());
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
    auto* end = disconnectButton(sidebar);
    side->addWidget(end, 0, Qt::AlignRight);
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
    auto* empty = new QLabel(tr("选择 MaiChat 创建的会话，或新建对话"), pages);
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setObjectName("connectorHint");
    pages->addWidget(empty);
    split->addWidget(sidebar);
    split->addWidget(detail);
    split->setStretchFactor(1, 1);
    split->setSizes({UiZoom::s(300), UiZoom::s(820)});
    layout->addWidget(split);
    pages->addWidget(welcome);
    pages->setCurrentWidget(welcome);
    sidebar->hide();
    refreshSidebar_ = [=] {
        sidebar->setVisible(connection->ready() || hasRemoteDevices_ || hasRemoteRows_);
        end->setVisible(connection->ready());
    };
    const auto showNotice = [notice](const QString& message) {
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
    };
    const auto showLocal = [=] {
        if (!recent_.isEmpty()) return connection->selectThread(recent_.front());
        tree_->setCurrent({});
        notice->hide();
        pages->setCurrentWidget(connection->ready() ? static_cast<QWidget*>(empty) : welcome);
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
    connect(tree_, &AgentSessionList::connectorRenameRequested, this,
            [=](QString id, QJsonObject remote) {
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
        card->setEnabled(true);
        advanced->setEnabled(false);
        attach->setEnabled(false);
        enableTools_->setEnabled(false);
        showStatus(tr("请在浏览器中完成 Codex 登录，成功后会自动连接。"));
        start->setText(tr("取消登录"));
    });
    connect(start, &QPushButton::clicked, this, [=] {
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
        card->setEnabled(false);
        advanced->setEnabled(false);
        start->setText(tr("正在连接…"));
        connection->connectHost(path, attach->isChecked());
    });
    connect(end, &QPushButton::clicked, this, [=] {
        connection->disconnectHost();
        resetAction();
    });
    connect(connection, &HostCodexConnection::connectedChanged, this, [=](bool ready, const QString& reason) {
        revokeShares();
        card->setEnabled(true);
        advanced->setEnabled(true);
        attach->setEnabled(true);
        enableTools_->setEnabled(true);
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
        tree_->setCodexSessions({});
        pages->setEnabled(true);
        if (pages->currentWidget() != remote_) {
            tree_->setCurrent({});
            pages->setCurrentWidget(ready ? static_cast<QWidget*>(empty) : welcome);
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
        end->setEnabled(true);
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
    const auto updateDisconnect = [=] {
        end->setEnabled(tree_->isEnabled() && (attach->isChecked() || !connection->hasActiveThreads()));
    };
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
    connect(tree_, &AgentSessionList::newSessionRequested, this, [=] {
        if (!connection->ready()) return showLocal();
        const auto initial = connection->defaultWorkspace();
        auto dir = QFileDialog::getExistingDirectory(this, tr("选择工作目录"),
                                                     initial.isEmpty() ? QDir::homePath() : initial);
        if (!dir.isEmpty()) connection->createThread(dir);
    });
    connect(tree_, &AgentSessionList::codexSelected, connection, &HostCodexConnection::selectThread);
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
            views_.insert(id, view);
            pages->addWidget(view);
            const auto session = connection->session(id);
            view->setSource(session->port(MaiConversationSession::Access::Local), session->identity());
            view->setTitle(QStringLiteral("Codex"));
            // This local connector can refer to readable paths just like Creator.
            view->enableInlineImages([source = std::weak_ptr<HostCodexSource>(src)] {
                const auto active = source.lock();
                return active ? active->workspace() : QString();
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
    UiZoom::setStyle(card, QStringLiteral(R"(
        #hostCodexStatus { color:#b54708; font-size:14px; }
        #hostCodexMode { font-size:14px; spacing:7px; }
        #hostCodexConnect { border:none; border-radius:11px; padding:12px; background:#1677df; color:white; font-size:16px; font-weight:600; }
        #hostCodexConnect:hover { background:#1467c7; }
        #hostCodexConnect:pressed { background:#115cb5; }
        #hostCodexConnect:disabled { background:#729ecd; }
    )"));
    UiPalette::setStyleSheet(this, QStringLiteral(R"(
        #hostCodexPage { background:#ffffff; }
        #hostCodexSidebar { background:#fafafa; }
        #connectorHint { color:#707070; font-size:14px; }
        #hostCodexNotice { color:#b54708; padding:6px; }
        #hostCodexAdvanced:checked { background:#eaeaea; }
        QPushButton[connectorAction="true"] { border:none; border-radius:7px; background:transparent; padding:0; }
        QPushButton[connectorAction="true"]:hover, QPushButton[connectorAction="true"]:focus { background:#eaeaea; }
        QPushButton[connectorAction="true"]:pressed { background:#dedede; }
    )"));
}
