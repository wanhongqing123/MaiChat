#include "connector/HostCodexPage.h"
#include "connector/HostCodexSource.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/AgentContextUsagePresentation.h"
#include <QTimer>
#include "ui/ConversationSourceView.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <utility>

namespace {
// Draw in logical coordinates so the terminal mark stays sharp on both
// Retina displays and desktops with fractional scaling.
class TerminalMark final : public QWidget {
  public:
    explicit TerminalMark(QWidget* parent) : QWidget(parent) { setFixedSize(UiZoom::s(68), UiZoom::s(68)); }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setWindow(0, 0, 68, 68);
        QLinearGradient blue(12, 0, 56, 68);
        blue.setColorAt(0, QColor("#32a7ff"));
        blue.setColorAt(1, QColor("#0863de"));
        painter.setPen(Qt::NoPen);
        painter.setBrush(blue);
        painter.drawRoundedRect(QRectF(1, 1, 66, 66), 17, 17);
        painter.setPen(QPen(Qt::white, 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{{18, 23}, {29, 34}, {18, 45}});
        painter.drawLine(34, 45, 49, 45);
    }
};
} // namespace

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
    connection->formatUsage = formatCodexContextUsage;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* stack = new QStackedWidget(this);
    layout->addWidget(stack);
    auto* welcome = new QWidget(stack);
    auto* center = new QVBoxLayout(welcome);
    auto* card = new QWidget(welcome);
    card->setMaximumWidth(UiZoom::s(332));
    auto* form = new QVBoxLayout(card);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(UiZoom::s(12));
    form->addWidget(new TerminalMark(card), 0, Qt::AlignHCenter);
    auto* heading = new QLabel(tr("本机 Codex"), card);
    heading->setObjectName("connectorHeading");
    heading->setAlignment(Qt::AlignCenter);
    form->addWidget(heading);
    auto* scope = new QLabel(tr("你的其他设备和好友可查看和操作在这里创建的会话"), card);
    scope->setAlignment(Qt::AlignCenter);
    scope->setWordWrap(true);
    scope->setObjectName("connectorHint");
    form->addWidget(scope);
    form->addSpacing(UiZoom::s(4));

    // Empty means automatic. Resolve only on an explicit connect so a new
    // installation is picked up on retry without recreating the page.
    auto* settings = new QWidget(card);
    auto* options = new QVBoxLayout(settings);
    options->setContentsMargins(0, 0, 0, UiZoom::s(4));
    options->setSpacing(UiZoom::s(10));
    auto* row = new QHBoxLayout;
    auto* program = new QLineEdit(settings);
    program->setObjectName("hostCodexProgram");
    program->setAccessibleName(tr("Codex 程序路径"));
    program->setPlaceholderText(tr("自动查找 Codex"));
    program->setClearButtonEnabled(true);
    auto* browse = new QPushButton(tr("浏览…"), settings);
    browse->setObjectName("hostCodexBrowse");
    connect(browse, &QPushButton::clicked, this, [this, program] {
        const auto path = QFileDialog::getOpenFileName(this, tr("选择 Codex 程序"), program->text());
        if (!path.isEmpty()) program->setText(path);
    });
    row->addWidget(program, 1);
    row->addWidget(browse);
    options->addLayout(row);
    auto* attach = new QCheckBox(tr("连接已运行的后台"), settings);
    attach->setObjectName("hostCodexMode");
    options->addWidget(attach);
    auto* socket = new QLineEdit(settings);
    socket->setObjectName("hostCodexSocket");
    socket->setPlaceholderText(tr("套接字路径（可选）"));
    socket->setAccessibleName(tr("套接字路径"));
    socket->hide();
    connect(attach, &QCheckBox::toggled, socket, &QWidget::setVisible);
    options->addWidget(socket);
    settings->hide();
    form->addWidget(settings);
    auto* status = new QLabel(card);
    status->setObjectName("hostCodexStatus");
    status->setAlignment(Qt::AlignCenter);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->hide();
    form->addWidget(status);
    auto* start = new QPushButton(card);
    start->setObjectName("hostCodexConnect");
    start->setCursor(Qt::PointingHandCursor);
    form->addWidget(start);
    auto* advanced = new QPushButton(tr("高级设置"), card);
    advanced->setObjectName("hostCodexAdvanced");
    advanced->setCheckable(true);
    advanced->setCursor(Qt::PointingHandCursor);
    form->addWidget(advanced, 0, Qt::AlignHCenter);
    connect(advanced, &QPushButton::toggled, this, [=](bool open) {
        settings->setVisible(open);
        advanced->setText(open ? tr("收起设置") : tr("高级设置"));
    });
    const auto showStatus = [status](const QString& message) {
        status->setText(message);
        status->setVisible(!message.isEmpty());
    };
    const auto resetAction = [=] {
        showStatus({});
        start->setText(attach->isChecked() ? tr("连接后台") : tr("连接"));
    };
    resetAction();
    connect(program, &QLineEdit::textChanged, this, resetAction);
    connect(socket, &QLineEdit::textChanged, this, resetAction);
    connect(attach, &QCheckBox::toggled, this, resetAction);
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
    auto* pages = new QStackedWidget(detail);
    body->addWidget(pages, 1);
    auto* empty = new QLabel(tr("选择 MaiChat 创建的会话，或新建对话"), pages);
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
        if (account.isEmpty()) return showStatus(tr("请先登录 MaiChat"));
        auto path = program->text().trimmed();
        if (path.isEmpty()) path = HostCodexTransport::locate();
        if (path.isEmpty()) {
            showStatus(tr("未找到 Codex，请安装后重试"));
            start->setText(tr("重试连接"));
            return;
        }
        showStatus({});
        card->setEnabled(false);
        start->setText(tr("正在连接…"));
        connection->connectHost(path, attach->isChecked(), socket->text().trimmed());
    });
    connect(end, &QPushButton::clicked, this, [=] {
        connection->disconnectHost();
        resetAction();
    });
    connect(connection, &HostCodexConnection::connectedChanged, this, [=](bool ready, const QString& reason) {
        revokeShares();
        card->setEnabled(true);
        resetAction();
        if (!ready) showStatus(reason);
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
        item->setText(status.isEmpty() ? name : status + " · " + name);
    };
    const auto showNotice = [notice](const QString& message) {
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
    };
    connect(connection, &HostCodexConnection::notice, this, showNotice);
    connect(connection, &HostCodexConnection::titleChanged, this, [=](const QString& id, const QString& title) {
        if (auto* item = findRow(id)) {
            item->setData(Qt::UserRole + 1, title);
            render(item);
            if (sync_ && shares_.contains(id))
                sync_->shareConversation(connection->session(id),title);
        }
    });
    const auto updateDisconnect = [=] {
        end->setEnabled(add->isEnabled() && (attach->isChecked() || !connection->hasActiveThreads()));
    };
    // Only serialize native create/resume requests. Generating an answer,
    // steering and deciding approvals never block selection in another row.
    connect(connection, &HostCodexConnection::openingChanged, this, [=](bool opening) {
        add->setEnabled(!opening);
        list->setEnabled(!opening);
        // A failed resume must not leave the new title selected over
        // the old composer. Only a confirmed thread takes input.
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
    // Register display-only catalog records. Reading their paged history
    // does not resume a thread or lock it against another Codex client.
    const auto syncRows = [this, list, connection] {
        if (!sync_) return;
        for (int i = 0; i < list->count(); ++i) {
            const auto* item = list->item(i);
            const auto id = item->data(Qt::UserRole).toString();
            if (sync_->isShared(shares_.value(id))) continue;
            const auto session = connection->session(id);
            if (!session) continue;
            const auto room = sync_->shareConversation(session, item->data(Qt::UserRole + 1).toString());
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
    connect(reload, &QPushButton::clicked, this, [connection] { connection->refresh(); });
    connect(more, &QPushButton::clicked, this, [=] { connection->refresh(more->property("cursor").toString()); });
    connect(connection, &HostCodexConnection::catalogPage, this,
            [=](const QJsonArray& rows, const QString& cursor, bool append) {
                // A first page may omit unsaved or older running threads. Keep
                // their rows and the current selection until explicitly detached.
                if (!append) more->setProperty("cursor", QString());
                if (!append)
                    for (int i = list->count() - 1; i >= 0; --i)
                        if (!views_.contains(list->item(i)->data(Qt::UserRole).toString())) delete list->takeItem(i);
                for (auto v : rows) {
                    const auto r = v.toObject();
                    const auto id = r["id"].toString();
                    if (id.isEmpty()) continue;
                    connection->registerThread(r);
                    auto title = r["name"].toString().simplified();
                    if (title.isEmpty()) title = r["preview"].toString().simplified();
                    auto* item = findRow(id);
                    if (!item) item = new QListWidgetItem(list);
                    item->setData(Qt::UserRole, id);
                    item->setData(Qt::UserRole + 1, title.isEmpty() ? tr("新对话") : title.left(120));
                    item->setToolTip(r["cwd"].toString().toHtmlEscaped());
                    render(item);
                }
                syncRows();
                // A whole host page may belong to other clients. The cursor
                // still points to older MaiChat conversations.
                if (!cursor.isEmpty() && cursor != more->property("cursor").toString()) {
                    more->setProperty("cursor", cursor);
                    more->hide();
                    connection->refresh(cursor);
                    return;
                }
                more->setProperty("cursor", cursor);
                more->setVisible(!cursor.isEmpty());
                // A refresh can span pages. Revoke removed threads only
                // after the directory is complete, never between pages.
                if (sync_ && cursor.isEmpty()) {
                    for (const auto& id : shares_.keys()) {
                        auto source = connection->source(id);
                        if (findRow(id) || (source && source->busy())) continue;
                        sync_->unshareConversation(shares_.take(id));
                        connection->releaseIdleThread(id);
                    }
                }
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
            if (auto* oldRow = findRow(old)) render(oldRow);
        }
    });
    UiZoom::setStyle(card, QStringLiteral(R"(
        #connectorHeading { font-size:23px; font-weight:600; }
        #hostCodexStatus { color:#b54708; font-size:14px; }
        #hostCodexProgram,#hostCodexSocket { border:1px solid #dedede; border-radius:8px; padding:8px; font-size:14px; }
        #hostCodexProgram:focus,#hostCodexSocket:focus { border-color:#1677df; }
        #hostCodexMode { font-size:14px; spacing:7px; }
        #hostCodexBrowse { border:none; border-radius:8px; background:#f0f0f0; padding:9px 12px; font-size:14px; }
        #hostCodexBrowse:hover { background:#e8e8e8; }
        #hostCodexConnect { border:none; border-radius:11px; padding:12px; background:#1677df; color:white; font-size:16px; font-weight:600; }
        #hostCodexConnect:hover { background:#1467c7; }
        #hostCodexConnect:pressed { background:#115cb5; }
        #hostCodexConnect:disabled { background:#729ecd; }
        #hostCodexAdvanced { background:transparent; border:none; color:#707070; padding:5px 10px; font-size:14px; }
        #hostCodexAdvanced:hover,#hostCodexAdvanced:focus { color:#1677df; }
    )"));
    UiPalette::setStyleSheet(this, QStringLiteral(R"(
        #hostCodexPage { background:#ffffff; }
        #hostCodexSidebar { background:#fafafa; }
        #connectorTitle { font-size:17px;font-weight:600; }
        #connectorHint { color:#707070; font-size:14px; }
        #hostCodexNotice { color:#b54708; padding:6px; }
        #hostCodexNew,#hostCodexDisconnect { border-radius:8px;background:#f0f0f0;padding:10px; }
        #hostCodexNew:hover,#hostCodexDisconnect:hover {background:#e8e8e8;}
        #hostCodexThreads { border:none;background:transparent;outline:0; }
        #hostCodexThreads::item { border-radius:8px;padding:10px 8px; }
        #hostCodexThreads::item:selected { background:#eaeaea; color:#171717; }
    )"));
}
