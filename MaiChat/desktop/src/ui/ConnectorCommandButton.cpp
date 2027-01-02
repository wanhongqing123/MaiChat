#include "ui/ConnectorCommandButton.h"
#include "ui/AppMessageDialog.h"
#include "ui/AppTextInputDialog.h"
#include "ui/ComposerTextEdit.h"
#include "ui/MessageContextMenu.h"
#include "ui/SlashCommandDefinitions.h"
#include "ui/UiZoom.h"
#include "markdown/MarkdownView.h"
#include "ui/ConversationMessageView.h"
#include <QDateTime>
#include <QUuid>
#include <QRegularExpression>
#include <QTimer>


ConnectorCommandButton::ConnectorCommandButton(ComposerTextEdit* editor, MarkdownView* timeline)
    : QPushButton(editor), editor_(editor), timeline_(timeline) {
    setObjectName("connectorCommandButton");
    setAccessibleName(tr("Codex 命令"));
    setToolTip(tr("Codex 命令"));
    setCursor(Qt::PointingHandCursor);
    setFixedSize(UiZoom::s(36), UiZoom::s(36));
    setIconSize(QSize(UiZoom::s(19), UiZoom::s(19)));
    setIcon(QIcon(":/maichat/icons/terminal-2.svg"));
    UiZoom::setStyle(this, "QPushButton{background:transparent;border:0;border-radius:8px;}"
                           "QPushButton:hover{background:#ededed;}");
    hide();
    editor->setLeadingAction(this);
    connect(this, &QPushButton::clicked, this, &ConnectorCommandButton::menu);
}

void ConnectorCommandButton::bind(const QString& identity, Handler handler, QPushButton* settings, QStringList supported) {
    if (identity != identity_) {
        ++serial_;
        for (const auto& id : std::as_const(resultRows_)) timeline_->removeItem(id);
        resultRows_.clear();
    }
    identity_ = identity;
    handler_ = std::move(handler);
    settings_ = settings;
    supported_ = std::move(supported);
    setAccessibleName(supported_.isEmpty() ? tr("Codex 命令") : tr("Agent 命令"));
    setToolTip(accessibleName());
    setVisible(!identity.isEmpty() && bool(handler_));
    editor_->positionCornerAction();
}

// IM and Studio share the catalog but lack this settings panel.
static bool headerSetting(const QString& name) {
    return name == "model" || name == "models" || name == "plan" || name == "build" || name == "permissions";
}

void ConnectorCommandButton::menu() {
    const QPointer<ConnectorCommandButton> guard(this);
    const auto scope = identity_;
    ActionPopup popup(this);
    popup.setObjectName("connectorCommandPopup");
    MessageContextMenu::applyStyle(popup);
    for (const auto& item : slashCommandDefinitions()) {
        const auto name = item.command.trimmed();
        if (headerSetting(name.mid(1))) continue;
        if (!supported_.isEmpty() && !supported_.contains(name.mid(1))) continue;
        auto* action = popup.addAction(name + "    " + item.label);
        action->setData(name.mid(1));
        action->setObjectName(item.objectName);
    }
    popup.adjustSize();
    const auto* action = popup.exec(mapToGlobal(QPoint(0, -popup.height() - UiZoom::s(4))));
    if (guard && action && scope == identity_ && isVisible()) run(action->data().toString(), {}, true);
}

bool ConnectorCommandButton::consume(const QString& text) {
    if (identity_.isEmpty()) return false;
    static const QRegularExpression slash(R"(^/([A-Za-z]+)(?:\s+([\s\S]*))?$)");
    const auto match = slash.match(text.trimmed());
    if (!match.hasMatch()) return false;
    const auto name = match.captured(1).toLower();
    // Never mistake a pasted filesystem path or arbitrary ordinary prose
    // for a command. Only known command names are intercepted.
    // Retired commands must not send arguments to a model or change settings.
    if (headerSetting(name)) {
        editor_->clear();
        display(name, tr("请在右上角的「…」中调整会话设置。"));
        return true;
    }
    if (!handler_) return false;
    bool known = false;
    for (const auto& item : slashCommandDefinitions()) known |= item.command.trimmed() == "/" + name;
    if (!known) return false;
    editor_->clear();
    run(name, match.captured(2).trimmed(), false);
    return true;
}

void ConnectorCommandButton::run(const QString& name, const QString& argument, bool fromMenu) {
    const QPointer<ConnectorCommandButton> guard(this);
    const auto scope = identity_;
    ++serial_;
    if (!supported_.isEmpty() && !supported_.contains(name))
        return display(name, tr("当前会话不支持此命令。输入 /help 查看可用命令。"));
    if (!argument.isEmpty() && !QStringList{"goal","btw"}.contains(name))
        return display(name, tr("此命令不接受参数"));
    if (name == "help") {
        QStringList lines;
        for (const auto& item : slashCommandDefinitions())
            if (!headerSetting(item.command.trimmed().mid(1)) &&
                (supported_.isEmpty() || supported_.contains(item.command.trimmed().mid(1))))
                lines << item.command.trimmed() + "    " + item.label;
        if (settings_) lines << tr("会话设置请使用右上角的「…」。");
        if (supported_.contains("goal")) lines << tr("/goal 目标文字 | status | pause | resume | clear");
        if (supported_.isEmpty()) lines << tr("\n/goal 目标文字 | status | pause | resume | clear\n"
                    "/btw 子问题\n/clear 清空历史并保留会话 ID 和工作目录");
        return display(name, lines.join("\n\n"));
    }
    QString arg = argument;
    if ((fromMenu && name == "goal") || (name == "btw" && arg.isEmpty())) {
        AppTextInputDialog::Options options;
        options.title = "/" + name;
        options.placeholder = name == "goal" ? tr("目标文字、pause、resume、clear，留空查看目标") :
                              tr("输入子问题");
        bool accepted = false;
        arg = AppTextInputDialog::getText(this, options, &accepted).trimmed();
        if (!guard || !accepted || scope != identity_ || !isVisible() || (name == "btw" && arg.isEmpty())) return;
    }
    if ((name == "clear" && supported_.isEmpty()) || (name == "goal" && arg == "clear")) {
        const bool clear = name == "clear";
        if (!AppMessageDialog::confirm(this, clear ? tr("清空当前会话") : tr("清除当前目标"),
                clear ? tr("将清空当前对话的上下文和历史，本机时光胶囊保留文字，会话 ID、工作目录和磁盘文件保留。") :
                        tr("确认移除当前会话的目标？"), tr("确认"), true)) return;
        if (!guard || scope != identity_ || !isVisible()) return;
    }
    if (!handler_) return display(name, tr("当前会话不可用"));
    const auto token = serial_;
    auto reply = [guard, token, name, arg](QJsonObject result) {
        if (!guard || token != guard->serial_) return;
        ++guard->serial_;
        if (!guard->isVisible()) return;
        if (result["handled"].toBool()) return;
        guard->display(name + (arg.isEmpty() ? QString() : " " + arg), result["ok"].toBool() ? result["text"].toString() :
                       result["error"].toString(tr("未收到有效的命令结果")));
    };
    QTimer::singleShot(32000, this, [reply] { reply({{"error", tr("命令结果未确认，请先检查会话状态")}}); });
    handler_(name, arg, reply);
}

void ConnectorCommandButton::display(const QString& name, const QString& output) {
    // Commands are local transcript rows. They never enter the model input,
    // the sync outbox or another room's retained history.
    if (beforeDisplay) beforeDisplay();
    timeline_->beginBatchUpdates();
    if (name == "clear") {
        for (const auto& id : std::as_const(resultRows_)) timeline_->removeItem(id);
        resultRows_.clear();
    }
    while (resultRows_.size() >= 24) timeline_->removeItem(resultRows_.takeFirst());
    const auto stamp = QTime::currentTime().toString("HH:mm");
    for (bool outgoing : {true, false}) {
        ConversationMessageView::Presentation value;
        const auto id = "command-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        value.logicalMessageId = value.message.id = id;
        value.message.direction = outgoing ? RemoteIMMessageDirection::Outgoing : RemoteIMMessageDirection::Incoming;
        value.message.status = outgoing ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Received;
        value.message.text = outgoing ? "/" + name : output;
        value.timestamp = stamp;
        value.availableWidth = qMax(1, timeline_->viewport()->width() - 2 * ConversationMessageView::timelineHorizontalInset());
        auto* row = new ConversationMessageView(std::move(value), {}, timeline_->viewport());
        row->setObjectName(outgoing ? "connectorCommandInput" : "connectorCommandOutput");
        row->setAccessibleName(outgoing ? "/" + name : output);
        timeline_->addWidget(id, row);
        resultRows_.append(id);
    }
    timeline_->endBatchUpdates();
    timeline_->scrollToBottom();
}
