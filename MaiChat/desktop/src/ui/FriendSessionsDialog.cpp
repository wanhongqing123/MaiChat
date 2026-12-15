#include "ui/FriendSessionsDialog.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "app/RemoteIMApplication.h"
#include "ui/UiZoom.h"

#include <QCryptographicHash>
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
        connect(refresh_, &QPushButton::clicked, this, [this] { catalog(); });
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
        edit_->setEnabled(ready);
        send_->setEnabled(ready && !edit_->text().trimmed().isEmpty());
        list_->setEnabled(!busy_);
        refresh_->setEnabled(!busy_ && !listing_);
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
                writable_ = available && !result["busy"].toBool();
                if (!busy_) status_->setText(!available ? tr("只读 · 目标设备离线或不支持接收")
                    : writable_ ? tr("消息将在好友设备上执行") : tr("会话正在执行任务"));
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
        if (accepted) {
            edit_->clear();
            drafts_.remove(room_);
            read({});
        }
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
        status_->setText(tr("正在发送…"));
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
    QPushButton *refresh_, *older_, *send_;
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
