// 文件作用：桌面端共用界面；SharingIndicatorBar 负责共享状态提示和用户操作反馈，本文件给出其实现。
// 主要入口：startSharing、stopSharing、currentText、refreshText。
// 直接依赖：ui/UiZoom.h；实现与这些接口协作。
#include "ui/SharingIndicatorBar.h"

#include <QHBoxLayout>

#include "ui/UiZoom.h"

namespace {

QString formatElapsed(qint64 milliseconds) {
    const qint64 totalSeconds = qMax<qint64>(0, milliseconds / 1000);
    const qint64 minutes = totalSeconds / 60;
    const qint64 seconds = totalSeconds % 60;
    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

}  // namespace

SharingIndicatorBar::SharingIndicatorBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("sharingIndicatorBar"));
    // QWidget 子类默认不绘制样式表背景（只有 QFrame 等内建类会）。不开这个属性，
    // 红底不会被画出来，白字落在白底上 = 指示条肉眼不可见。
    setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(20, 8, 16, 8);
    layout->setSpacing(12);

    textLabel_ = new QLabel(this);
    textLabel_->setObjectName(QStringLiteral("sharingIndicatorText"));

    stopButton_ = new QPushButton(QStringLiteral("停止共享"), this);
    stopButton_->setObjectName(QStringLiteral("sharingIndicatorStop"));
    stopButton_->setCursor(Qt::PointingHandCursor);

    layout->addWidget(textLabel_, 1);
    // 用户在共享期间仍能停止共享；仅本地点击可以打开系统授权页。
    permissionButton_ = new QPushButton(QStringLiteral("仅可观看 · 去授权"), this);
    permissionButton_->setObjectName(QStringLiteral("sharingIndicatorPermission"));
    permissionButton_->setCursor(Qt::PointingHandCursor);
    permissionButton_->setToolTip(accessibilityHelp());
    permissionButton_->setAccessibleDescription(accessibilityHelp());
    permissionButton_->hide();
    connect(permissionButton_, &QPushButton::clicked, this,
            &SharingIndicatorBar::accessibilitySettingsRequested);
    layout->addWidget(permissionButton_);
    layout->addWidget(stopButton_);

    applyStyle();
    setVisible(false);

    tickTimer_ = new QTimer(this);
    tickTimer_->setInterval(1000);
    connect(tickTimer_, &QTimer::timeout, this, &SharingIndicatorBar::refreshText);
    connect(stopButton_, &QPushButton::clicked, this, &SharingIndicatorBar::stopRequested);
}

void SharingIndicatorBar::startSharing(const QString& peerUserId) {
    peerUserId_ = peerUserId;
    elapsed_.start();
    refreshText();
    setVisible(true);
    tickTimer_->start();
}

void SharingIndicatorBar::stopSharing() {
    tickTimer_->stop();
    setAccessibilityRequired(false);
    setVisible(false);
    peerUserId_.clear();
}

QString SharingIndicatorBar::accessibilityHelp() {
    // 系统可能仍显示旧构建的已授权条目，但当前进程并未获得授权。
    return QStringLiteral("在「设备控制和数据访问」（旧版为「辅助功能」）中开启 MaiChat。"
                          "若开关已打开仍无法控制，请用「−」移除旧条目，再用「＋」添加当前的 MaiChat.app。");
}

void SharingIndicatorBar::setAccessibilityRequired(bool required) {
    permissionButton_->setVisible(required);
}

QString SharingIndicatorBar::currentText() const {
    return textLabel_->text();
}

void SharingIndicatorBar::refreshText() {
    textLabel_->setText(QStringLiteral("● 正在共享屏幕给 %1 · %2")
                            .arg(peerUserId_, formatElapsed(elapsed_.elapsed())));
}

void SharingIndicatorBar::applyStyle() {
    // 红底白字：与应用其余部分的蓝色体系形成强对比，避免被当成普通提示忽略。
    UiZoom::setStyle(this, QStringLiteral(R"(
        #sharingIndicatorBar {
            background: #c62828;
        }
        #sharingIndicatorText {
            color: #ffffff;
            font-size: @detail;
            font-weight: 700;
            background: transparent;
        }
        #sharingIndicatorPermission, #sharingIndicatorStop {
            background: rgba(255, 255, 255, 0.18);
            border: 1px solid rgba(255, 255, 255, 0.45);
            border-radius: 8px;
            color: #ffffff;
            font-size: @metadata;
            font-weight: 700;
            padding: 5px 14px;
        }
        #sharingIndicatorPermission:hover, #sharingIndicatorStop:hover {
            background: rgba(255, 255, 255, 0.32);
        }
    )"));
}
