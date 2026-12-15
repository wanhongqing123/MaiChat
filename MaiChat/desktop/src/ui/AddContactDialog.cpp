// 文件作用：桌面端共用界面；AddContactDialog 负责对话框呈现、确认交互和结果回传，本文件给出其实现。
// 主要入口：userId、setUserId、buildUi、applyStyle。
// 实现边界：与 AddContactDialog 的公开声明配套，调用方通过相应接口进入。
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include "ui/DesktopRasterImage.h"
#include "ui/AddContactDialog.h"
#include "ui/FriendQrDecoder.h"

#include <QFileDialog>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QVBoxLayout>

namespace {

QLabel* makeLabel(const QString& text, const QString& objectName, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(objectName);
    return label;
}

}  // namespace

AddContactDialog::AddContactDialog(QWidget* parent) : QDialog(parent) {
    buildUi();
    applyStyle();
    updateConfirmButton();
}

QString AddContactDialog::userId() const {
    return userIdInput_->text().trimmed();
}

void AddContactDialog::setUserId(const QString& userId) {
    userIdInput_->setText(userId.trimmed());
    updateConfirmButton();
}

void AddContactDialog::setOwnQr(const QString& userId, const QByteArray& png,
                                const QString& error) {
    const auto decoded = desktopReadRasterBytes(png);
    const QPixmap image = QPixmap::fromImage(decoded.image);
    if (!error.isEmpty() || decoded.info.format != MAI_IMAGE_FORMAT_PNG ||
        image.isNull() || userId.isEmpty()) {
        showQrButton_->setText(error.isEmpty() ? QStringLiteral("二维码暂不可用") : error);
        showQrButton_->setEnabled(false);
        return;
    }
    qrLabel_->setPixmap(image.scaled(qrLabel_->size(), Qt::KeepAspectRatio,
                                    Qt::FastTransformation));
    ownAccountLabel_->setText(QStringLiteral("我的账号 ID：%1").arg(userId));
    showQrButton_->setText(QStringLiteral("我的好友二维码"));
    showQrButton_->setEnabled(true);
}

// 作用：建立对话框或会话卡片的控件层级及信号连接。
void AddContactDialog::buildUi() {
    setObjectName(QStringLiteral("addContactDialog"));
    setWindowTitle(QStringLiteral("添加联系人"));
    setModal(true);
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFixedSize(520, 375);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(18, 18, 18, 18);
    rootLayout->setSpacing(0);

    auto* panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("addContactPanel"));
    panel->setProperty("maichatPopupSurface", true);
    panel->setProperty("maichatPopupRole", QStringLiteral("dialog"));
    auto* shadow = new QGraphicsDropShadowEffect(panel);
    shadow->setBlurRadius(32);
    shadow->setOffset(0, 12);
    shadow->setColor(QColor(23, 23, 23, 38));
    panel->setGraphicsEffect(shadow);

    auto* panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(26, 24, 26, 22);
    panelLayout->setSpacing(0);

    auto* title = makeLabel(QStringLiteral("添加联系人"), QStringLiteral("addContactTitle"), panel);
    auto* subtitle = makeLabel(QStringLiteral("成为好友后，双方都能查看和操作彼此的已同步会话，包括审批、修改权限和删除会话。"),
                               QStringLiteral("addContactSubtitle"), panel);
    panelLayout->addWidget(title);
    panelLayout->addSpacing(8);
    subtitle->setWordWrap(true);
    panelLayout->addWidget(subtitle);
    panelLayout->addSpacing(22);

    auto* fieldLabel = makeLabel(QStringLiteral("手机号或账号 ID"),
                                 QStringLiteral("addContactFieldLabel"), panel);
    userIdInput_ = new QLineEdit(panel);
    userIdInput_->setObjectName(QStringLiteral("contactUserIdInput"));
    userIdInput_->setPlaceholderText(QStringLiteral("输入手机号或账号 ID"));
    userIdInput_->setClearButtonEnabled(true);

    panelLayout->addWidget(fieldLabel);
    panelLayout->addSpacing(10);
    panelLayout->addWidget(userIdInput_);
    panelLayout->addSpacing(10);
    showQrButton_ = new QPushButton(QStringLiteral("正在获取我的二维码…"), panel);
    showQrButton_->setObjectName(QStringLiteral("showOwnFriendQrButton"));
    showQrButton_->setEnabled(false);
    scanQrButton_ = new QPushButton(QStringLiteral("从图片扫码"), panel);
    scanQrButton_->setObjectName(QStringLiteral("scanFriendQrButton"));
    auto* qrActions = new QHBoxLayout();
    qrActions->setContentsMargins(0, 0, 0, 0);
    qrActions->addWidget(showQrButton_);
    qrActions->addWidget(scanQrButton_);
    panelLayout->addLayout(qrActions);
    scanStatusLabel_ = makeLabel({}, QStringLiteral("scanFriendQrStatus"), panel);
    scanStatusLabel_->hide();
    panelLayout->addWidget(scanStatusLabel_);
    qrLabel_ = makeLabel({}, QStringLiteral("ownFriendQr"), panel);
    qrLabel_->setFixedSize(220, 220);
    qrLabel_->setAlignment(Qt::AlignCenter);
    qrLabel_->hide();
    panelLayout->addWidget(qrLabel_, 0, Qt::AlignHCenter);
    ownAccountLabel_ = makeLabel({}, QStringLiteral("ownFriendAccount"), panel);
    ownAccountLabel_->setAlignment(Qt::AlignCenter);
    ownAccountLabel_->hide();
    panelLayout->addWidget(ownAccountLabel_);
    connect(showQrButton_, &QPushButton::clicked, this, [this] {
        qrVisible_ = !qrVisible_;
        qrLabel_->setVisible(qrVisible_);
        ownAccountLabel_->setVisible(qrVisible_);
        setFixedSize(520, qrVisible_ ? 625 : 375);
    });
    connect(scanQrButton_, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择好友二维码图片"), {},
            QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp)"));
        if (path.isEmpty()) return;
        MaiImageReadOptions options{};
        options.max_source_width = options.max_source_height = 4096;
        const auto decoded = desktopReadRasterFile(path, options);
        if (decoded.image.isNull()) {
            scanStatusLabel_->setText(QStringLiteral("图片太大或无法读取"));
            scanStatusLabel_->show();
            return;
        }
        const QString accountId = maiChatAccountIdFromQrImage(decoded.image);
        if (accountId.isEmpty()) {
            scanStatusLabel_->setText(QStringLiteral("没有识别到 MaiChat 好友二维码"));
        } else {
            setUserId(accountId);
            scanStatusLabel_->setText(QStringLiteral("已识别好友账号，请确认后发送申请"));
        }
        scanStatusLabel_->show();
    });
    panelLayout->addSpacing(14);

    auto* actionLayout = new QHBoxLayout();
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(10);
    actionLayout->addStretch(1);

    auto* cancelButton = new QPushButton(QStringLiteral("取消"), panel);
    cancelButton->setObjectName(QStringLiteral("addContactCancelButton"));
    cancelButton->setCursor(Qt::PointingHandCursor);
    confirmButton_ = new QPushButton(QStringLiteral("发送申请"), panel);
    confirmButton_->setObjectName(QStringLiteral("addContactConfirmButton"));
    confirmButton_->setCursor(Qt::PointingHandCursor);

    actionLayout->addWidget(cancelButton);
    actionLayout->addWidget(confirmButton_);
    panelLayout->addLayout(actionLayout);
    rootLayout->addWidget(panel);

    connect(userIdInput_, &QLineEdit::textChanged, this, [this] { updateConfirmButton(); });
    connect(cancelButton, &QPushButton::clicked, this, [this] { reject(); });
    connect(confirmButton_, &QPushButton::clicked, this, [this] {
        if (!userId().isEmpty()) accept();
    });
}

// 作用：应用页面现有的颜色、字号、间距和控件外观。
void AddContactDialog::applyStyle() {
    UiZoom::setStyle(this, QStringLiteral(R"(
        QDialog#addContactDialog {
            background: transparent;
        }
        #addContactPanel {
            background: #ffffff;
            border: 1px solid #dedede;
            border-radius: 18px;
        }
        #addContactTitle {
            color: #171717;
            font-size: @heading1;
            font-weight: 700;
            background: transparent;
        }
        #addContactSubtitle {
            color: #737373;
            font-size: @detail;
            font-weight: 700;
            background: transparent;
        }
        #addContactFieldLabel {
            color: #171717;
            font-size: @body;
            font-weight: 700;
            background: transparent;
        }
        #contactUserIdInput {
            min-height: 48px;
            border: 1px solid #dedede;
            border-radius: 10px;
            background: #ffffff;
            color: #171717;
            padding: 0 14px;
            font-size: @body;
        }
        #contactUserIdInput:focus {
            border-color: #171717;
            background: #ffffff;
        }
        #showOwnFriendQrButton, #scanFriendQrButton {
            color: #171717;
            background: transparent;
            border: 0;
            text-align: left;
            font-size: @detail;
        }
        #showOwnFriendQrButton:disabled { color: #a3a3a3; }
        #scanFriendQrStatus { color: #737373; font-size: @metadata; }
        #ownFriendQr { background: #ffffff; border: 0; }
        #ownFriendAccount { color: #737373; font-size: @detail; }
        #addContactCancelButton,
        #addContactConfirmButton {
            min-width: 96px;
            min-height: 40px;
            border-radius: 10px;
            font-size: @detail;
            font-weight: 700;
        }
        #addContactCancelButton {
            color: #737373;
            background: #fafafa;
            border: 1px solid #dedede;
        }
        #addContactCancelButton:hover {
            background: #f5f5f5;
        }
    )"));
}

void AddContactDialog::updateConfirmButton() {
    const bool canSubmit = !userId().isEmpty();
    confirmButton_->setEnabled(canSubmit);
    UiPalette::setStyleSheet(confirmButton_,
        canSubmit ? QStringLiteral("#addContactConfirmButton { background: #171717; border: 0; color: #ffffff; } "
                                   "#addContactConfirmButton:hover { background: #171717; }")
                  : QStringLiteral("#addContactConfirmButton { background: #d4d4d4; border: 0; color: #f0f0f0; }"));
}
