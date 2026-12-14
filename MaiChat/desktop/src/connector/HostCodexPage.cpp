#include "connector/HostCodexPage.h"
#include "connector/HostCodexSource.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "ui/ConversationSourceView.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <utility>

HostCodexPage::~HostCodexPage() { revokeShares(); }

void HostCodexPage::revokeShares() {
    const auto active = std::exchange(shares_, {});
    if (sync_)
        for (const auto& id : active)
            sync_->unshareConversation(id);
}

void HostCodexPage::setSessionSync(DesktopSessionSyncCoordinator* sync) {
    if (sync_ == sync) return;
    revokeShares();
    sync_ = sync;
}

HostCodexPage::HostCodexPage(const QString& account, QWidget* parent) : QWidget(parent) {
    setObjectName("hostCodexPage");
    auto* connection = new HostCodexConnection(account, this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* stack = new QStackedWidget(this);
    layout->addWidget(stack);
    auto* welcome = new QWidget(stack);
    auto* center = new QVBoxLayout(welcome);
    auto* card = new QWidget(welcome);
    card->setMaximumWidth(UiZoom::s(508));
    auto* form = new QVBoxLayout(card);
    form->setSpacing(UiZoom::s(14));
    auto* heading = new QLabel(tr("连接本机 Codex"), card);
    heading->setObjectName("connectorHeading");
    form->addWidget(heading);
    auto* intro =
        new QLabel(tr("使用这台电脑上的 Codex 账号、配置和工作目录。会话默认仅在本机。你可以单独选择要共享给自己其他设备的会话。"), card);
    intro->setWordWrap(true);
    intro->setObjectName("connectorHint");
    form->addWidget(intro);
    auto* mode = new QComboBox(card);
    mode->setObjectName("hostCodexMode");
    mode->addItem(tr("启动本机 Codex"));
    mode->addItem(tr("连接已运行的 Codex 后台"));
    form->addWidget(mode);
    auto* row = new QHBoxLayout;
    auto* program = new QLineEdit(HostCodexTransport::locate(), card);
    program->setObjectName("hostCodexProgram");
    program->setPlaceholderText(tr("Codex 可执行文件路径"));
    program->setCursorPosition(program->text().size());
    auto* browse = new QPushButton(tr("选择文件"), card);
    browse->setObjectName("hostCodexBrowse");
    connect(browse, &QPushButton::clicked, this, [this, program] {
        auto path = QFileDialog::getOpenFileName(this, tr("选择 Codex 可执行文件"), program->text());
        if (!path.isEmpty()) program->setText(path);
    });
    row->addWidget(program, 1);
    row->addWidget(browse);
    form->addLayout(row);
    auto* socket = new QLineEdit(card);
    socket->setObjectName("hostCodexSocket");
    socket->setPlaceholderText(tr("本机套接字路径（留空使用 Codex 默认值）"));
    socket->hide();
    form->addWidget(socket);
    auto* hint = new QLabel(card);
    hint->setWordWrap(true);
    hint->setObjectName("connectorHint");
    const auto explain = [=](int index) {
        socket->setVisible(index == 1);
        hint->setText(index ? tr("需要支持 app-server proxy 的 Codex。只有同一个后台才能接续正在执行的任务。")
                            : tr("可新建对话或继续已保存的对话。请先在终端登录 Codex。"));
    };
    explain(0);
    connect(mode, &QComboBox::currentIndexChanged, this, explain);
    form->addWidget(hint);
    auto* start = new QPushButton(tr("连接 Codex"), card);
    start->setObjectName("hostCodexConnect");
    form->addWidget(start);
    auto* status = new QLabel(card);
    status->setObjectName("hostCodexStatus");
    status->setWordWrap(true);
    form->addWidget(status);
    auto* centered = new QHBoxLayout;
    centered->addStretch(1);
    centered->addWidget(card, 6);
    centered->addStretch(1);
    center->addStretch();
    center->addLayout(centered);
    center->addStretch();
    stack->addWidget(welcome);

    auto* split = new QSplitter(Qt::Horizontal, stack);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(1);
    auto* sidebar = new QWidget(split);
    sidebar->setObjectName("hostCodexSidebar");
    auto* side = new QVBoxLayout(sidebar);
    auto* bar = new QHBoxLayout;
    auto* label = new QLabel(tr("本机 Codex"), sidebar);
    label->setObjectName("connectorTitle");
    auto* reload = new QPushButton(tr("刷新"), sidebar);
    reload->setObjectName("hostCodexRefresh");
    bar->addWidget(label);
    bar->addStretch();
    bar->addWidget(reload);
    side->addLayout(bar);
    auto* add = new QPushButton(tr("＋  新建对话"), sidebar);
    add->setObjectName("hostCodexNew");
    side->addWidget(add);
    auto* list = new QListWidget(sidebar);
    list->setObjectName("hostCodexThreads");
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setTextElideMode(Qt::ElideRight);
    side->addWidget(list, 1);
    auto* more = new QPushButton(tr("加载更多"), sidebar);
    more->hide();
    side->addWidget(more);
    auto* share = new QPushButton(tr("共享到我的设备"),sidebar);
    share->setObjectName("hostCodexShare");
    share->hide();
    side->addWidget(share);
    auto* end = new QPushButton(tr("断开连接"), sidebar);
    end->setObjectName("hostCodexDisconnect");
    side->addWidget(end);
    auto* detail = new QWidget(split);
    auto* body = new QVBoxLayout(detail);
    body->setContentsMargins(0, 0, 0, 0);
    auto* notice = new QLabel(detail);
    notice->setWordWrap(true);
    notice->setObjectName("hostCodexNotice");
    notice->hide();
    body->addWidget(notice);
    // Sharing is per thread and explicit. Do not auto-export the host's
    // native catalog, or let an incoming message create a grant.
    auto* confirm = new QWidget(detail);
    auto* prompt = new QVBoxLayout(confirm);
    auto* description = new QLabel(tr("允许同一 MaiChat 账号的其他设备查看此会话历史、发送文字、停止任务和处理审批？"
                                      "同步服务会保存展示消息。断开 Codex 或停止共享后，其他设备不能再操作此会话。"),
                                   confirm);
    description->setWordWrap(true);
    prompt->addWidget(description);
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("取消"), confirm);
    auto* allow = new QPushButton(tr("确认共享此会话"), confirm);
    allow->setObjectName("hostCodexShareConfirm");
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(allow);
    prompt->addLayout(buttons);
    body->addWidget(confirm);
    confirm->hide();
    connect(cancel, &QPushButton::clicked, confirm, &QWidget::hide);
    auto* pages = new QStackedWidget(detail);
    body->addWidget(pages, 1);
    auto* empty = new QLabel(tr("选择本机会话，或新建对话并选择工作目录"), pages);
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setObjectName("connectorHint");
    pages->addWidget(empty);
    split->addWidget(sidebar);
    split->addWidget(detail);
    split->setStretchFactor(1, 1);
    split->setSizes({UiZoom::s(265), UiZoom::s(820)});
    stack->addWidget(split);

    connect(start, &QPushButton::clicked, this, [=] {
        if (account.isEmpty()) {
            status->setText(tr("请先登录 MaiChat"));
            return;
        }
        start->setEnabled(false);
        status->setText(tr("正在连接…"));
        connection->connectHost(program->text().trimmed(), mode->currentIndex() == 1, socket->text().trimmed());
    });
    connect(end, &QPushButton::clicked, connection, &HostCodexConnection::disconnectHost);
    connect(connection, &HostCodexConnection::connectedChanged, this, [=](bool ready, const QString& reason) {
        revokeShares();
        confirm->hide();
        share->hide();
        start->setEnabled(true);
        status->setText(ready ? QString() : reason);
        notice->hide();
        list->clear();
        more->hide();
        pages->setEnabled(true);
        pages->setCurrentIndex(0);
        for (auto* view : std::as_const(views_)) {
            view->detachSource();
            pages->removeWidget(view);
            view->deleteLater();
        }
        views_.clear();
        recent_.clear();
        stack->setCurrentIndex(ready ? 1 : 0);
        add->setEnabled(true);
        list->setEnabled(true);
        end->setEnabled(true);
    });
    const auto findRow = [list](const QString& id) -> QListWidgetItem* {
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole) == id) return list->item(i);
        return nullptr;
    };
    const auto render = [this, connection](QListWidgetItem* item) {
        const auto session = connection->source(item->data(Qt::UserRole).toString());
        const auto status = session ? session->statusText() : QString();
        const auto name = item->data(Qt::UserRole + 1).toString();
        const auto shared = sync_ && sync_->isShared(shares_.value(item->data(Qt::UserRole).toString()));
        item->setText((shared ? tr("共享 · ") : QString()) + (status.isEmpty() ? name : status + " · " + name));
    };
    const auto showNotice = [notice](const QString& message) {
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
    };
    const auto updateShare = [=] {
        const auto id = recent_.value(0);
        share->setVisible(!id.isEmpty());
        share->setText(sync_ && sync_->isShared(shares_.value(id)) ? tr("停止共享此会话") : tr("共享到我的设备"));
        if (auto* item = findRow(id)) render(item);
    };
    connect(share, &QPushButton::clicked, this, [=] {
        const auto id = recent_.value(0);
        if (!sync_ || id.isEmpty()) return showNotice(tr("设备同步服务尚未连接"));
        if (sync_->isShared(shares_.value(id))) {
            sync_->unshareConversation(shares_.take(id));
            showNotice({});
            updateShare();
            return;
        }
        confirm->setProperty("thread", id);
        confirm->show();
    });
    connect(allow, &QPushButton::clicked, this, [=] {
        confirm->hide();
        const auto id = confirm->property("thread").toString();
        auto* item = findRow(id);
        if (!sync_ || id.isEmpty() || id != recent_.value(0) || !item || views_.value(id) != pages->currentWidget())
            return;
        const auto room = sync_->shareConversation(connection->session(id), item->data(Qt::UserRole + 1).toString());
        if (room.isEmpty()) return showNotice(tr("暂时无法共享，请检查设备同步连接后重试"));
        shares_.insert(id, room);
        showNotice({});
        updateShare();
    });
    connect(connection, &HostCodexConnection::notice, this, showNotice);
    connect(connection, &HostCodexConnection::titleChanged, this, [=](const QString& id, const QString& title) {
        if (auto* item = findRow(id)) {
            item->setData(Qt::UserRole + 1, title);
            render(item);
        }
    });
    const auto updateDisconnect = [=] {
        end->setEnabled(add->isEnabled() && (mode->currentIndex() == 1 || !connection->hasActiveThreads()));
    };
    // Only serialize native create/resume requests. Generating an answer,
    // steering and deciding approvals never block selection in another row.
    connect(connection, &HostCodexConnection::openingChanged, this, [=](bool opening) {
        add->setEnabled(!opening);
        list->setEnabled(!opening);
        // A failed resume must not leave the new title selected over
        // the old composer. Only a confirmed thread takes input.
        confirm->hide();
        share->setEnabled(!opening);
        pages->setEnabled(!opening);
        if (!opening && !recent_.isEmpty()) list->setCurrentItem(findRow(recent_.front()));
        updateDisconnect();
    });
    connect(connection, &HostCodexConnection::statusChanged, this, [=](const QString& id) {
        if (auto* item = findRow(id)) render(item);
        if (views_.value(id) == pages->currentWidget()) {
            if (auto src = connection->source(id)) showNotice(src->noticeText());
        }
        updateDisconnect();
    });
    connect(reload, &QPushButton::clicked, this, [connection] { connection->refresh(); });
    connect(more, &QPushButton::clicked, this, [=] { connection->refresh(more->property("cursor").toString()); });
    connect(connection, &HostCodexConnection::catalogPage, this,
            [=](const QJsonArray& rows, const QString& cursor, bool append) {
                // A first page may omit unsaved or older running threads. Keep
                // their rows and the current selection until explicitly detached.
                if (!append)
                    for (int i = list->count() - 1; i >= 0; --i)
                        if (!views_.contains(list->item(i)->data(Qt::UserRole).toString())) delete list->takeItem(i);
                for (auto v : rows) {
                    const auto r = v.toObject();
                    const auto id = r["id"].toString();
                    if (id.isEmpty()) continue;
                    auto title = r["name"].toString().simplified();
                    if (title.isEmpty()) title = r["preview"].toString().simplified();
                    auto* item = findRow(id);
                    if (!item) item = new QListWidgetItem(list);
                    item->setData(Qt::UserRole, id);
                    item->setData(Qt::UserRole + 1, title.isEmpty() ? tr("新对话") : title.left(120));
                    item->setToolTip(r["cwd"].toString().toHtmlEscaped());
                    render(item);
                }
                more->setProperty("cursor", cursor);
                more->setVisible(!cursor.isEmpty());
            });
    connect(add, &QPushButton::clicked, this, [this, connection] {
        auto dir = QFileDialog::getExistingDirectory(this, tr("选择工作目录"), QDir::homePath());
        if (!dir.isEmpty()) connection->createThread(dir);
    });
    const auto select = [connection](QListWidgetItem* item) {
        connection->selectThread(item->data(Qt::UserRole).toString());
    };
    connect(list, &QListWidget::itemClicked, this, select);
    connect(list, &QListWidget::itemActivated, this, select);
    connect(connection, &HostCodexConnection::selected, this, [=](const QString& id, const QString& title) {
        const auto src = connection->source(id);
        if (!src) return;
        auto* item = findRow(id);
        if (!item) {
            item = new QListWidgetItem;
            item->setData(Qt::UserRole, id);
            item->setData(Qt::UserRole + 1, title.isEmpty() ? tr("新对话") : title);
            list->insertItem(0, item);
        }
        list->setCurrentItem(item);
        render(item);
        auto* view = views_.value(id);
        if (!view) {
            view = new ConversationSourceView(pages);
            views_.insert(id, view);
            pages->addWidget(view);
            const auto session = connection->session(id);
            view->setSource(session->port(MaiConversationSession::Access::Local), session->identity());
            view->setTitle(QStringLiteral("Codex"));
        }
        pages->setCurrentWidget(view);
        showNotice(src->noticeText());
        recent_.removeAll(id);
        recent_.prepend(id);
        confirm->hide();
        updateShare();
        // Drop only cold, persisted, idle views. Never evict an active
        // subscription, outstanding approval or an unsent draft.
        for (int i = recent_.size() - 1; i >= 5; --i) {
            const auto old = recent_.at(i);
            auto* inactive = views_.value(old);
            if (inactive->hasDraftText() || !connection->releaseIdleThread(old)) continue;
            recent_.removeAt(i);
            views_.remove(old);
            pages->removeWidget(inactive);
            inactive->deleteLater();
            if (auto* oldRow = findRow(old)) render(oldRow);
        }
    });
    UiPalette::setStyleSheet(this, QStringLiteral(R"(
        #hostCodexPage { background:#ffffff; }
        #hostCodexSidebar { background:#fafafa; }
        #connectorHeading { font-size:24px;font-weight:600; }
        #connectorTitle { font-size:17px;font-weight:600; }
        #connectorHint { color:#707070; font-size:14px; }
        #hostCodexNotice,#hostCodexStatus { color:#b54708; padding:6px; }
        #hostCodexProgram,#hostCodexSocket,#hostCodexMode { border:1px solid #dedede;border-radius:8px;padding:9px; }
        #hostCodexBrowse,#hostCodexConnect,#hostCodexNew,#hostCodexShare,#hostCodexDisconnect { border-radius:8px;background:#f0f0f0;padding:10px; }
        #hostCodexConnect { background:#1677df;color:white;font-weight:600; }
        #hostCodexConnect:hover { background:#1467c7; }
        #hostCodexShare:hover,#hostCodexBrowse:hover,#hostCodexNew:hover,#hostCodexDisconnect:hover {background:#e8e8e8;}
        #hostCodexThreads { border:none;background:transparent;outline:0; }
        #hostCodexThreads::item { border-radius:8px;padding:10px 8px; }
        #hostCodexThreads::item:selected { background:#eaeaea; color:#171717; }
    )"));
}
