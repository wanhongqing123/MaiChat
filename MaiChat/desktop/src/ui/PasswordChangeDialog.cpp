// 文件作用：原生安全输入密码并调用普通 setter；回调只接固定状态码，不回显密码。
#include "ui/PasswordChangeDialog.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>
#include <utility>

#include "auth/DesktopAuthClient.h"
#include "ui/UiZoom.h"

PasswordChangeDialog::PasswordChangeDialog(const QString& account, Submit submit,
    std::function<void()> shown, std::function<void()> canceled, QWidget* parent)
    : QDialog(parent), submit_(std::move(submit)), shown_(std::move(shown)),
      canceled_(std::move(canceled)) {
    setObjectName(QStringLiteral("passwordChangeDialog"));
    setWindowTitle(QStringLiteral("修改登录密码"));
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowModality(Qt::WindowModal);
    const int contentWidth = UiZoom::s(360);
    auto* root = new QVBoxLayout(this);
    // 错误行显隐时按内容重新计算高度，不能挤占账号说明的换行空间。
    root->setSizeConstraint(QLayout::SetFixedSize);
    root->setContentsMargins(18, 18, 18, 18);
    auto* panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("passwordChangePanel"));
    panel->setProperty("maichatPopupSurface", true);
    panel->setProperty("maichatPopupRole", QStringLiteral("dialog"));
    root->addWidget(panel);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(28, 26, 28, 24);
    layout->setSpacing(UiZoom::s(12));
    layout->setSizeConstraint(QLayout::SetMinimumSize);
    auto* title = new QLabel(QStringLiteral("修改登录密码"), panel);
    title->setObjectName(QStringLiteral("passwordChangeTitle"));
    layout->addWidget(title);
    auto* description = new QLabel(QStringLiteral("账号：%1\n请在登录后 10 分钟内设置 6–32 位密码。\n修改后此电脑保持登录，其他设备需重新登录。")
                                       .arg(account), panel);
    description->setTextFormat(Qt::PlainText);
    description->setWordWrap(true);
    description->setFixedWidth(contentWidth);
    layout->addWidget(description);
    password_ = new QLineEdit(panel);
    confirmation_ = new QLineEdit(panel);
    password_->setObjectName(QStringLiteral("passwordChangeNew"));
    confirmation_->setObjectName(QStringLiteral("passwordChangeConfirm"));
    password_->setPlaceholderText(QStringLiteral("新密码"));
    confirmation_->setPlaceholderText(QStringLiteral("再次输入新密码"));
    for (QLineEdit* input : {password_, confirmation_}) {
        input->setEchoMode(QLineEdit::Password);
        // 提交时按码点校验，粘贴超长密码时提示错误，避免截断后误保存。
        input->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
        input->setClearButtonEnabled(false);
        layout->addWidget(input);
    }
    error_ = new QLabel(panel);
    error_->setObjectName(QStringLiteral("passwordChangeError"));
    error_->setWordWrap(true);
    error_->setFixedWidth(contentWidth);
    error_->hide();
    layout->addWidget(error_);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    cancel_ = new QPushButton(QStringLiteral("取消"), panel);
    save_ = new QPushButton(QStringLiteral("保存密码"), panel);
    cancel_->setObjectName(QStringLiteral("passwordChangeCancel"));
    save_->setObjectName(QStringLiteral("passwordChangeSave"));
    for (QPushButton* button : {cancel_, save_}) button->setMinimumSize(UiZoom::s(100), UiZoom::s(40));
    buttons->addWidget(cancel_);
    buttons->addWidget(save_);
    layout->addLayout(buttons);
    connect(cancel_, &QPushButton::clicked, this, &PasswordChangeDialog::reject);
    connect(save_, &QPushButton::clicked, this, &PasswordChangeDialog::submit);
    connect(confirmation_, &QLineEdit::returnPressed, this, &PasswordChangeDialog::submit);
    UiZoom::setStyle(this, QStringLiteral(
        "#passwordChangePanel{background:#fff;border:1px solid #dedede;border-radius:16px;}"
        "QLabel{color:#171717;}#passwordChangeTitle{font-size: @title;font-weight:600;}"
        "QLineEdit{min-height:38px;padding:0 10px;border:1px solid #dedede;border-radius:8px;background:#fafafa;}"
        "QLineEdit:focus{border:1px solid #171717;}"
        "QPushButton{border:1px solid #dedede;border-radius:8px;background:#f5f5f5;color:#171717;}"
        "#passwordChangeSave{background:#171717;color:#fff;border:0;}"
        "QPushButton:disabled{color:#a3a3a3;background:#ededed;}"
        "#passwordChangeError{color:#c62828;}"));
}

void PasswordChangeDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!notifiedShown_) {
        notifiedShown_ = true;
        if (shown_) shown_();
    }
    password_->setFocus();
}

void PasswordChangeDialog::clearFields() {
    password_->clear();
    confirmation_->clear();
}

void PasswordChangeDialog::setSubmitting(bool submitting) {
    submitting_ = submitting;
    password_->setEnabled(!submitting);
    confirmation_->setEnabled(!submitting);
    save_->setEnabled(!submitting);
    cancel_->setEnabled(!submitting);
    save_->setText(submitting ? QStringLiteral("正在保存…") : QStringLiteral("保存密码"));
}

void PasswordChangeDialog::submit() {
    if (submitting_ || finished_ || !save_->isEnabled() || !submit_) return;
    QString password = password_->text();
    if (!DesktopAuthClient::validNewPassword(password)) {
        error_->setText(QStringLiteral("密码须为 6–32 个字符。"));
        error_->show();
        return;
    }
    if (password != confirmation_->text()) {
        error_->setText(QStringLiteral("两次输入的密码不一致。"));
        error_->show();
        return;
    }
    error_->hide();
    setSubmitting(true);
    clearFields();
    QPointer<PasswordChangeDialog> self(this);
    submit_(password, [self](const QString& code) { if (self) self->finish(code); });
    password.fill(QChar(0));
    password.clear();
}

void PasswordChangeDialog::finish(const QString& code) {
    setSubmitting(false);
    if (code.isEmpty()) {
        finished_ = true;
        accept();
        return;
    }
    QString message = QStringLiteral("密码修改失败，请稍后再试。密码未保留，请重新输入。");
    if (code == QStringLiteral("reauth_required"))
        message = QStringLiteral("密码未修改。请到「我的」退出登录，\n重新登录同一账号后再修改。");
    else if (code == QStringLiteral("identity_changed"))
        message = QStringLiteral("账号已变化，请关闭后从原账号重新打开。");
    else if (code == QStringLiteral("invalid_input"))
        message = QStringLiteral("密码格式不符合要求，请重新输入。");
    else if (code == QStringLiteral("network"))
        message = QStringLiteral("网络请求未确认成功，请稍后重试。");
    error_->setText(message);
    error_->show();
    if (code == QStringLiteral("identity_changed") || code == QStringLiteral("reauth_required")) {
        // 这份表单已绑定过期的登录身份，不能让用户继续输入或按回车重复提交。
        password_->hide();
        confirmation_->hide();
        save_->setEnabled(false);
        save_->hide();
        cancel_->setText(QStringLiteral("关闭"));
        cancel_->setFocus();
        error_->parentWidget()->layout()->activate();
        layout()->activate();
    }
}

void PasswordChangeDialog::reject() {
    if (submitting_) return;
    clearFields();
    if (!finished_ && canceled_) canceled_();
    finished_ = true;
    QDialog::reject();
}

void PasswordChangeDialog::dismissForIdentityChange() {
    finished_ = true;
    submitting_ = false;
    clearFields();
    QDialog::reject();
}
