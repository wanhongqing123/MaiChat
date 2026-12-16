#include "ui/ConnectorCommandButton.h"
#include "ui/AppMessageDialog.h"
#include "ui/AppTextInputDialog.h"
#include "ui/ComposerTextEdit.h"
#include "ui/MessageContextMenu.h"
#include "ui/SlashCommandDefinitions.h"
#include "ui/UiZoom.h"
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

ConnectorCommandButton::ConnectorCommandButton(ComposerTextEdit* editor) : QPushButton(editor), editor_(editor) {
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
    editor->setCommandAction(this);
    connect(this, &QPushButton::clicked, this, &ConnectorCommandButton::menu);
}

void ConnectorCommandButton::bind(const QString& identity, Handler handler, QPushButton* settings) {
    if (identity != identity_) {
        ++serial_;
        if (result_) result_->close();
    }
    identity_ = identity;
    handler_ = std::move(handler);
    settings_ = settings;
    setVisible(!identity.isEmpty());
    editor_->positionCornerAction();
}

void ConnectorCommandButton::menu() {
    const QPointer<ConnectorCommandButton> guard(this);
    const auto scope = identity_;
    ActionPopup popup(this);
    popup.setObjectName("connectorCommandPopup");
    MessageContextMenu::applyStyle(popup);
    for (const auto& item : slashCommandDefinitions()) {
        const auto name = item.command.trimmed();
        auto* action = popup.addAction(name + "    " + item.label);
        action->setData(name.mid(1));
        action->setObjectName(item.objectName);
    }
    if (settings_) popup.addAction(tr("/permissions    操作权限"))->setData("permissions");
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
    // for a command. Only this connector's vocabulary is intercepted.
    bool known = name == "permissions";
    for (const auto& item : slashCommandDefinitions()) known |= item.command.trimmed() == "/" + name;
    if (!known) return false;
    editor_->clear();
    run(name, match.captured(2).trimmed(), false);
    return true;
}

void ConnectorCommandButton::run(const QString& name, const QString& argument, bool fromMenu) {
    const QPointer<ConnectorCommandButton> guard(this);
    const auto scope = identity_;
    if (name == "help") {
        QStringList lines;
        for (const auto& item : slashCommandDefinitions()) lines << item.command.trimmed() + "    " + item.label;
        if (settings_) lines << tr("/permissions    操作权限");
        lines << tr("\n/model 模型名 [思考强度]\n/goal 目标文字 | status | pause | resume | clear\n"
                    "/btw 子问题\n/diff [--cached]\n/clear 清空历史并保留会话 ID 和工作目录");
        return display(name, lines.join('\n'));
    }
    if ((name == "model" && argument.isEmpty() && settings_) || name == "permissions") {
        if (!settings_ || !settings_->isEnabled()) return display(name, tr("请在所属电脑的空闲会话中调整设置"));
        settings_->click();
        return;
    }
    QString arg = argument;
    if ((fromMenu && (name == "goal" || name == "model")) || (name == "btw" && arg.isEmpty())) {
        AppTextInputDialog::Options options;
        options.title = "/" + name;
        options.placeholder = name == "goal" ? tr("目标文字、pause、resume、clear，留空查看目标") :
                              name == "model" ? tr("模型名 [思考强度]，留空查看列表") : tr("输入子问题");
        bool accepted = false;
        arg = AppTextInputDialog::getText(this, options, &accepted).trimmed();
        if (!guard || !accepted || scope != identity_ || !isVisible() || (name == "btw" && arg.isEmpty())) return;
    }
    if (name == "clear" || (name == "goal" && arg == "clear")) {
        const bool clear = name == "clear";
        if (!AppMessageDialog::confirm(this, clear ? tr("清空当前会话") : tr("清除当前目标"),
                clear ? tr("将清空当前对话的上下文和历史，保留会话 ID、工作目录和磁盘文件。") :
                        tr("确认移除当前会话的目标？"), tr("确认"), true)) return;
        if (!guard || scope != identity_ || !isVisible()) return;
    }
    if (!handler_) return display(name, tr("连接器不可用"));
    const auto token = ++serial_;
    auto reply = [guard, token, name](QJsonObject result) {
        if (!guard || token != guard->serial_) return;
        ++guard->serial_;
        if (!guard->isVisible()) return;
        guard->display(name, result["ok"].toBool() ? result["text"].toString() :
                       result["error"].toString(tr("未收到有效的命令结果")));
    };
    QTimer::singleShot(32000, this, [reply] { reply({{"error", tr("命令结果未确认，请先检查会话状态")}}); });
    handler_(name, arg, reply);
}

void ConnectorCommandButton::display(const QString& name, const QString& output) {
    if (result_) result_->close();
    auto* dialog = new QDialog(editor_);
    result_ = dialog;
    dialog->setObjectName("connectorCommandResult");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("/" + name);
    auto* column = new QVBoxLayout(dialog);
    auto* body = new QPlainTextEdit(dialog);
    body->setReadOnly(true);
    body->setPlainText(output);
    body->setObjectName("connectorCommandOutput");
    column->addWidget(body);
    auto* close = new QPushButton(tr("关闭"), dialog);
    connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
    column->addWidget(close, 0, Qt::AlignRight);
    dialog->resize(UiZoom::s(name == "diff" ? 700 : 460), UiZoom::s(qBound(165, 126 + output.count('\n') * 25, 490)));
    dialog->show();
}
