#include "connector/ConnectorTools.h"
#include "connector/ConnectorMcp.h"
#include "connector/AntigravityPanel.h"
#include "connector/AntigravityInstall.h"
#include "MaiCurlDownload.h"
#include "ui/AppMessageDialog.h"
#include "ui/AppTextInputDialog.h"
#include "ui/ConversationSourceView.h"
#include <QCryptographicHash>
#include <QDir>
#include <QTemporaryDir>
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/DesktopTextCapsule.h"
#include <QFileDialog>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>
#include <utility>

namespace {
QString rowKey(const QJsonValue& row) { return "agy:" + row.toObject()["id"].toString(); }
}

AntigravityPanel::AntigravityPanel(const QString& account, QStackedWidget* pages,
                                 ConversationMessageView::HostBinder binder)
    : QObject(pages), account_(account), pages_(pages), binder_(std::move(binder)) {
    const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto hash = QCryptographicHash::hash(account.toUtf8(), QCryptographicHash::Sha256).toHex();
    if (!account.isEmpty() && !base.isEmpty()) {
        store_ = base + "/connectors/catalog/" + QString::fromLatin1(hash) + ".json";
        QFile file(store_);
        if (file.open(QIODevice::ReadOnly)) catalog_ = QJsonDocument::fromJson(file.readAll()).array();
    }
    program_ = AntigravityInstall::locate();
    // The same account may reconnect after the local view has opened.
    auto* retry = new QTimer(this);
    retry->setInterval(5000);
    connect(retry,&QTimer::timeout,this,&AntigravityPanel::updateShares);
    retry->start();
}

bool AntigravityPanel::installed() const {
    return !program_.isEmpty() && QFileInfo(program_).isExecutable();
}

QString AntigravityPanel::actionTitle() const {
    if (cancel_) return tr("取消下载");
    if (auth_ || opening_) return loggingIn_ ? tr("取消登录") : tr("取消连接");
    if (connected()) return tr("断开连接");
    return installed() ? tr("连接") : tr("下载安装");
}

void AntigravityPanel::browse() {
    if (working() || connected()) return;
    QPointer<AntigravityPanel> guard(this);
#ifdef Q_OS_WIN
    const auto filter = QStringLiteral("Antigravity (agy.exe cli_windows_x64.exe cli_windows_arm64.exe)");
#else
    const auto filter = QStringLiteral("Antigravity (agy antigravity)");
#endif
    const auto path = QFileDialog::getOpenFileName(pages_, tr("选择可信的 Google 官方程序"), {}, filter);
    if (!guard || path.isEmpty()) return;
    if (!QFileInfo(path).isFile() || !QFileInfo(path).isExecutable()) return render(tr("请选择可执行文件。"));
    program_ = path;
    render();
}

// A restored catalog can exist without a single running CLI process.
bool AntigravityPanel::connected() const {
    if (signedIn_) return true;
    for (const auto& session : sessions_) if (session->connected()) return true;
    return false;
}

ConnectorStatus AntigravityPanel::status(const QString& key) const {
    const auto session = sessions_.value(key);
    return session ? session->status() : ConnectorStatus::Idle;
}

void AntigravityPanel::disconnectSessions() {
    if (working() || anyBusy()) return notice(tr("请先停止正在执行的任务或取消登录。"));
    for (auto* view : std::as_const(views_))
        if (view->hasDraftText()) return notice(tr("请先处理 Google 会话中的草稿。"));
    for (const auto& key : sessions_.keys()) release(key);
    signedIn_ = false;
    render();
}

AntigravityPanel::~AntigravityPanel() { cancel(); }

void AntigravityPanel::cancel() {
    if (cancel_) mai_download_cancel_request(cancel_.get());
    cancel_.reset();
    opening_.reset();
    if (created_) std::exchange(created_, {})({});
    loggingIn_ = false;
    if (auto* process = std::exchange(auth_, nullptr)) {
        // kill() is asynchronous on Windows. Drop the callbacks immediately
        // and let the process finish before destroying the Qt wrapper.
        process->disconnect(this);
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
        } else {
            connect(process, &QProcess::finished, process, &QObject::deleteLater);
            connect(process, &QProcess::started, process, &QProcess::kill);
            connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) process->deleteLater();
            });
            process->kill();
        }
    }
}

void AntigravityPanel::render(const QString& error) {
    if (tools_ && toolsOnline_ != connected()) {
        toolsOnline_ = connected();
        tools_->stateChanged("host-antigravity");
    }
    catalogChanged();
    if (!error.isEmpty()) notice(error);
}

void AntigravityPanel::activate() {
    if (working()) {
        cancel();
        return render();
    }
    if (connected()) return disconnectSessions();
    if (store_.isEmpty()) return render(tr("请先登录 MaiChat。"));
    if (!installed()) program_ = AntigravityInstall::locate();
    if (!installed()) {
        signedIn_ = false;
        return download();
    }
    authenticate(Auth::Check);
}

void AntigravityPanel::createSession() {
    if (!connected() || working()) return;
    QPointer<AntigravityPanel> guard(this);
    const auto path = QFileDialog::getExistingDirectory(pages_, tr("选择工作目录"), QDir::homePath());
    if (guard && !path.isEmpty() && !working() && connected()) launch(path);
}

// The official CLI owns browser authentication and credentials. Only inspect
// the documented exit code. Connecting must not create an ACP session or
// give the CLI a project until the user explicitly chooses one.
void AntigravityPanel::authenticate(Auth step) {
    auto* process = auth_ = new QProcess(this);
    loggingIn_ = step == Auth::Login;
    process->setWorkingDirectory(QDir::homePath());
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    process->setStandardInputFile(QProcess::nullDevice());
    const auto finish = [this, step, process](int code) {
        if (auth_ != process) return;
        auth_ = nullptr;
        loggingIn_ = false;
        process->deleteLater();
        if (step == Auth::Check && code == 1) return authenticate(Auth::Login);
        if (code != 0) return render(tr("Google 连接失败，请重试或检查 CLI 版本。"));
        if (step == Auth::Login) return authenticate(Auth::Verify);
        signedIn_ = true;
        render();
    };
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit ? code : -1);
    });
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(-1);
    });
    QTimer::singleShot(loggingIn_ ? 180000 : 30000, process, [this, process] {
        if (auth_ != process) return;
        cancel();
        render(tr("Google 连接超时，请重试。"));
    });
    render();
    QStringList args{"login"};
    if (!loggingIn_) args.append("--status");
    process->start(program_, args);
}

void AntigravityPanel::download() {
    if (working()) return;
    const auto dest = AntigravityInstall::managed();
    const auto parent = QFileInfo(dest).absolutePath();
    if (dest.isEmpty()) return render(tr("当前平台请通过菜单选择已有安装。"));
    if (!QDir().mkpath(parent)) return render(tr("无法创建程序目录。"));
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

void AntigravityPanel::launch(const QString& directoryPath, const QString& resume,
                              std::function<void(QString)> created, const QString& title) {
    // Background requests must complete even when local validation fails.
    if (created && (working() || store_.isEmpty() || !installed() || !connected()))
        return created({});
    if (working()) return notice(tr("请等待 Google 连接完成或在首页取消。"));
    notice({});
    if (store_.isEmpty()) return render(tr("请先登录 MaiChat。"));
    if (!installed()) program_ = AntigravityInstall::locate();
    if (!installed()) {
        signedIn_ = false;
        back();
        return render(tr("请先下载并安装 Google Antigravity。"));
    }
    const QFileInfo directory(directoryPath);
    const auto path = directory.canonicalFilePath();
    if (!directory.isAbsolute() || !directory.isDir() || path.isEmpty() || QDir(path).isRoot())
        return created ? created({}) : render(tr("请选择已有的非根目录。"));
    created_ = std::move(created);
    const auto name = (title.simplified().isEmpty() ? directory.fileName() : title.simplified()).left(96);
    const QPointer<QWidget> origin(pages_->currentWidget());
    auto session = opening_ = std::make_shared<AntigravitySession>();
    render();
    auto* source = session.get();
    if (tools_ && mcp_) source->bindTools(tools_,mcp_);
    // A saved session may need fresh authorization since the last status check.
    source->loginRequired = [this, source] {
        if (opening_.get() != source) return;
        if (created_) return source->failed(tr("请先在本机登录 Google。"));
        signedIn_ = false;
        loggingIn_ = true;
        render();
        source->login();
    };
    // Release a failed source after its process callback has unwound. Never
    // redirect a late result into another tab or another signed-in account.
    source->failed = [this,source](QString reason) {
        QTimer::singleShot(0, this, [this,guard=QPointer<AntigravitySession>(source),reason] {
            if (!guard) return;
            if (opening_.get() == guard.data()) {
                cancel();
                signedIn_ = false;
                render(reason);
            } else {
                signedIn_ = false;
                const auto room = rooms_.take("agy:" + guard->id());
                if (sync_ && !room.isEmpty()) sync_->unshareConversation(room);
                if (pages_->currentWidget() == views_.value("agy:" + guard->id())) notice(reason);
                render();
            }
        });
    };
    source->changed = [this] { catalogChanged(); };
    source->opened = [this, path, name, source, resume, origin] {
        const auto key = "agy:" + source->id();
        if (opening_.get() != source) return;
        if (sessions_.contains(key) || (!resume.isEmpty() && resume != key)) {
            source->failed(tr("Google 返回了重复的会话标识。"));
            return;
        }
        loggingIn_ = false;
        signedIn_ = true;
        sessions_[key] = std::move(opening_);
        if (resume.isEmpty()) {
            catalog_.prepend(QJsonObject{{"id",source->id()},{"name",name},{"cwd",path}});
        }
        auto* view = new ConversationSourceView(pages_);
        view->setConversationHostBinder(binder_);
        views_[key] = view;
        pages_->addWidget(view);
        // Keep native modes local to this owner. A late update must not
        // change the settings of a replacement view with the same key.
        source->modesChanged = [guard = QPointer(view), session = QPointer(source)](
                const QString& current, const AntigravitySession::Choices& modes) {
            if (!guard || !session) return;
            using Setting = ConversationSourceView::ConnectorSetting;
            guard->setConnectorOptions(Setting::Mode, current, modes, [session](const QString& value) {
                if (session) session->selectMode(value);
            });
            // Only the local owner may change the CLI launch policy. Leave
            // the user's global rules and other open conversations untouched.
            if (!session->canReload()) return;
            guard->setConnectorOptions(Setting::Permission, session->permission(),
                {{"inherit",tr("跟随 CLI 设置")}, {"sandbox",tr("沙盒运行")}, {"turbo",tr("Turbo（自动批准）")}},
                [guard,session](const QString& value) {
                    if (!guard || !guard->isVisible() || !session || session->busy()) return;
                    if (value == "turbo" && !AppMessageDialog::confirm(guard, tr("开启 Turbo？"),
                        tr("Google 可自动批准文件修改、命令执行等工具调用。共享设备和其他会话发来的任务也会使用此权限。仅对当前会话有效，断开后恢复 CLI 设置。"),
                        tr("开启 Turbo"), true)) return;
                    if (guard && guard->isVisible() && session) session->selectPermission(value);
                });
        };
        source->settingsReset = [this, key, source] {
            if (sessions_.value(key).get() == source && pages_->currentWidget() == views_.value(key))
                notice(tr("权限已切换，部分设置未能恢复，请核对模型、思考强度和工作模式。"));
        };
        source->modeRejected = [this, key, source] {
            if (sessions_.value(key).get() == source && pages_->currentWidget() == views_.value(key))
                notice(tr("Google 未确认工作模式，请重试。"));
        };
        // Provider-prefixed IDs keep history and grants disjoint from Codex.
        MaiConversationIdentity identity{"host-antigravity",account_.toStdString(),key.toStdString()};
        auto channel = std::make_shared<MaiConversationSession>(identity,sessions_[key]);
        channels_[key] = channel;
        view->setSource(channel->port(MaiConversationSession::Access::Local),identity);
        view->setTitle("Google Antigravity");
        render();
        if (!created_ && origin && pages_->currentWidget() == origin) select(key);
        if (resume.isEmpty()) save();
        if (created_) std::exchange(created_, {})(key);
    };
    session->start(program_, path, resume.mid(4));
}

bool AntigravityPanel::canShare(const QString& key) const {
    const auto session = sessions_.value(key);
    return session && session->connected();
}

// Sharing is an explicit, per-open-session action. Restoring a saved row
// must never silently renew access from the user's other devices.
void AntigravityPanel::setSharing(const QString& key, bool enabled) {
    if (!canShare(key) || enabled == sharing(key)) return;
    if (enabled) {
        rooms_.insert(key, {});
        updateShares();
    } else {
        const auto room = rooms_.take(key);
        if (sync_ && !room.isEmpty()) sync_->unshareConversation(room);
    }
    catalogChanged();
}

void AntigravityPanel::select(const QString& key) {
    if (auto* view = views_.value(key)) {
        if (sessions_[key]->connected()) {
            pages_->setCurrentWidget(view);
            selected(key);
            if (tools_ && !sessions_[key]->toolsAttached())
                notice(tr("当前 Google 会话未启用 MaiChat 工具，请检查 CLI 的 HTTP 工具支持和账号状态。"));
            return;
        }
        if (view->hasDraftText()) {
            pages_->setCurrentWidget(view);
            selected(key);
            return notice(tr("连接已断开，请先保存草稿并清空输入框，然后重新选择此会话。"));
        }
        release(key);
    }
    for (const auto& row : std::as_const(catalog_))
        if (rowKey(row) == key) return launch(row.toObject()["cwd"].toString(), key);
}

bool AntigravityPanel::owns(QWidget* page) const {
    return views_.values().contains(qobject_cast<ConversationSourceView*>(page));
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
    if (auto source = sessions_.value(key)) source->unbindTools();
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

// Only expose live, account-owned channels. Stored rows never grant access.
void AntigravityPanel::setTools(ConnectorTools* tools) {
    if (!tools || tools_) return;
    tools_ = tools;
    mcp_ = new ConnectorMcp(tools);
    toolsOnline_ = connected();
    ConnectorTools::Provider provider;
    provider.ready = [guard = QPointer(this)] { return guard && guard->connected(); };
    provider.ids = [this] { return channels_.keys(); };
    provider.known = [this](QString id) { return channels_.contains(id); };
    provider.find = [this](QString id) -> ConnectorTools::Target {
        auto source = sessions_.value(id);
        if (!source || !source->connected()) return {};
        QString name;
        for (const auto& row : std::as_const(catalog_))
            if (rowKey(row) == id) name = row.toObject()["name"].toString();
        return {channels_.value(id),name,source->workspace(),source->currentTurn(),source->busy(),source->busy()};
    };
    provider.create = [this](QString path, QString title, auto done) {
        launch(path,{},std::move(done),title);
    };
    provider.rename = [this](QString id, QString title, auto done) {
        renameTo(id,title);
        done({});
    };
    provider.history = [this](QJsonObject args, auto done) {
        auto source = sessions_.value(args["thread"].toString());
        if (!source) return done({},tr("会话不可用。"));
        QString error;
        const auto result = source->readHistory(args,error);
        done(result,error);
    };
    tools->addProvider("host-antigravity",std::move(provider));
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
    const auto name = AppTextInputDialog::getText(pages_, options, &ok).simplified();
    if (!guard || !ok || name.isEmpty()) return;
    renameTo(key,name);
}

void AntigravityPanel::renameTo(const QString& key, const QString& name) {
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
    if (!AppMessageDialog::confirm(pages_,tr("移除会话"),tr("从 MaiChat 移除会话和草稿？Google CLI 中的历史仍会保留。"),
                                   tr("移除"),true) || !guard || opening_ || anyBusy()) return;
    const bool active = pages_->currentWidget() == views_.value(key);
    if (tools_) tools_->forget(key);
    release(key);
    DesktopTextCapsule::erase({"host-antigravity", account_.toStdString(), key.toStdString()});
    for (qsizetype i = 0; i < catalog_.size(); ++i)
        if (rowKey(catalog_[i]) == key) { catalog_.removeAt(i); break; }
    save();
    catalogChanged();
    if (active) back();
}
