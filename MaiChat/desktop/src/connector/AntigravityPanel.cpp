#include "connector/AntigravityPanel.h"
#include "connector/AntigravityInstall.h"
#include "MaiCurlDownload.h"
#include "ui/AppMessageDialog.h"
#include "ui/AppTextInputDialog.h"
#include "ui/ConversationSourceView.h"
#include "ui/UiZoom.h"
#include <QCryptographicHash>
#include <QDir>
#include <QCheckBox>
#include <QProgressBar>
#include <QTemporaryDir>
#include "agent/DesktopSessionSyncCoordinator.h"
#include <QFileDialog>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace {
QString rowKey(const QJsonValue& row) { return "agy:" + row.toObject()["id"].toString(); }
}

AntigravityPanel::AntigravityPanel(const QString& account, QStackedWidget* pages,
                                 ConversationMessageView::HostBinder binder)
    : QWidget(pages), account_(account), pages_(pages), binder_(std::move(binder)) {
    const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto hash = QCryptographicHash::hash(account.toUtf8(), QCryptographicHash::Sha256).toHex();
    if (!account.isEmpty() && !base.isEmpty()) {
        store_ = base + "/connectors/catalog/" + QString::fromLatin1(hash) + ".json";
        QFile file(store_);
        if (file.open(QIODevice::ReadOnly)) catalog_ = QJsonDocument::fromJson(file.readAll()).array();
    }
    auto* layout = new QHBoxLayout(this);
    auto* form = new QWidget(this);
    form->setMaximumWidth(UiZoom::s(408));
    auto* body = new QVBoxLayout(form);
    body->setAlignment(Qt::AlignVCenter);
    body->setSpacing(UiZoom::s(12));
    form->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    layout->addStretch();
    layout->addWidget(form, 1, Qt::AlignVCenter);
    layout->addStretch();
    auto* logo = new QLabel(form);
    const int size = UiZoom::s(74);
    logo->setPixmap(QPixmap(":/maichat/icons/antigravity.png").scaled(
        size * 3,size * 3,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    logo->setFixedSize(size,size);
    logo->setScaledContents(true);
    body->addWidget(logo,0,Qt::AlignHCenter);
    auto* brand = new QLabel("Google Antigravity", form);
    brand->setAlignment(Qt::AlignCenter);
    UiZoom::setStyle(brand, "font-size:22px;font-weight:600;");
    body->addWidget(brand);
    path_ = new QLabel(form);
    path_->setWordWrap(true);
    path_->setTextFormat(Qt::PlainText);
    path_->setAlignment(Qt::AlignCenter);
    body->addWidget(path_);
    status_ = new QLabel(form);
    status_->setObjectName("antigravityStatus");
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    status_->setAlignment(Qt::AlignCenter);
    UiZoom::setStyle(status_, "color:#a75812;font-size:@detail;");
    body->addWidget(status_);
    progress_ = new QProgressBar(form);
    progress_->setRange(0,0);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(UiZoom::s(4));
    body->addWidget(progress_);
    auto* terms = new QLabel(tr("使用官方 CLI，登录由 Google 管理。<a href=\"https://antigravity.google/terms/\">服务条款</a>"), form);
    terms->setAlignment(Qt::AlignCenter);
    terms->setOpenExternalLinks(true);
    terms->setWordWrap(true);
    body->addWidget(terms);
    title_ = new QLineEdit(form);
    title_->setObjectName("antigravityName");
    title_->setMaxLength(96);
    title_->setPlaceholderText(tr("会话名称（默认使用文件夹名）"));
    body->addWidget(title_);
    auto* row = new QHBoxLayout;
    directory_ = new QLineEdit(form);
    directory_->setObjectName("antigravityWorkspace");
    directory_->setPlaceholderText(tr("选择信任的项目目录"));
    row->addWidget(directory_,1);
    choose_ = new QPushButton(tr("浏览…"), form);
    row->addWidget(choose_);
    body->addLayout(row);
    share_ = new QCheckBox(tr("允许我的其他设备访问这个会话"),form);
    share_->setObjectName("antigravityShare");
    body->addWidget(share_);
    // The same account may reconnect after the local view has opened.
    auto* retry = new QTimer(this);
    retry->setInterval(5000);
    connect(retry,&QTimer::timeout,this,&AntigravityPanel::updateShares);
    retry->start();
    const auto button = [form, body](const char* id, const QString& title, bool primary = false) {
        auto* b = new QPushButton(title,form);
        b->setObjectName(id);
        b->setCursor(Qt::PointingHandCursor);
        UiZoom::setStyle(b, primary ?
            "QPushButton{background:#1677df;color:white;border-radius:10px;padding:11px;font-weight:600;}"
            "QPushButton:hover{background:#1467c7;}" :
            "QPushButton{color:#1677df;border:none;padding:6px;}");
        body->addWidget(b);
        return b;
    };
    install_ = button("antigravityInstall",tr("下载并安装官方 CLI"),true);
    connect_ = button("antigravityStart",tr("创建会话"),true);
    browse_ = button("antigravityBrowse",tr("选择已有安装…"));
    disconnect_ = button("antigravityDisconnect",tr("断开 Google 连接"));
    cancelButton_ = button("antigravityBack",tr("返回"));
    connect(install_, &QPushButton::clicked, this, &AntigravityPanel::download);
    connect(connect_, &QPushButton::clicked, this, &AntigravityPanel::launch);
    connect(cancelButton_, &QPushButton::clicked, this, [this] { cancel(); back(); });
    connect(browse_, &QPushButton::clicked, this, [this] {
        QPointer<AntigravityPanel> guard(this);
#ifdef Q_OS_WIN
        const auto filter = QStringLiteral("Antigravity (agy.exe cli_windows_x64.exe cli_windows_arm64.exe)");
#else
        const auto filter = QStringLiteral("Antigravity (agy antigravity)");
#endif
        const auto path = QFileDialog::getOpenFileName(this, tr("选择可信的 Google 官方程序"), {}, filter);
        if (!guard || path.isEmpty()) return;
        if (!QFileInfo(path).isFile() || !QFileInfo(path).isExecutable()) return render(tr("请选择可执行文件。"));
        program_ = path;
        render();
    });
    connect(choose_, &QPushButton::clicked, this, [this] {
        QPointer<AntigravityPanel> guard(this);
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择信任的工作目录"),directory_->text());
        if (guard && !path.isEmpty()) directory_->setText(QDir::toNativeSeparators(path));
    });
    connect(disconnect_, &QPushButton::clicked, this, &AntigravityPanel::disconnectSessions);
}

// A restored catalog can exist without a single running CLI process.
bool AntigravityPanel::connected() const {
    for (const auto& session : sessions_) if (session->connected()) return true;
    return false;
}

ConnectorStatus AntigravityPanel::status(const QString& key) const {
    const auto session = sessions_.value(key);
    return session ? session->status() : ConnectorStatus::Idle;
}

void AntigravityPanel::disconnectSessions() {
    const auto warn = [this](const QString& message) {
        if (pages_->currentWidget() == this) render(message);
        else notice(message);
    };
    if (opening_ || anyBusy()) return warn(tr("请先停止正在执行的任务或取消登录。"));
    for (auto* view : std::as_const(views_))
        if (view->hasDraftText()) return warn(tr("请先处理 Google 会话中的草稿。"));
    for (const auto& key : sessions_.keys()) release(key);
    render(tr("已断开，保留本机登录和历史记录。"));
    catalogChanged();
}

AntigravityPanel::~AntigravityPanel() { cancel(); }

void AntigravityPanel::cancel() {
    if (cancel_) mai_download_cancel_request(cancel_.get());
    cancel_.reset();
    opening_.reset();
    login_ = false;
}

void AntigravityPanel::configure(const QString& key) {
    if (opening_ && key == key_) { pages_->setCurrentWidget(this); return; }
    if (opening_) cancel();
    key_ = key;
    share_->setChecked(false);
    title_->clear();
    directory_->clear();
    for (const auto& row : std::as_const(catalog_)) {
        if (rowKey(row) != key) continue;
        title_->setText(row.toObject()["name"].toString());
        directory_->setText(row.toObject()["cwd"].toString());
    }
    if (program_.isEmpty() || !QFileInfo(program_).isExecutable()) program_ = AntigravityInstall::locate();
    pages_->setCurrentWidget(this);
    render();
}

void AntigravityPanel::render(const QString& error) {
    const bool installed = !program_.isEmpty();
    const bool busy = opening_ || cancel_;
    const auto location = QDir::toNativeSeparators(program_);
    path_->setToolTip(location);
    path_->setText(installed ? path_->fontMetrics().elidedText(location,Qt::ElideMiddle,UiZoom::s(334)) :
        tr("没有找到 Antigravity CLI。可从 Google 下载并校验，或选择已有安装。"));
    auto status = error;
    if (cancel_) status = tr("正在下载并校验 Google 官方程序…");
    else if (opening_) status = login_ ? tr("需要登录 Google 账号。") : tr("正在连接，如已打开浏览器，请完成登录…");
    progress_->setVisible(busy && !login_);
    status_->setText(status);
    status_->setVisible(!status.isEmpty());
    install_->setVisible(!installed && !busy && !AntigravityInstall::managed().isEmpty());
    connect_->setVisible(installed && (!busy || login_));
    connect_->setText(login_ ? tr("使用 Google 登录") : key_.isEmpty() ? (connected() ? tr("新建会话") : tr("连接并创建会话")) : tr("恢复会话"));
    browse_->setVisible(!busy);
    disconnect_->setVisible(!sessions_.isEmpty() && !busy);
    cancelButton_->setText(busy ? tr("取消") : tr("返回"));
    for (QLineEdit* field : {directory_,title_}) {
        field->setVisible(installed);
        field->setReadOnly(busy || !key_.isEmpty());
    }
    share_->setVisible(installed && !busy);
    choose_->setVisible(installed && !busy && key_.isEmpty());
}

void AntigravityPanel::download() {
    if (cancel_ || opening_) return;
    const auto dest = AntigravityInstall::managed();
    const auto parent = QFileInfo(dest).absolutePath();
    if (dest.isEmpty() || !QDir().mkpath(parent)) return render(tr("无法创建程序目录。"));
    auto temp = std::make_shared<QTemporaryDir>(parent + "/.download-XXXXXX");
    if (!temp->isValid()) return render(tr("无法创建下载目录。"));
    const auto token = cancel_ = std::shared_ptr<MaiDownloadCancel>(mai_download_cancel_create(),mai_download_cancel_destroy);
    render();
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this,watcher,token,temp,dest] {
        watcher->deleteLater();
        if (cancel_ != token) return;
        cancel_.reset();
        const auto error = watcher->result();
        if (error.isEmpty()) {
            if (!QFile::rename(temp->filePath("verified"),dest))
                return render(tr("无法保存安装文件，请检查权限后重试。"));
            program_ = dest;
        }
        render(error);
    });
    watcher->setFuture(QtConcurrent::run([token,temp]{ return AntigravityInstall::stage(token,temp->path()); }));
}

void AntigravityPanel::launch() {
    if (login_ && opening_) {
        login_ = false;
        render();
        return opening_->login();
    }
    if (opening_ || cancel_) return;
    if (store_.isEmpty()) return render(tr("请先登录 MaiChat。"));
    const QFileInfo directory(directory_->text().trimmed());
    if (!directory.isAbsolute() || !directory.isDir() || QDir(directory.absoluteFilePath()).isRoot())
        return render(tr("请选择已有的非根目录。"));
    const auto path = directory.canonicalFilePath();
    if (path.isEmpty()) return render(tr("无法访问工作目录。"));
    const auto name = title_->text().trimmed().isEmpty() ? directory.fileName() : title_->text().trimmed();
    auto session = opening_ = std::make_shared<AntigravitySession>();
    render();
    auto* source = session.get();
    source->loginRequired = [this] { login_ = true; render(); };
    // Release a failed source after its process callback has unwound. Never
    // redirect a late result into another tab or another signed-in account.
    source->failed = [this,source](QString reason) {
        QTimer::singleShot(0, this, [this,guard=QPointer<AntigravitySession>(source),reason] {
            if (!guard) return;
            if (opening_.get() == guard.data()) {
                cancel();
                render(reason);
            } else {
                const auto room = rooms_.take("agy:" + guard->id());
                if (sync_ && !room.isEmpty()) sync_->unshareConversation(room);
                if (pages_->currentWidget() == views_.value("agy:" + guard->id())) notice(reason);
                catalogChanged();
            }
        });
    };
    source->changed = [this] { catalogChanged(); };
    source->opened = [this,path,name,source] {
        const auto key = "agy:" + source->id();
        if (opening_.get() != source) return;
        if (sessions_.contains(key) || (!key_.isEmpty() && key_ != key)) {
            source->failed(tr("Google 返回了重复的会话标识。"));
            return;
        }
        sessions_[key] = std::move(opening_);
        if (key_.isEmpty()) {
            catalog_.prepend(QJsonObject{{"id",source->id()},{"name",name},{"cwd",path}});
        }
        auto* view = new ConversationSourceView(pages_);
        view->setConversationHostBinder(binder_);
        views_[key] = view;
        pages_->addWidget(view);
        // Provider-prefixed IDs keep history and grants disjoint from Codex.
        MaiConversationIdentity identity{"host-antigravity",account_.toStdString(),key.toStdString()};
        auto channel = std::make_shared<MaiConversationSession>(identity,sessions_[key]);
        channels_[key] = channel;
        view->setSource(channel->port(MaiConversationSession::Access::Local),identity);
        if (share_->isChecked()) {
            rooms_.insert(key,{});
            updateShares();
        }
        view->setTitle("Google Antigravity");
        render();
        catalogChanged();
        if (pages_->currentWidget() == this) select(key);
        if (key_.isEmpty()) save();
    };
    session->start(program_, path, key_.mid(4));
}

void AntigravityPanel::select(const QString& key) {
    if (auto* view = views_.value(key)) {
        if (sessions_[key]->connected()) {
            pages_->setCurrentWidget(view);
            selected(key);
            return;
        }
        if (view->hasDraftText()) {
            pages_->setCurrentWidget(view);
            selected(key);
            return notice(tr("连接已断开，请先保存草稿并清空输入框，然后重新选择此会话。"));
        }
        release(key);
    }
    configure(key);
}

bool AntigravityPanel::owns(QWidget* page) const {
    return page == this || views_.values().contains(qobject_cast<ConversationSourceView*>(page));
}

bool AntigravityPanel::anyBusy() const {
    for (const auto& source : sessions_) if (source->busy()) return true;
    return false;
}

void AntigravityPanel::release(const QString& key) {
    if (auto* view = views_.take(key)) {
        view->detachSource();
        pages_->removeWidget(view);
        view->deleteLater();
    }
    const auto room = rooms_.take(key);
    if (sync_ && !room.isEmpty()) sync_->unshareConversation(room);
    channels_.remove(key);
    sessions_.remove(key);
}

void AntigravityPanel::appendRows(std::vector<MaiConversationSessionInfo>& rows) const {
    for (const auto& row : catalog_) {
        const auto obj = row.toObject();
        const auto key = rowKey(row);
        const auto source = sessions_.value(key);
        const auto state = !source || !source->connected() ? tr("未连接") : source->busy() ? tr("执行中") : tr("已连接");
        rows.push_back({key.toStdString(), obj["name"].toString().toStdString(),
            ("Google Antigravity · " + state + "\n" + obj["cwd"].toString()).toStdString()});
    }
}

void AntigravityPanel::setSync(DesktopSessionSyncCoordinator* sync) {
    if (sync_ == sync) return;
    if (sync_) {
        for (const auto& room : std::as_const(rooms_))
            if (!room.isEmpty()) sync_->unshareConversation(room);
        rooms_.clear();
    }
    sync_ = sync;
    updateShares();
}

void AntigravityPanel::updateShares() {
    if (!sync_ || rooms_.isEmpty()) return;
    for (const auto& row : std::as_const(catalog_)) {
        const auto key = rowKey(row);
        if (!rooms_.contains(key) || sync_->isShared(rooms_.value(key))) continue;
        const auto channel = channels_.value(key);
        if (channel && sessions_.value(key) && sessions_[key]->connected())
            rooms_[key] = sync_->shareConversation(channel,row.toObject()["name"].toString());
    }
}

void AntigravityPanel::save() {
    QDir().mkpath(QFileInfo(store_).absolutePath());
    QSaveFile file(store_);
    const auto data = QJsonDocument(catalog_).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        notice(tr("无法保存 Google 会话列表。"));
}

void AntigravityPanel::rename(const QString& key) {
    AppTextInputDialog::Options options;
    options.title = tr("重命名 Google 会话");
    options.placeholder = tr("会话名称");
    for (const auto& row : std::as_const(catalog_))
        if (rowKey(row) == key) options.initialText = row.toObject()["name"].toString();
    QPointer<AntigravityPanel> guard(this);
    bool ok = false;
    const auto name = AppTextInputDialog::getText(this, options, &ok).simplified();
    if (!guard || !ok || name.isEmpty()) return;
    for (qsizetype i = 0; i < catalog_.size(); ++i) {
        auto obj = catalog_[i].toObject();
        if (rowKey(obj) != key) continue;
        obj["name"] = name.left(96);
        catalog_[i] = obj;
        if (sync_ && rooms_.contains(key))
            rooms_[key] = sync_->shareConversation(channels_.value(key),name.left(96));
        save();
        catalogChanged();
        return;
    }
}

void AntigravityPanel::forget(const QString& key) {
    if (opening_ || (sessions_.value(key) && sessions_.value(key)->busy()))
        return notice(tr("请等待 Google 会话空闲。"));
    QPointer<AntigravityPanel> guard(this);
    if (!AppMessageDialog::confirm(this,tr("移除会话"),tr("从 MaiChat 移除会话和草稿？Google CLI 中的历史仍会保留。"),
                                   tr("移除"),true) || !guard || opening_ || anyBusy()) return;
    const bool active = pages_->currentWidget() == views_.value(key) || (pages_->currentWidget() == this && key_ == key);
    release(key);
    for (qsizetype i = 0; i < catalog_.size(); ++i)
        if (rowKey(catalog_[i]) == key) { catalog_.removeAt(i); break; }
    save();
    catalogChanged();
    if (active) back();
}
