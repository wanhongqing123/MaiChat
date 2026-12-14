#include "connector/HostCodexPage.h"
#include "connector/HostCodexSource.h"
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

HostCodexPage::HostCodexPage(const QString& account, QWidget* parent) : QWidget(parent) {
    setObjectName("hostCodexPage");
    auto source = std::make_shared<HostCodexSource>(account);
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
        new QLabel(tr("使用这台电脑上的 Codex 账号、配置和工作目录。会话保存在本机，当前不向其他设备同步。"), card);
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
    auto* empty = new QLabel(tr("选择本机会话，或新建对话并选择工作目录"), pages);
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setObjectName("connectorHint");
    pages->addWidget(empty);
    auto* view = new ConversationSourceView(pages);
    pages->addWidget(view);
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
        source->connectHost(program->text().trimmed(), mode->currentIndex() == 1, socket->text().trimmed());
    });
    connect(end, &QPushButton::clicked, source.get(), &HostCodexSource::disconnectHost);
    connect(source.get(), &HostCodexSource::connectedChanged, this, [=](bool ready, const QString& reason) {
        start->setEnabled(true);
        status->setText(ready ? QString() : reason);
        notice->hide();
        list->clear();
        more->hide();
        pages->setCurrentIndex(0);
        view->detachSource();
        stack->setCurrentIndex(ready ? 1 : 0);
        add->setEnabled(true);
        list->setEnabled(true);
        end->setEnabled(true);
    });
    connect(source.get(), &HostCodexSource::notice, this, [=](const QString& reason) {
        notice->setText(reason);
        notice->show();
    });
    connect(source.get(), &HostCodexSource::busyChanged, this, [=](bool busy) {
        add->setEnabled(!busy);
        list->setEnabled(!busy);
        end->setEnabled(!busy || mode->currentIndex() == 1);
        if (busy) notice->hide();
    });
    connect(reload, &QPushButton::clicked, this, [source] { source->refresh(); });
    connect(more, &QPushButton::clicked, this, [=] { source->refresh(more->property("cursor").toString()); });
    connect(source.get(), &HostCodexSource::catalogPage, this,
            [=](const QJsonArray& rows, const QString& cursor, bool append) {
                if (!append) list->clear();
                for (auto v : rows) {
                    const auto r = v.toObject();
                    const auto id = r["id"].toString();
                    if (id.isEmpty()) continue;
                    auto title = r["name"].toString().simplified();
                    if (title.isEmpty()) title = r["preview"].toString().simplified();
                    auto* item = new QListWidgetItem(title.isEmpty() ? tr("新对话") : title.left(120), list);
                    item->setData(Qt::UserRole, id);
                    item->setToolTip(r["cwd"].toString().toHtmlEscaped());
                    if (view->identity().conversationId == id.toStdString()) list->setCurrentItem(item);
                }
                more->setProperty("cursor", cursor);
                more->setVisible(!cursor.isEmpty());
            });
    connect(add, &QPushButton::clicked, this, [this, source] {
        auto dir = QFileDialog::getExistingDirectory(this, tr("选择工作目录"), QDir::homePath());
        if (!dir.isEmpty()) source->createThread(dir);
    });
    const auto select = [source](QListWidgetItem* item) { source->selectThread(item->data(Qt::UserRole).toString()); };
    connect(list, &QListWidget::itemClicked, this, select);
    connect(list, &QListWidget::itemActivated, this, select);
    connect(source.get(), &HostCodexSource::selected, this, [=](const QString& id, const QString& title) {
        notice->hide();
        view->setSource(source, {"host-codex", account.toStdString(), id.toStdString()});
        view->setTitle(QStringLiteral("Codex"));
        pages->setCurrentWidget(view);
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole) == id) {
                list->setCurrentRow(i);
                return;
            }
        auto* item = new QListWidgetItem(title.isEmpty() ? tr("新对话") : title);
        item->setData(Qt::UserRole, id);
        list->insertItem(0, item);
        list->setCurrentRow(0);
    });
    UiPalette::setStyleSheet(this, QStringLiteral(R"(
        #hostCodexPage { background:#ffffff; }
        #hostCodexSidebar { background:#fafafa; }
        #connectorHeading { font-size:24px;font-weight:600; }
        #connectorTitle { font-size:17px;font-weight:600; }
        #connectorHint { color:#707070; font-size:14px; }
        #hostCodexNotice,#hostCodexStatus { color:#b54708; padding:6px; }
        #hostCodexProgram,#hostCodexSocket,#hostCodexMode { border:1px solid #dedede;border-radius:8px;padding:9px; }
        #hostCodexBrowse,#hostCodexConnect,#hostCodexNew,#hostCodexDisconnect { border-radius:8px;background:#f0f0f0;padding:10px; }
        #hostCodexConnect { background:#1677df;color:white;font-weight:600; }
        #hostCodexConnect:hover { background:#1467c7; }
        #hostCodexBrowse:hover,#hostCodexNew:hover,#hostCodexDisconnect:hover {background:#e8e8e8;}
        #hostCodexThreads { border:none;background:transparent;outline:0; }
        #hostCodexThreads::item { border-radius:8px;padding:10px 8px; }
        #hostCodexThreads::item:selected { background:#eaeaea; color:#171717; }
    )"));
}
