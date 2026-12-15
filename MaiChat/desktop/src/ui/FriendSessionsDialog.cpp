#include "ui/FriendSessionsDialog.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "app/RemoteIMApplication.h"
#include "ui/UiZoom.h"

#include <QComboBox>
#include <QInputDialog>
#include <QMessageBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {
// Session controls are issued against the selected room and its live request IDs.
// Text is rendered literally and is never resolved as a local path or HTML.
class FriendSessionsDialog final : public QDialog {
public:
    FriendSessionsDialog(QWidget* parent, RemoteIMApplication& app, DesktopSessionSyncCoordinator& sync,
                         QString peer, const QString& name)
        : QDialog(parent), app_(app), sync_(&sync), peer_(std::move(peer)), generation_(app.connectionGeneration()) {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(tr("好友会话"));
        setObjectName("friendSessions");
        resize(UiZoom::s(840), UiZoom::s(560));
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 16);
        layout->setSpacing(12);
        auto* header = new QHBoxLayout;
        auto* title = new QLabel(name, this);
        title->setTextFormat(Qt::PlainText);
        title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        title->setObjectName("friendTitle");
        header->addWidget(title, 1);
        refresh_ = new QPushButton(tr("刷新"), this);
        settings_ = new QPushButton(tr("会话设置"), this);
        settings_->setObjectName("friendSessionSettings");
        header->addWidget(settings_);
        header->addWidget(refresh_);
        layout->addLayout(header);
        auto* content = new QHBoxLayout;
        list_ = new QListWidget(this);
        list_->setObjectName("friendSessionList");
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_->setTextElideMode(Qt::ElideRight);
        content->addWidget(list_, 1);
        auto* right = new QVBoxLayout;
        older_ = new QPushButton(tr("查看更早消息"), this);
        older_->hide();
        right->addWidget(older_, 0, Qt::AlignHCenter);
        history_ = new QPlainTextEdit(this);
        history_->setObjectName("friendSessionHistory");
        history_->setReadOnly(true);
        right->addWidget(history_, 1);
        pending_ = new QPlainTextEdit(this);
        pending_->setReadOnly(true);
        pending_->setMaximumHeight(UiZoom::s(110));
        right->addWidget(pending_);
        choices_ = new QWidget(this);
        auto* choices = new QHBoxLayout(choices_);
        choices->setContentsMargins(0,0,0,0);
        right->addWidget(choices_);
        status_ = new QLabel(this);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        status_->setObjectName("friendSessionStatus");
        right->addWidget(status_);
        auto* composer = new QHBoxLayout;
        edit_ = new QLineEdit(this);
        edit_->setPlaceholderText(tr("发送到所选会话"));
        edit_->setMaxLength(4096);
        edit_->setObjectName("friendSessionInput");
        send_ = new QPushButton(tr("发送"), this);
        send_->setObjectName("friendSessionSend");
        composer->addWidget(edit_, 1);
        stop_ = new QPushButton(tr("停止"), this);
        stop_->setObjectName("friendSessionStop");
        composer->addWidget(stop_);
        composer->addWidget(send_);
        right->addLayout(composer);
        content->addLayout(right, 2);
        layout->addLayout(content, 1);
        for (auto* button : findChildren<QPushButton*>()) button->setAutoDefault(false);
        UiZoom::setStyle(this, QStringLiteral(R"(
            #friendSessions {background:white;}
            #friendTitle {font-size:@section; font-weight:600;}
            #friendSessionStatus {color:#707070; font-size:@metadata;}
            QPushButton {border:0; background:#f2f2f2; padding:8px 13px; border-radius:8px;}
            QPushButton:hover {background:#e5e5e5;}
            #friendSessionSend:enabled {background:#1677df; color:white;}
            QLineEdit, QPlainTextEdit, QListWidget {border:1px solid #dedede; border-radius:9px; padding:8px;}
            QListWidget::item {padding:10px 6px; border-radius:6px;}
            QListWidget::item:selected {background:#e8f3ff; color:#171717;}
        )"));
        connect(&sync, &QObject::destroyed, this, &QDialog::reject);
        connect(&app_, &RemoteIMApplication::connectionChanged, this, &QDialog::reject);
        connect(&app_, &RemoteIMApplication::acceptedFriendsChanged, this, [this] { if (!valid()) reject(); });
        connect(stop_, &QPushButton::clicked, this, [this] {
            if (!turn_.isEmpty()) issue({{"action","stop"},{"turnId",turn_}});
        });
        connect(settings_, &QPushButton::clicked, this, [this] { issue({{"action","get_session"}}); });
        updateInput();
        connect(refresh_, &QPushButton::clicked, this, [this] { catalog(); });
        connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (row < 0) return;
            if (!room_.isEmpty()) drafts_[room_] = edit_->text();
            ++revision_;
            resetControls();
            updateInput();
            status_->setText(tr("正在读取会话…"));
            room_ = rooms_.at(row).toObject()["room"].toString();
            edit_->setText(drafts_.value(room_));
            messages_.clear();
            history_->clear();
            before_.clear();
            older_->hide();
            read({});
        });
        connect(older_, &QPushButton::clicked, this, [this] { read(before_); });
        connect(edit_, &QLineEdit::textChanged, this, [this] { updateInput(); });
        connect(edit_, &QLineEdit::returnPressed, send_, &QPushButton::click);
        connect(send_, &QPushButton::clicked, this, [this] { submit(); });
        connect(this, &QDialog::finished, this, [this] { ++revision_; sync_.clear(); });
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] {
            if (isVisible() && !busy_ && !reading_ && !room_.isEmpty()) read({});
        });
        timer->start(4000);
        // A friend can create their first session while this dialog is open.
        // Refresh the directory without resetting the active history or draft.
        auto* directory = new QTimer(this);
        directory->setObjectName("friendCatalogTimer");
        connect(directory, &QTimer::timeout, this, [this] {
            if (isVisible() && !busy_) catalog();
        });
        directory->start(15000);
        catalog();
    }

private:
    bool valid() const {
        return sync_ && app_.connectionReady() && app_.connectionGeneration() == generation_ &&
               app_.acceptedFriendsReady() && app_.isAcceptedFriend(peer_);
    }
    void updateInput() {
        const bool ready = !busy_ && writable_ && !room_.isEmpty();
        stop_->setVisible(writable_ && !turn_.isEmpty());
        stop_->setEnabled(ready);
        settings_->setVisible(writable_ && !backend_.isEmpty());
        settings_->setEnabled(ready && turn_.isEmpty());
        choices_->setEnabled(ready);
        pending_->setVisible(!prompt_.isEmpty());
        choices_->setVisible(!prompt_.isEmpty() && choices_->layout()->count() > 0);
        send_->setText(!question_.isEmpty() ? tr("回答") : turn_.isEmpty() ? tr("发送") : tr("补充"));
        edit_->setEnabled(ready);
        send_->setEnabled(ready && !edit_->text().trimmed().isEmpty());
        list_->setEnabled(!busy_);
        refresh_->setEnabled(!busy_ && !listing_);
    }
    void resetControls() {
        writable_ = false;
        backend_.clear();
        turn_.clear();
        question_.clear();
        prompt_ = {};
        pending_->clear();
    }

    // Render only live owner-provided choices. Do not infer approval from
    // a chat message, and never carry a handle across a room change.
    void showPrompt(const QJsonObject& next, bool question) {
        if (next == prompt_) return;
        prompt_ = next;
        question_ = question ? next["id"].toString() : QString();
        auto* row = choices_->layout();
        while (row->count()) {
            auto* item = row->takeAt(0);
            item->widget()->hide();
            item->widget()->deleteLater();
            delete item;
        }
        if (next.isEmpty()) return;
        const auto id = next["id"].toString();
        pending_->setPlainText(question ? next["question"].toString() :
            next["tool"].toString() + "\n" + next["input"].toString());
        auto add = [this,row,id,question](const QString& label,const QString& field,const QString& value) {
            auto* button = new QPushButton(label,choices_);
            button->setAutoDefault(false);
            row->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,id,question,field,value] {
                if (prompt_["id"] != id) return;
                issue({{"action",question ? "answer" : "permission"},{"id",id},{field,value}});
            });
        };
        if (question) {
            for (const auto& option : next["options"].toArray())
                add(option.toString(),"text",option.toString());
            choices_->setVisible(row->count() > 0);
        } else if (!next["choices"].toArray().isEmpty()) {
            for (const auto& value : next["choices"].toArray()) {
                const auto choice = value.toObject();
                add(choice["title"].toString(),"choice",choice["key"].toString());
            }
        } else {
            add(tr("允许一次"),"decision","approved");
            if (next["allowForSession"].toBool()) add(tr("本会话允许"),"decision","approved_for_session");
            add(tr("拒绝"),"decision","denied");
        }
    }
    void clearRooms() {
        ++revision_;
        reading_ = false;
        resetControls();
        if (!room_.isEmpty()) drafts_[room_] = edit_->text();
        room_.clear();
        edit_->clear();
        list_->clear();
        history_->clear();
        messages_.clear();
        rooms_ = {};
        older_->hide();
    }
    void catalog() {
        if (!valid()) return reject();
        if (listing_ || busy_) return;
        listing_ = true;
        updateInput();
        if (rooms_.isEmpty()) status_->setText(tr("正在读取会话…"));
        sync_->friendRequest(peer_, {{"action","catalog"}},
            [this,guard=QPointer(this)](const QJsonObject& result,const QString& error) {
                if (!guard || !valid()) return;
                listing_ = false;
                updateInput();
                if (busy_) return;
                const auto rows = result["sessions"].toArray();
                if (!error.isEmpty() || rows.isEmpty()) {
                    clearRooms();
                    status_->setText(error.isEmpty() ? tr("好友暂无同步会话") : error);
                    return updateInput();
                }
                int selected = -1;
                {
                    const QSignalBlocker block(list_);
                    const auto scroll = list_->verticalScrollBar()->value();
                    list_->clear();
                    rooms_ = rows;
                    for (const auto& value : rows) {
                        const auto row = value.toObject();
                        if (row["room"].toString() == room_) selected = list_->count();
                        const auto title = row["title"].toString().trimmed();
                        list_->addItem(row["device"].toString() + " · " + (title.isEmpty() ? tr("新对话") : title));
                    }
                    if (selected >= 0) list_->setCurrentRow(selected);
                    list_->verticalScrollBar()->setValue(scroll);
                }
                if (selected < 0) list_->setCurrentRow(0);
                else if (!reading_) read({});
            });
    }
    void read(const QString& before) {
        if (!valid()) return reject();
        const auto version = ++revision_;
        reading_ = true;
        older_->setEnabled(false);
        sync_->friendRequest(peer_, {{"action","history"},{"room",room_},{"before",before}},
            [this,guard=QPointer(this),version,before](const QJsonObject& result,const QString& error) {
                if (!guard || !valid() || version != revision_) return;
                reading_ = false;
                if (!error.isEmpty()) {
                    clearRooms();
                    status_->setText(error);
                    return updateInput();
                }
                const bool available = result["writable"].toBool(rooms_.at(list_->currentRow()).toObject()["writable"].toBool());
                backend_ = result["controls"].toString();
                if (backend_ == "codex" && result["connector"].toBool()) backend_ = "connector";
                turn_ = result["turnId"].toString();
                writable_ = available && (!result["busy"].toBool() || !backend_.isEmpty());
                const auto approvals = result["permissions"].toArray();
                const auto questions = result["questions"].toArray();
                showPrompt(approvals.isEmpty() ? questions.at(0).toObject() : approvals.first().toObject(),
                           approvals.isEmpty() && !questions.isEmpty());
                if (!busy_) status_->setText(!available ? tr("只读 · 目标设备离线或不支持接收")
                    : result["busy"].toBool() ? tr("正在执行") : QString());
                if (!before.isEmpty() || messages_.isEmpty()) before_ = result["before"].toString();
                older_->setVisible(!before_.isEmpty());
                older_->setEnabled(true);
                const auto items = result["messages"].toArray();
                bool changed = false;
                for (const auto& value : items) {
                    const auto msg = value.toObject();
                    const auto id = msg["id"].toString();
                    const auto line = (msg["role"] == "user" ? tr("用户") : tr("助手")) + "\n" + msg["text"].toString();
                    if (messages_.value(id) != line) { messages_[id] = line; changed = true; }
                }
                if (changed) {
                    auto* bar = history_->verticalScrollBar();
                    const auto offset = bar->maximum() - bar->value();
                    history_->setPlainText(messages_.values().join("\n\n"));
                    bar->setValue(bar->maximum() - offset);
                }
                updateInput();
            });
    }
    void finishSend(const QString& notice, bool accepted = false, const QJsonObject& settings = {}) {
        busy_ = false;
        older_->setEnabled(true);
        status_->setText(notice);
        if (accepted && sendingDraft_) {
            edit_->clear();
            drafts_.remove(room_);
        }
        updateInput();
        if (!accepted) return;
        if (operation_ == "get_session") return showSettings(settings);
        if (operation_ == "session_delete") {
            const auto removed = room_;
            clearRooms();
            drafts_.remove(removed);
        }
        if (operation_ == "session_delete" || operation_ == "rename") return catalog();
        read({});
    }
    void submit() {
        const auto text = edit_->text().trimmed();
        if (!valid() || !send_->isEnabled() || text.isEmpty()) return;
        if (text.toUtf8().size() > 4096) return finishSend(tr("消息过长，请缩短后发送"));
        if (!question_.isEmpty()) issue({{"action","answer"},{"id",question_},{"text",text}}, true);
        else if (!turn_.isEmpty()) issue({{"action","steer"},{"turnId",turn_},{"text",text}}, true);
        else issue({{"action","prompt"},{"text",text}},true);
    }

    void issue(const QJsonObject& op, bool draft = false) {
        if (!valid() || busy_ || !writable_ || room_.isEmpty()) return;
        operation_ = op["action"].toString();
        sendingDraft_ = draft;
        // Old text-only receivers must never interpret a control as a prompt.
        QJsonObject frame{{"room",room_}};
        if (operation_ == "prompt") frame.insert("text",op["text"]);
        else frame.insert("operation",op);
        busy_ = true;
        ++revision_;
        reading_ = false;
        older_->setEnabled(false);
        updateInput();
        const auto digest = DesktopSessionSyncCoordinator::friendDigest(frame);
        status_->setText(tr("正在发送…"));
        sync_->friendRequest(peer_, {{"action","prepare"},{"room",room_},{"sha256",digest}},
            [this,guard=QPointer(this),frame](const QJsonObject& result,const QString& error) mutable {
                if (!guard || !valid()) return;
                const auto ticket = result["ticket"].toString();
                if (!error.isEmpty() || ticket.isEmpty()) return finishSend(error.isEmpty() ? tr("会话不可用") : error);
                frame.insert("ticket",ticket);
                frame.insert("slot",result["slot"]);
                app_.client().sendFriendSessionInput(peer_, frame, [this,guard,ticket](bool ok,const QString& reason) {
                        if (!guard || !valid()) return;
                        if (!ok) return finishSend(reason);
                        status_->setText(tr("已发出，等待会话接收…"));
                        checkReceipt(ticket, 12);
                    });
            });
    }
    void showSettings(const QJsonObject& data) {
        // A modal child keeps the selection stable. Also check the room after
        // nested dialogs, since the owner can remove a session at any time.
        auto* panel = new QDialog(this);
        panel->setObjectName("friendSessionControls");
        panel->setAttribute(Qt::WA_DeleteOnClose);
        panel->setWindowTitle(tr("会话设置"));
        auto* layout = new QVBoxLayout(panel);
        const auto room = room_;
        auto apply = [this,guard=QPointer(this),panel=QPointer(panel),room](const QJsonObject& op) {
            if (!guard || !panel || room != room_ || !valid() || !panel->isVisible()) return;
            panel->accept();
            issue(op);
        };
        auto button = [&](const QString& label,auto callback) {
            auto* b = new QPushButton(label,panel);
            b->setAutoDefault(false);
            layout->addWidget(b);
            connect(b,&QPushButton::clicked,panel,callback);
        };
        auto* model = new QComboBox(panel);
        model->setPlaceholderText(tr("选择模型"));
        const auto models = data["models"].toArray();
        model->setEditable(models.isEmpty());
        for (auto value : models) {
            const auto row = value.toObject();
            const auto title = row["title"].toString();
            model->addItem(title.isEmpty() ? row["id"].toString() : title, row["id"].toString());
        }
        if (models.isEmpty()) model->setEditText(data["model"].toString());
        else model->setCurrentIndex(model->findData(data["model"].toString()));
        layout->addWidget(model);
        auto* effort = new QComboBox(panel);
        auto load = [model,models,effort,data] {
            effort->clear();
            effort->addItem(tr("默认思考强度"),QString());
            for (auto value : models.at(model->currentIndex()).toObject()["efforts"].toArray())
                effort->addItem(value.toString(),value.toString());
            if (model->currentData().toString() == data["model"].toString())
                effort->setCurrentIndex(qMax(0,effort->findData(data["reasoningEffort"].toString())));
            effort->setVisible(effort->count() > 1);
        };
        layout->addWidget(effort);
        connect(model,&QComboBox::currentIndexChanged,panel,load);
        load();
        button(tr("应用模型"),[model,effort,apply] {
            const QString id = model->isEditable() ? model->currentText() : model->currentData().toString();
            if (id.isEmpty()) return;
            QJsonObject op{{"action","set_model"},{"model",id}};
            if (effort->count() > 1) op.insert("reasoningEffort",effort->currentData().toString());
            apply(op);
        });
        if (backend_ != "mai") {
            auto* policy = new QComboBox(panel);
            policy->setObjectName("friendSessionPolicy");
            policy->setPlaceholderText(tr("操作权限"));
            policy->addItem(tr("请求批准"),"ask");
            policy->addItem(tr("帮我批准"),"assisted");
            policy->addItem(tr("完全访问"),"full_access");
            policy->setCurrentIndex(policy->findData(data["policy"].toString()));
            layout->addWidget(policy);
            button(tr("应用权限"),[policy,apply] {
                if (policy->currentIndex() >= 0)
                    apply({{"action","set_permission"},{"policy",policy->currentData().toString()}});
            });
        }
        if (backend_ != "connector") {
            button(tr("重命名"),[panel,apply] {
                const auto title = QInputDialog::getText(panel,tr("重命名"),tr("会话名称")).trimmed();
                if (!title.isEmpty()) apply({{"action","rename"},{"title",title}});
            });
            button(tr("更改工作目录"),[panel,apply] {
                const auto path = QInputDialog::getText(panel,tr("工作目录"),tr("好友设备上的绝对路径"));
                if (!path.isEmpty()) apply({{"action","session_set_workspace"},{"workspace_path",path}});
            });
            button(tr("删除会话"),[panel,apply] {
                if (QMessageBox::question(panel,tr("删除会话"),tr("也将从好友的设备上删除这条会话。确定删除？"),
                    QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel) == QMessageBox::Yes)
                    apply({{"action","session_delete"}});
            });
        }
        panel->open();
    }
    void checkReceipt(const QString& ticket, int remaining) {
        QTimer::singleShot(1000, this, [this,ticket,remaining] {
            if (!valid()) return reject();
            sync_->friendRequest(peer_, {{"action","result"},{"room",room_},{"ticket",ticket}},
                [this,guard=QPointer(this),ticket,remaining](const QJsonObject& result,const QString& error) {
                    if (!guard || !valid()) return;
                    if (result["state"] == "accepted") return finishSend({}, true, result["settings"].toObject());
                    if (result["state"] == "rejected") return finishSend(tr("目标会话未接收，请刷新"));
                    if (!error.isEmpty() || remaining == 1) return finishSend(tr("未取得回执，请先核对会话记录"));
                    checkReceipt(ticket, remaining - 1);
                });
        });
    }

    RemoteIMApplication& app_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    const QString peer_;
    const quint64 generation_;
    QPushButton *refresh_, *older_, *send_, *stop_, *settings_;
    QPlainTextEdit* pending_;
    QWidget* choices_;
    QJsonObject prompt_;
    QString backend_, turn_, question_, operation_;
    bool sendingDraft_ = false;
    QLineEdit* edit_;
    QPlainTextEdit* history_;
    QListWidget* list_;
    QLabel* status_;
    bool listing_ = false, busy_ = false, writable_ = false, reading_ = false;
    quint64 revision_ = 0;
    QString room_, before_;
    QJsonArray rooms_;
    QMap<QString, QString> messages_;
    QHash<QString, QString> drafts_;
};
} // namespace

void showFriendSessions(QWidget* parent, RemoteIMApplication& app, DesktopSessionSyncCoordinator& sync,
                        const QString& peer, const QString& name) {
    auto* dialog = new FriendSessionsDialog(parent, app, sync, peer, name);
    dialog->open();
}
