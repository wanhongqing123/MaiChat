#include "ui/FriendSessionsDialog.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "app/RemoteIMApplication.h"
#include "ui/UiZoom.h"

#include <QCryptographicHash>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

namespace {
// A scoped viewer. Friend rooms have no model, approval or lifecycle controls.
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
        share_ = new QPushButton(tr("共享我的会话"), this);
        share_->setEnabled(false);
        share_->setObjectName("friendSessionShare");
        header->addWidget(refresh_);
        header->addWidget(share_);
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
        connect(refresh_, &QPushButton::clicked, this, [this] { catalog("catalog"); });
        connect(share_, &QPushButton::clicked, this, [this, name] {
            if (sharing_) return catalog("revoke");
            auto* prompt = new QMessageBox(QMessageBox::Question, tr("共享全部会话"),
                tr("允许 %1 查看你所有已同步会话和今后新增会话的文字历史，并向在线电脑发送任务？"
                   "任务将使用目标会话的权限，可能修改文件或消耗额度。你可以随时停止共享。").arg(name),
                QMessageBox::Yes | QMessageBox::Cancel, this);
            prompt->setAttribute(Qt::WA_DeleteOnClose);
            prompt->setTextFormat(Qt::PlainText);
            prompt->setDefaultButton(QMessageBox::Cancel);
            connect(prompt, &QDialog::finished, this, [this](int result) {
                if (result == QMessageBox::Yes && valid() && isVisible()) catalog("grant");
            });
            prompt->open();
        });
        connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (row < 0) return;
            if (!room_.isEmpty()) drafts_[room_] = edit_->text();
            ++revision_;
            writable_ = false;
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
        catalog("catalog");
    }

private:
    bool valid() const {
        return sync_ && app_.connectionReady() && app_.connectionGeneration() == generation_ &&
               app_.acceptedFriendsReady() && app_.isAcceptedFriend(peer_);
    }
    void updateInput() {
        const bool ready = !busy_ && writable_ && !room_.isEmpty();
        edit_->setEnabled(ready);
        send_->setEnabled(ready && !edit_->text().trimmed().isEmpty());
        list_->setEnabled(!busy_);
        refresh_->setEnabled(!busy_);
        share_->setEnabled(!busy_ && loaded_);
    }
    void clearRooms() {
        ++revision_;
        reading_ = false;
        writable_ = false;
        if (!room_.isEmpty()) drafts_[room_] = edit_->text();
        room_.clear();
        edit_->clear();
        list_->clear();
        history_->clear();
        messages_.clear();
        rooms_ = {};
        older_->hide();
    }
    void catalog(const QString& action) {
        if (!valid()) return reject();
        const auto selected = room_;
        clearRooms();
        busy_ = true;
        updateInput();
        status_->setText(tr("正在读取会话…"));
        sync_->friendRequest(peer_, {{"action",action}},
            [this,guard=QPointer(this),selected](const QJsonObject& result,const QString& error) {
                if (!guard || !valid()) return;
                busy_ = false;
                loaded_ = error.isEmpty();
                sharing_ = result["sharing"].toBool();
                share_->setText(sharing_ ? tr("停止共享我的会话") : tr("共享我的会话"));
                rooms_ = result["sessions"].toArray();
                int index = 0;
                for (const auto& value : std::as_const(rooms_)) {
                    const auto r = value.toObject();
                    if (r["room"].toString() == selected) index = list_->count();
                    list_->addItem(r["device"].toString() + " · " + r["title"].toString());
                }
                status_->setText(!error.isEmpty() ? error : result["allowed"].toBool()
                    ? tr("好友暂无同步会话") : tr("好友尚未向你共享会话"));
                updateInput();
                if (!rooms_.isEmpty()) list_->setCurrentRow(index);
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
                writable_ = available && !result["busy"].toBool();
                if (!busy_) status_->setText(!available ? tr("只读 · 目标设备离线或不支持接收")
                    : writable_ ? tr("发给该会话的消息将在好友设备上执行") : tr("会话正在执行任务"));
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
    void finishSend(const QString& notice, bool accepted = false) {
        if (accepted) edit_->clear();
        busy_ = false;
        status_->setText(notice);
        updateInput();
    }
    void submit() {
        const auto text = edit_->text().trimmed();
        if (!valid() || !send_->isEnabled() || text.isEmpty()) return;
        if (text.toUtf8().size() > 4096) return finishSend(tr("消息过长，请缩短后发送"));
        busy_ = true;
        ++revision_;
        reading_ = false;
        older_->setEnabled(false);
        updateInput();
        const auto digest = QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
        status_->setText(tr("正在确认会话权限…"));
        sync_->friendRequest(peer_, {{"action","prepare"},{"room",room_},{"sha256",digest}},
            [this,guard=QPointer(this),text](const QJsonObject& result,const QString& error) {
                if (!guard || !valid()) return;
                const auto ticket = result["ticket"].toString();
                if (!error.isEmpty() || ticket.isEmpty()) return finishSend(error.isEmpty() ? tr("会话不可用") : error);
                app_.client().sendFriendSessionInput(peer_, {{"room",room_},{"text",text},{"ticket",ticket},
                    {"slot",result["slot"]}}, [this,guard,ticket](bool ok,const QString& reason) {
                        if (!guard || !valid()) return;
                        if (!ok) return finishSend(reason);
                        status_->setText(tr("已发出，等待会话接收…"));
                        checkReceipt(ticket, 12);
                    });
            });
    }
    void checkReceipt(const QString& ticket, int remaining) {
        QTimer::singleShot(1000, this, [this,ticket,remaining] {
            if (!valid()) return reject();
            sync_->friendRequest(peer_, {{"action","result"},{"room",room_},{"ticket",ticket}},
                [this,guard=QPointer(this),ticket,remaining](const QJsonObject& result,const QString& error) {
                    if (!guard || !valid()) return;
                    if (result["state"] == "accepted") return finishSend(tr("目标会话已接收"), true);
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
    QPushButton *refresh_, *share_, *older_, *send_;
    QLineEdit* edit_;
    QPlainTextEdit* history_;
    QListWidget* list_;
    QLabel* status_;
    bool sharing_ = false, loaded_ = false, busy_ = false, writable_ = false, reading_ = false;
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
