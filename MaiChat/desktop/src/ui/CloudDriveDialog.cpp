#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include "ui/DesktopRasterImage.h"
#include "ui/CloudDriveDialog.h"
#include <cerrno>
#include "ui/DesktopCloudDriveThumbnail.h"

#include "MaiCloudDriveClient.h"
#include "MaiCloudVod.h"
#include "MaiCurlDownload.h"
#include "ui/AppMessageDialog.h"
#include "ui/ImagePreviewDialog.h"
#include "ui/DesktopCloudVod.h"

#include <QCloseEvent>
#include <QColorSpace>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonDocument>
#include <QLabel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPalette>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPixmap>
#include <QResource>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSet>
#include <QStandardPaths>
#include <QStyle>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>


static QByteArray cloudDriveTrustedRoots(const DesktopVideoCircleAccess& access) {
    if (!access.caPem.isEmpty()) return access.caPem;
    Q_INIT_RESOURCE(AuthCertificates);
    QFile certificates(QStringLiteral(":/maichat/auth/cacert.pem"));
    return certificates.open(QIODevice::ReadOnly) ? certificates.readAll() : QByteArray();
}

namespace {

constexpr quint64 kMaxThumbnailBytes = 5'000'000ULL;

// 文件行负责双击和键盘打开；子按钮继续独立处理下载、删除，避免单击误开媒体。
class CloudMediaRow final : public QFrame {
public:
    CloudMediaRow(std::function<void()> open, QWidget* parent)
        : QFrame(parent), open_(std::move(open)) {
        setFocusPolicy(Qt::StrongFocus);
    }

protected:
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            event->accept();
            open_();
        } else {
            QFrame::mouseDoubleClickEvent(event);
        }
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            event->accept();
            open_();
        } else {
            QFrame::keyPressEvent(event);
        }
    }

private:
    std::function<void()> open_;
};

// 沿用桌面 Tabler 的 24px 线条网格，避免平台图标把下载画成软盘、删除画成浅色表情。
QIcon cloudActionIcon(QStyle::StandardPixmap action) {
    QPixmap pixels(48, 48);
    pixels.setDevicePixelRatio(2);
    pixels.fill(Qt::transparent);
    QPainter painter(&pixels);
    painter.setRenderHint(QPainter::Antialiasing);
    // Cloud actions use their dedicated sky role; delete remains destructive.
    const QColor ink = action == QStyle::SP_TrashIcon ? UiPalette::danger()
        : QColor(QString::fromLatin1(TypographyTokens::kCloudActionColor));
    painter.setPen(QPen(ink, 1.8, Qt::SolidLine,
                        Qt::RoundCap, Qt::RoundJoin));
    QPainterPath path;
    if (action == QStyle::SP_TrashIcon) {
        path.moveTo(4, 6); path.lineTo(20, 6);
        path.moveTo(8, 6); path.lineTo(8, 3); path.lineTo(16, 3); path.lineTo(16, 6);
        path.moveTo(6, 6); path.lineTo(7, 21); path.lineTo(17, 21); path.lineTo(18, 6);
        path.moveTo(10, 10); path.lineTo(10, 17);
        path.moveTo(14, 10); path.lineTo(14, 17);
    } else if (action == QStyle::SP_DialogSaveButton) {
        path.moveTo(12, 3); path.lineTo(12, 16);
        path.moveTo(7, 11); path.lineTo(12, 16); path.lineTo(17, 11);
        path.moveTo(4, 16); path.lineTo(4, 21); path.lineTo(20, 21); path.lineTo(20, 16);
    } else if (action == QStyle::SP_ArrowUp) {
        path.moveTo(6, 11); path.lineTo(12, 5); path.lineTo(18, 11);
        path.moveTo(12, 5); path.lineTo(12, 20);
    } else if (action == QStyle::SP_BrowserReload) {
        painter.drawArc(QRectF(4, 4, 16, 16), 40 * 16, 280 * 16);
        path.moveTo(19, 4); path.lineTo(19, 10); path.lineTo(13, 10);
    } else {
        path.moveTo(3, 7); path.lineTo(3, 4); path.lineTo(9, 4); path.lineTo(12, 7);
        path.lineTo(21, 7); path.lineTo(21, 20); path.lineTo(3, 20); path.closeSubpath();
    }
    painter.drawPath(path);
    return QIcon(pixels);
}

// 图标保留明确的悬停和无障碍名称，文件列表不再重复铺满操作文字。
void iconAction(QPushButton* button, QStyle::StandardPixmap icon, const QString& name) {
    button->setText({});
    button->setIcon(cloudActionIcon(icon));
    button->setIconSize(QSize(20, 20));
    UiPalette::setStyleSheet(button, QStringLiteral("padding:0;"));
    button->setToolTip(name);
    button->setAccessibleName(name);
    button->setFixedSize(34, 34);
}

QString errorText(int status, long http) {
    if (http == 401) return QStringLiteral("登录已过期，请重新登录。");
    if (http == 404 || http == 503) return QStringLiteral("云盘暂不可用，请稍后重试。");
    if (http == 413) return QStringLiteral("文件超出当前上传限制或账号可用空间不足。");
    if (http == 429) return QStringLiteral("未完成的上传太多，请稍后重试或放弃旧任务。");
    if (http == 410) return QStringLiteral("上传会话已过期，请重新上传。");
    if (http == 409) return QStringLiteral("操作未完成：可能存在同名文件夹，或文件夹还包含文件。请刷新后重试。");
    if (http == 400) return QStringLiteral("名称或目标位置无效，请检查后重试。");
    if (status == MAI_CLOUD_DRIVE_CHECKPOINT_MISMATCH)
        return QStringLiteral("所选文件与原上传任务不一致，请选择原文件。");
    if (status == MAI_CLOUD_DRIVE_PART_MISMATCH)
        return QStringLiteral("云端分片状态异常，请稍后重试。");
    if (status == MAI_CLOUD_DRIVE_CANCELED) return QStringLiteral("已暂停，可稍后继续。");
    if (status == MAI_CLOUD_DRIVE_FILE_ERROR) return QStringLiteral("文件无法读取，请检查文件位置。");
    if (status == MAI_CLOUD_DRIVE_NETWORK_ERROR) return QStringLiteral("网络连接失败，上传进度已保留。");
    return QStringLiteral("操作失败，请稍后重试。");
}

QString humanSize(quint64 bytes) {
    if (bytes >= 1'000'000'000ULL)
        return QStringLiteral("%1 GB").arg(double(bytes) / 1'000'000'000.0, 0, 'f', 2);
    if (bytes >= 1'000'000ULL)
        return QStringLiteral("%1 MB").arg(double(bytes) / 1'000'000.0, 0, 'f', 1);
    return QStringLiteral("%1 KB").arg(double(bytes) / 1000.0, 0, 'f', 1);
}

QString accountDirectory(const QString& account) {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty() || account.isEmpty()) return {};
    const QString key = QString::fromLatin1(QCryptographicHash::hash(
        account.toUtf8(), QCryptographicHash::Sha256).toHex());
    const QString dir = QDir(base).filePath(QStringLiteral("CloudDrive/") + key);
    return QDir().mkpath(dir) ? dir : QString();
}

void clearRows(QVBoxLayout* rows) {
    while (QLayoutItem* item = rows->takeAt(0)) {
        if (item->widget()) {
            item->widget()->hide();
            item->widget()->deleteLater();
        }
        delete item;
    }
}

QScrollArea* makeScroll(QVBoxLayout** rows, QWidget* parent) {
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    UiPalette::setStyleSheet(scroll, QStringLiteral("QScrollArea{background:#fff;border:0;}"));
    auto* content = new QWidget(scroll);
    QPalette surface = content->palette();
    surface.setColor(QPalette::Window, Qt::white);
    content->setPalette(surface);
    content->setAutoFillBackground(true);
    *rows = new QVBoxLayout(content);
    (*rows)->setContentsMargins(0, 0, 0, 0);
    (*rows)->setSpacing(8);
    (*rows)->setAlignment(Qt::AlignTop);
    scroll->setWidget(content);
    return scroll;
}

QImage decodeCloudImage(const QString& path, int maxWidth, int maxHeight) {
    MaiImageReadOptions options{};
    options.max_output_width = maxWidth;
    options.max_output_height = maxHeight;
    return desktopReadRasterFile(path, options).image;
}

MaiDownloadResult downloadCloudFile(const DesktopVideoCircleAccess& access,
                                    const QString& url, const QString& path,
                                    quint64 maxBytes, int timeoutMs,
                                    const MaiDownloadCancel* cancel) {
    const QByteArray address = url.toUtf8();
    const QByteArray target = path.toUtf8();
    const QByteArray proxy = access.proxyUrl.toUtf8();
    const QByteArray roots = cloudDriveTrustedRoots(access);
    MaiDownloadOptions options{};
    options.url_utf8 = address.constData();
    options.target_path_utf8 = target.constData();
    options.max_bytes = maxBytes;
    options.transfer_timeout_ms = timeoutMs;
    options.ca_pem = roots.isEmpty() ? nullptr : roots.constData();
    options.ca_pem_length = size_t(roots.size());
    options.proxy_url_utf8 = access.proxyUrl.isNull() ? nullptr : proxy.constData();
    MaiDownloadResult result{};
    mai_download_file(&options, cancel, &result);
    return result;
}

} // namespace

struct CloudDriveDialog::Reply {
    int status = MAI_CLOUD_DRIVE_INVALID_ARGUMENT;
    long http = 0;
    QJsonObject body;
    QString error;
    QString notice;
    bool uploadedInRoot = false;
    DesktopCloudVod vod;
    bool ok() const { return status == MAI_CLOUD_DRIVE_OK && http >= 200 && http < 300; }
};

struct CloudDriveDialog::ImageReply {
    Reply reply;
    QImage image;
};

CloudDriveDialog::Reply CloudDriveDialog::request(const DesktopVideoCircleAccess& access,
    int action, const QJsonObject& payload, const MaiCloudDriveCancel* cancel) {
    Reply reply;
    if (!access.isValid()) { reply.error = QStringLiteral("请先登录 MaiChat。"); return reply; }
    const QByteArray base = access.authBaseUrl.toUtf8();
    const QByteArray token = access.accountToken.toUtf8();
    const QByteArray proxy = access.proxyUrl.toUtf8();
    const QByteArray host = access.signedUploadHostSuffix.toUtf8();
    const QByteArray roots = cloudDriveTrustedRoots(access);
    const QByteArray json = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    MaiCloudDriveOptions options{};
    options.auth_base_url_utf8 = base.constData();
    options.account_token_utf8 = token.constData();
    options.ca_pem = roots.isEmpty() ? nullptr : roots.constData();
    options.ca_pem_length = size_t(roots.size());
    options.proxy_url_utf8 = access.proxyUrl.isNull() ? nullptr : proxy.constData();
    options.signed_upload_host_suffix_utf8 = host.isEmpty() ? nullptr : host.constData();
    MaiCloudDriveResult result{};
    mai_cloud_drive_request(&options, MaiCloudDriveAction(action), json.constData(), cancel, &result);
    reply.status = result.status;
    reply.http = result.http_status;
    if (result.response_json_utf8)
        reply.body = QJsonDocument::fromJson(QByteArray(result.response_json_utf8,
            int(result.response_bytes))).object();
    if (!reply.ok()) reply.error = errorText(reply.status, reply.http);
    mai_cloud_drive_result_free(&result);
    return reply;
}

int CloudDriveDialog::availability(const DesktopVideoCircleAccess& access) {
    const Reply reply = request(access, MAI_CLOUD_DRIVE_LIST_VIDEOS, {}, nullptr);
    if (reply.ok()) return 1;
    if (reply.http == 404 || reply.http == 503) return 0;
    return -1;
}

CloudDriveDialog::CloudDriveDialog(AccessProvider access, AccountIdProvider accountId,
    PlayCallback play, QWidget* parent, RelocateSelector relocate, bool embedded)
    : QWidget(parent), accessProvider_(std::move(access)),
      accountIdProvider_(std::move(accountId)), play_(std::move(play)),
      relocate_(std::move(relocate)), embedded_(embedded) {
    setObjectName(QStringLiteral("cloudDriveDialog"));
    setProperty("maichatPopupSurface", !embedded_);
    setProperty("maichatPopupRole", QStringLiteral("dialog"));
    if (embedded_) setWindowFlags(Qt::Widget);
    setWindowTitle(QStringLiteral("我的云盘"));
    resize(740, 640);
    setMinimumSize(540, 450);
    UiZoom::setStyle(this, QStringLiteral(
        "QWidget#cloudDriveDialog{background:#fff;color:#171717;}"
        "QPushButton{padding:7px 12px;border:0;border-radius:8px;background:#f0f0f0;color:#171717;}"
        "QPushButton:hover{background:#ededed;}"
        "QPushButton:disabled{background:#f5f5f5;color:#a3a3a3;}"
        "QProgressBar{border:0;border-radius:5px;background:#ededed;height:10px;}"
        "QProgressBar::chunk{border-radius:5px;background:#171717;}"
        "QProgressBar#cloudDriveQuotaBar::chunk{background:%1;}")
        .arg(QString::fromLatin1(TypographyTokens::kCloudProgressColor)));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 18);
    root->setSpacing(12);
    auto* header = new QHBoxLayout;
    auto* heading = new QLabel(QStringLiteral("我的云盘"), this);
    UiZoom::setStyle(heading, QStringLiteral("font-size: @title;font-weight:700;"));
    header->addWidget(heading);
    // 新增文件由创作中心发起，云盘仍负责浏览和管理已有传输。
    auto* hint = new QLabel(QStringLiteral("请通过创作中心上传文件"), this);
    hint->setObjectName(QStringLiteral("cloudDriveUploadHint"));
    hint->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    // 让提示直接占用标题右侧的剩余宽度，避免分数缩放下按换行宽度分配后孤字落行。
    hint->setWordWrap(false);
    hint->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    UiZoom::setStyle(hint, QStringLiteral("font-size: @detail;color:#737373;"));
    header->addWidget(hint, 1);
    auto* close = new QPushButton(QStringLiteral("关闭"), this);
    connect(close, &QPushButton::clicked, this, &QWidget::close);
    if (embedded_) close->hide();
    else header->addWidget(close);
    root->addLayout(header);

    auto* quotaCard = new QFrame(this);
    quotaCard->setObjectName(QStringLiteral("cloudDriveQuotaCard"));
    auto* quotaLayout = new QVBoxLayout(quotaCard);
    quotaLayout->setContentsMargins(0, 0, 0, 0);
    quotaLayout->setSpacing(5);
    auto* quotaHeading = new QHBoxLayout;
    quotaHeading->addStretch();
    quota_ = new QLabel(QStringLiteral("正在读取空间…"), quotaCard);
    quota_->setObjectName(QStringLiteral("cloudDriveQuota"));
    UiPalette::setStyleSheet(quota_, QStringLiteral("color:#404040;font-weight:600;"));
    quotaHeading->addWidget(quota_);
    quotaLayout->addLayout(quotaHeading);
    quotaBar_ = new QProgressBar(quotaCard);
    quotaBar_->setObjectName(QStringLiteral("cloudDriveQuotaBar"));
    quotaBar_->setRange(0, 1000);
    quotaBar_->setValue(0);
    quotaBar_->setTextVisible(false);
    quotaBar_->setFixedHeight(8);
    quotaLayout->addWidget(quotaBar_);
    // 空间仅保留用量和进度；大小限制由具体上传错误说明，不占常驻说明卡。
    root->addWidget(quotaCard);
    uploadScroll_ = makeScroll(&uploadRows_, this);
    // 待续传仅在有真实任务时占位；空区域不再把文件列表向下推，也无需重复分区标题。
    uploadScroll_->hide();
    root->addWidget(uploadScroll_);
    auto* navigation = new QHBoxLayout;
    navigation->setSpacing(6);
    rootFolderButton_ = new QPushButton(QStringLiteral("根目录"), this);
    rootFolderButton_->setObjectName(QStringLiteral("cloudDriveRootFolder"));
    iconAction(rootFolderButton_, QStyle::SP_DirHomeIcon, QStringLiteral("根目录"));
    connect(rootFolderButton_, &QPushButton::clicked, this, [this] { navigateToFolder({}); });
    navigation->addWidget(rootFolderButton_);
    parentFolderButton_ = new QPushButton(QStringLiteral("上一级"), this);
    parentFolderButton_->setObjectName(QStringLiteral("cloudDriveParentFolder"));
    iconAction(parentFolderButton_, QStyle::SP_ArrowUp, QStringLiteral("上一级"));
    connect(parentFolderButton_, &QPushButton::clicked, this, [this] {
        for (const auto& value : folders_) {
            const QJsonObject folder = value.toObject();
            if (folder.value(QStringLiteral("id")).toString() == currentFolderId_) {
                navigateToFolder(folder.value(QStringLiteral("parent_id")).toString());
                return;
            }
        }
        navigateToFolder({});
    });
    navigation->addWidget(parentFolderButton_);
    folderPath_ = new QLabel(QStringLiteral("我的云盘"), this);
    folderPath_->setObjectName(QStringLiteral("cloudDriveFolderPath"));
    folderPath_->setWordWrap(true);
    folderPath_->setMinimumWidth(0);
    navigation->addWidget(folderPath_, 1);
    refreshButton_ = new QPushButton(QStringLiteral("刷新"), this);
    refreshButton_->setObjectName(QStringLiteral("cloudDriveRefresh"));
    iconAction(refreshButton_, QStyle::SP_BrowserReload, QStringLiteral("刷新"));
    connect(refreshButton_, &QPushButton::clicked, this, [this] { refresh(); });
    navigation->addWidget(refreshButton_);
    root->addLayout(navigation);
    root->addWidget(makeScroll(&videoRows_, this), 1);
    moreButton_ = new QPushButton(QStringLiteral("加载更多"), this);
    moreButton_->setObjectName(QStringLiteral("cloudDriveMore"));
    connect(moreButton_, &QPushButton::clicked, this, [this] { refresh(true); });
    root->addWidget(moreButton_, 0, Qt::AlignHCenter);
    // 列表只保留内容；请求继续由取消句柄管理，不再放进度条、状态文字或通用暂停按钮。
}

CloudDriveDialog::~CloudDriveDialog() { cancelPending(); }

void CloudDriveDialog::setErrorHandler(std::function<void(const QString&)> handler) {
    errorHandler_ = std::move(handler);
}

bool CloudDriveDialog::sameAccount() const {
    return !openedAccountId_.isEmpty() && accountIdProvider_ && accessProvider_ &&
           accountIdProvider_() == openedAccountId_ &&
           accessProvider_().accountId == openedAccountId_;
}

void CloudDriveDialog::openDrive(const QString& suggestedVideo) {
    const DesktopVideoCircleAccess access = accessProvider_ ? accessProvider_() :
        DesktopVideoCircleAccess{};
    const QString currentAccount = accountIdProvider_ ? accountIdProvider_() : QString();
    if (!access.isValid() || currentAccount.isEmpty() || access.accountId != currentAccount) {
        cancelPending();
        resetThumbnails();
        ++generation_;
        requestCancel_.reset();
        downloadCancel_.reset();
        vodCancel_.reset();
        openedAccountId_.clear();
        nextCursor_.clear();
        currentFolderId_.clear();
        folders_ = {};
        refreshNotice_.clear();
        updateFolderNavigation();
        clearRows(videoRows_);
        renderCheckpoints({});
        setBusy(false);
        quota_->setText(QStringLiteral("未连接"));
        quotaBar_->setValue(0);
        setStatus(QStringLiteral("请先登录 MaiChat。"), true);
        show();
        return;
    }
    if (openedAccountId_ != currentAccount) {
        cancelPending();
        resetThumbnails();
        ++generation_;
        requestCancel_.reset();
        downloadCancel_.reset();
        setBusy(false);
        openedAccountId_ = currentAccount;
        nextCursor_.clear();
        currentFolderId_.clear();
        folders_ = {};
        refreshNotice_.clear();
        updateFolderNavigation();
        quota_->setText(QStringLiteral("正在读取空间…"));
        quotaBar_->setValue(0);
        clearRows(videoRows_);
        renderCheckpoints({});
    }
    show();
    if (!embedded_) {
        raise();
        activateWindow();
    }
    refreshCheckpoints();
    if (suggestedVideo.isEmpty()) refresh();
    else {
        auto* retry = new QTimer(this);
        retry->setInterval(50);
        connect(retry, &QTimer::timeout, this, [this, retry, suggestedVideo, currentAccount] {
            if (!isVisible() || openedAccountId_ != currentAccount) {
                retry->stop(); retry->deleteLater(); return;
            }
            if (busy_) return;
            retry->stop(); retry->deleteLater();
            startUpload(suggestedVideo);
        });
        retry->start();
    }
}

void CloudDriveDialog::cancelPending() {
    if (requestCancel_) mai_cloud_drive_cancel_request(requestCancel_.get());
    if (downloadCancel_) mai_download_cancel_request(downloadCancel_.get());
    if (vodCancel_) mai_cloud_vod_cancel_request(vodCancel_.get());
    if (thumbnailRequestCancel_)
        mai_cloud_drive_cancel_request(thumbnailRequestCancel_.get());
    if (thumbnailDownloadCancel_)
        mai_download_cancel_request(thumbnailDownloadCancel_.get());
    if (busy_) setStatus(vodCancel_ ? QStringLiteral("正在停止点播…") :
                         QStringLiteral("正在暂停，已确认的分片会保留…"));
}

void CloudDriveDialog::closeEvent(QCloseEvent* event) {
    cancelPending();
    QWidget::closeEvent(event);
}

void CloudDriveDialog::setStatus(const QString& message, bool error) {
    setProperty("cloudDriveError", error ? message : QString());
    if (error && !message.isEmpty() && errorHandler_) errorHandler_(message);
}

void CloudDriveDialog::setBusy(bool busy, const QString& message) {
    busy_ = busy;
    refreshButton_->setEnabled(!busy && sameAccount());
    rootFolderButton_->setEnabled(!busy && !currentFolderId_.isEmpty());
    parentFolderButton_->setEnabled(!busy && !currentFolderId_.isEmpty());
    moreButton_->setEnabled(!busy && !nextCursor_.isEmpty());
    for (const QString& name : {QStringLiteral("cloudDriveResume"),
                                QStringLiteral("cloudDriveDiscard"),
                                QStringLiteral("cloudDriveSaveVideo"),
                                QStringLiteral("cloudDriveDelete"),
                                QStringLiteral("cloudDriveFolderOpen"),
                                QStringLiteral("cloudDriveFolderDelete")}) {
        for (QPushButton* action : findChildren<QPushButton*>(name))
            action->setEnabled(!busy);
    }
    setCursor(busy ? Qt::WaitCursor : Qt::ArrowCursor);
    if (!message.isEmpty()) setStatus(message);
}

void CloudDriveDialog::refreshCheckpoints() {
    if (!sameAccount()) return;
    const QString directory = accountDirectory(openedAccountId_);
    if (directory.isEmpty()) { setStatus(QStringLiteral("无法建立云盘任务目录。"), true); return; }
    const QByteArray path = directory.toUtf8();
    MaiCloudDriveResult result{};
    mai_cloud_drive_list_local_checkpoints(path.constData(), &result);
    if (result.status == MAI_CLOUD_DRIVE_OK && result.response_json_utf8) {
        const QJsonObject body = QJsonDocument::fromJson(QByteArray(
            result.response_json_utf8, int(result.response_bytes))).object();
        renderCheckpoints(body.value(QStringLiteral("uploads")).toArray());
    }
    mai_cloud_drive_result_free(&result);
}

void CloudDriveDialog::renderCheckpoints(const QJsonArray& uploads) {
    clearRows(uploadRows_);
    if (uploadScroll_) {
        uploadScroll_->setVisible(!uploads.isEmpty());
        if (!uploads.isEmpty()) uploadScroll_->setFixedHeight(qMin(170, 18 + uploads.size() * 70));
    }
    // 只收起展示，不删除检查点；非空仍复用下方继续/放弃动作和原上传进度实现。
    if (uploads.isEmpty()) return;
    for (const QJsonValue& value : uploads) {
        const QJsonObject task = value.toObject();
        const QString checkpoint = task.value(QStringLiteral("checkpoint_path")).toString();
        const QString source = task.value(QStringLiteral("source_id")).toString();
        const QString name = task.value(QStringLiteral("name")).toString();
        auto* row = new QFrame(this);
        row->setMaximumHeight(64);
        UiPalette::setStyleSheet(row, QStringLiteral("QFrame{background:#fff;border:1px solid #ededed;border-radius:9px;}"
                                          "QLabel{border:0;}QPushButton{border:0;}"));
        auto* layout = new QHBoxLayout(row);
        auto* label = new QLabel(name + QStringLiteral(" · ") +
            humanSize(quint64(task.value(QStringLiteral("size_bytes")).toDouble())), row);
        label->setToolTip(source);
        layout->addWidget(label, 1);
        auto* resume = new QPushButton(QStringLiteral("继续"), row);
        resume->setObjectName(QStringLiteral("cloudDriveResume"));
        connect(resume, &QPushButton::clicked, this, [this, source, checkpoint, name] {
            QString path = source;
            if (!QFileInfo::exists(path)) {
                path = relocate_ ? relocate_(name) :
                    QFileDialog::getOpenFileName(this,
                        QStringLiteral("原文件已移动，请重新选择"), {},
                        QStringLiteral("图片和视频 (*.jpg *.jpeg *.png *.webp *.heic *.mp4 *.mov *.m4v)"));
            }
            if (!path.isEmpty()) startUpload(path, checkpoint, name);
        });
        layout->addWidget(resume);
        auto* discard = new QPushButton(QStringLiteral("放弃"), row);
        discard->setObjectName(QStringLiteral("cloudDriveDiscard"));
        connect(discard, &QPushButton::clicked, this,
                [this, checkpoint, name] { discardUpload(checkpoint, name); });
        layout->addWidget(discard);
        uploadRows_->addWidget(row);
    }
}

void CloudDriveDialog::refresh(bool append, QDialog* advanceFrom) {
    if (busy_ || !sameAccount()) return;
    if (append && nextCursor_.isEmpty()) return;
    if (!append) resetThumbnails();
    const QString account = openedAccountId_;
    const QString cursor = append ? nextCursor_ : QString();
    const QString folderId = currentFolderId_;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    requestCancel_ = cancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在读取云盘…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this,
            [this, watcher, generation, account, append, priorCursor = cursor,
             origin = QPointer<QDialog>(advanceFrom)] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        setBusy(false);
        if (!sameAccount() || openedAccountId_ != account) return;
        if (!reply.ok()) { setStatus(reply.error, true); return; }
        if (!append) {
            folders_ = reply.body.value(QStringLiteral("folders")).toArray();
            currentFolderId_ = reply.body.value(QStringLiteral("listed_folder_id")).toString();
            updateFolderNavigation();
        }
        const QJsonObject quota = reply.body.value(QStringLiteral("quota")).toObject();
        const quint64 used = quint64(quota.value(QStringLiteral("used_bytes")).toDouble());
        const quint64 reserved = quint64(quota.value(QStringLiteral("reserved_bytes")).toDouble());
        const quint64 limit = quint64(quota.value(QStringLiteral("limit_bytes")).toDouble());
        quota_->setText(QStringLiteral("已使用 %1 / %2")
            .arg(humanSize(used), humanSize(limit)));
        quota_->setToolTip(reserved ?
            QStringLiteral("上传中预留 %1").arg(humanSize(reserved)) : QString());
        const quint64 occupied = qMin(limit, used + reserved);
        quotaBar_->setValue(limit == 0 ? 0 :
            occupied == 0 ? 0 : qMax(1, int((occupied * 1000) / limit)));
        nextCursor_ = reply.body.value(QStringLiteral("next_cursor")).toString();
        renderVideos(reply.body.value(QStringLiteral("videos")).toArray(), append);
        moreButton_->setVisible(!nextCursor_.isEmpty());
        moreButton_->setEnabled(!nextCursor_.isEmpty());
        setStatus(refreshNotice_, !refreshNotice_.isEmpty());
        refreshNotice_.clear();
        // 翻到列表末尾时复用正常分页。关闭预览或服务端重复游标时不继续请求。
        if (origin && origin->isVisible() && priorCursor != nextCursor_)
            navigatePreview(origin, 1, false);
    });
    watcher->setFuture(QtConcurrent::run([access, cursor, folderId, append, cancel] {
        QJsonArray folders;
        QString listedFolder = folderId;
        if (!append) {
            const Reply tree = request(access, MAI_CLOUD_DRIVE_LIST_FOLDERS, {}, cancel.get());
            if (!tree.ok()) return tree;
            folders = tree.body.value(QStringLiteral("folders")).toArray();
            bool exists = listedFolder.isEmpty();
            for (const auto& value : folders)
                exists |= value.toObject().value(QStringLiteral("id")).toString() == listedFolder;
            if (!exists) listedFolder.clear();
        }
        QJsonObject payload{{QStringLiteral("folder_id"), listedFolder}};
        if (!cursor.isEmpty()) payload.insert(QStringLiteral("before"), cursor);
        Reply reply = request(access, MAI_CLOUD_DRIVE_LIST_VIDEOS, payload, cancel.get());
        reply.body.insert(QStringLiteral("folders"), folders);
        reply.body.insert(QStringLiteral("listed_folder_id"), listedFolder);
        return reply;
    }));
}

QString CloudDriveDialog::folderPath(const QString& folderId) const {
    QStringList names;
    QString current = folderId;
    QSet<QString> visited;
    while (!current.isEmpty() && !visited.contains(current)) {
        visited.insert(current);
        QJsonObject match;
        for (const auto& value : folders_) {
            const QJsonObject folder = value.toObject();
            if (folder.value(QStringLiteral("id")).toString() == current) {
                match = folder;
                break;
            }
        }
        if (match.isEmpty()) break;
        names.prepend(match.value(QStringLiteral("name")).toString());
        current = match.value(QStringLiteral("parent_id")).toString();
    }
    names.prepend(QStringLiteral("我的云盘"));
    return names.join(QStringLiteral(" / "));
}

void CloudDriveDialog::updateFolderNavigation() {
    folderPath_->setText(folderPath(currentFolderId_));
    folderPath_->setToolTip(folderPath_->text());
    rootFolderButton_->setEnabled(!busy_ && !currentFolderId_.isEmpty());
    parentFolderButton_->setEnabled(!busy_ && !currentFolderId_.isEmpty());
}

void CloudDriveDialog::navigateToFolder(const QString& folderId) {
    if (busy_ || !sameAccount()) return;
    currentFolderId_ = folderId;
    refreshNotice_.clear();
    nextCursor_.clear();
    clearRows(videoRows_);
    updateFolderNavigation();
    refresh();
}

void CloudDriveDialog::deleteFolder(const QString& folderId, const QString& name) {
    if (busy_ || !sameAccount()) return;
    if (!AppMessageDialog::confirm(this, QStringLiteral("删除文件夹"),
        QStringLiteral("删除“%1”？只能删除空文件夹，其中的文件不会被删除。")
            .arg(name), QStringLiteral("删除"), true)) return;
    // 弹窗期间可能切换账号，确认后再次核对当前归属。
    if (busy_ || !sameAccount()) return;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    requestCancel_ = cancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在更新云盘…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this, [this, watcher, generation] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        setBusy(false);
        if (!sameAccount()) return;
        if (!reply.ok()) { setStatus(reply.error, true); return; }
        refresh();
    });
    watcher->setFuture(QtConcurrent::run([access, folderId, cancel] {
        return request(access, MAI_CLOUD_DRIVE_DELETE_FOLDER,
                       {{QStringLiteral("folder_id"), folderId}}, cancel.get());
    }));
}

void CloudDriveDialog::renderFolders() {
    for (const auto& value : folders_) {
        const QJsonObject folder = value.toObject();
        if (folder.value(QStringLiteral("parent_id")).toString() != currentFolderId_) continue;
        const QString id = folder.value(QStringLiteral("id")).toString();
        const QString name = folder.value(QStringLiteral("name")).toString();
        auto* row = new QFrame(this);
        row->setObjectName(QStringLiteral("cloudDriveFolderRow"));
        row->setProperty("folderId", id);
        row->setMinimumHeight(64);
        row->setMaximumHeight(72);
        UiPalette::setStyleSheet(row, QStringLiteral("QFrame{background:#fafafa;border:1px solid #ededed;"
            "border-radius:9px;}QPushButton{border:0;}"));
        auto* layout = new QHBoxLayout(row);
        auto* open = new QPushButton(name, row);
        open->setObjectName(QStringLiteral("cloudDriveFolderOpen"));
        open->setIcon(cloudActionIcon(QStyle::SP_DirIcon));
        open->setToolTip(name);
        open->setMinimumWidth(0);
        open->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        UiPalette::setStyleSheet(open, QStringLiteral("text-align:left;font-weight:600;background:transparent;"));
        connect(open, &QPushButton::clicked, this, [this, id] { navigateToFolder(id); });
        layout->addWidget(open, 1);
        auto* remove = new QPushButton(QStringLiteral("删除"), row);
        remove->setObjectName(QStringLiteral("cloudDriveFolderDelete"));
        iconAction(remove, QStyle::SP_TrashIcon, QStringLiteral("删除文件夹"));
        connect(remove, &QPushButton::clicked, this, [this, id, name] { deleteFolder(id, name); });
        layout->addWidget(remove);
        videoRows_->addWidget(row);
    }
}

void CloudDriveDialog::resetThumbnails() {
    if (thumbnailRequestCancel_)
        mai_cloud_drive_cancel_request(thumbnailRequestCancel_.get());
    if (thumbnailDownloadCancel_)
        mai_download_cancel_request(thumbnailDownloadCancel_.get());
    ++thumbnailGeneration_;
    thumbnailRequestCancel_.reset(mai_cloud_drive_cancel_create(),
                                  mai_cloud_drive_cancel_destroy);
    thumbnailDownloadCancel_.reset(mai_download_cancel_create(),
                                   mai_download_cancel_destroy);
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    thumbnailDirectory_.reset();
    if (!cache.isEmpty() && QDir().mkpath(cache)) {
        auto temporary = std::make_shared<QTemporaryDir>(
            QDir(cache).filePath(QStringLiteral("CloudDriveThumbnails-XXXXXX")));
        if (temporary->isValid()) thumbnailDirectory_ = std::move(temporary);
    }
}

void CloudDriveDialog::loadThumbnail(const QString& mediaId, QLabel* target) {
    if (!sameAccount() || !thumbnailDirectory_ || !thumbnailRequestCancel_ ||
        !thumbnailDownloadCancel_ || !target) return;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto directory = thumbnailDirectory_;
    const auto requestCancel = thumbnailRequestCancel_;
    const auto downloadCancel = thumbnailDownloadCancel_;
    const unsigned generation = thumbnailGeneration_;
    const QString account = openedAccountId_;
    const QPointer<QLabel> guardedTarget(target);
    auto* watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this,
            [this, watcher, guardedTarget, generation, account] {
        const QImage image = watcher->result();
        watcher->deleteLater();
        if (image.isNull() || generation != thumbnailGeneration_ ||
            !sameAccount() || openedAccountId_ != account || !guardedTarget) return;
        guardedTarget->setText(QString());
        guardedTarget->setPixmap(QPixmap::fromImage(image).scaled(
            guardedTarget->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        guardedTarget->setProperty("thumbnailLoaded", true);
    });
    watcher->setFuture(QtConcurrent::run([access, mediaId, directory,
                                         requestCancel, downloadCancel] {
        const Reply link = request(access, MAI_CLOUD_DRIVE_THUMBNAIL_LINK,
            {{QStringLiteral("video_id"), mediaId}}, requestCancel.get());
        if (!link.ok()) return QImage();
        const QString targetPath = QDir(directory->path()).filePath(
            QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".jpg"));
        const MaiDownloadResult downloaded = downloadCloudFile(access,
            link.body.value(QStringLiteral("thumbnail_url")).toString(), targetPath,
            kMaxThumbnailBytes, 30'000, downloadCancel.get());
        QImage image;
        if (downloaded.status == MAI_DOWNLOAD_OK)
            image = decodeCloudImage(targetPath, 128, 128);
        QFile::remove(targetPath);
        return image;
    }));
}

void CloudDriveDialog::renderVideos(const QJsonArray& videos, bool append) {
    if (!append) {
        clearRows(videoRows_);
        renderFolders();
    }
    if (videos.isEmpty() && !append && videoRows_->count() == 0) {
        auto* empty = new QFrame(this);
        empty->setObjectName(QStringLiteral("cloudDriveEmptyState"));
        empty->setMinimumHeight(220);
        empty->setMaximumHeight(270);
        UiPalette::setStyleSheet(empty, QStringLiteral(
            "QFrame#cloudDriveEmptyState{background:#fafafa;border:1px solid #ededed;"
            "border-radius:12px;}"));
        auto* layout = new QVBoxLayout(empty);
        layout->setContentsMargins(20, 22, 20, 22);
        layout->setSpacing(8);
        layout->addStretch();
        auto* icon = new QLabel(QStringLiteral("▣"), empty);
        icon->setAlignment(Qt::AlignCenter);
        icon->setFixedSize(56, 56);
        UiZoom::setStyle(icon, QStringLiteral(
            "background:#f0f0f0;color:#171717;border-radius:18px;font-size: @heading1;"));
        layout->addWidget(icon, 0, Qt::AlignHCenter);
        auto* title = new QLabel(currentFolderId_.isEmpty() ?
            QStringLiteral("云盘里还没有图片或视频") : QStringLiteral("此文件夹为空"), empty);
        title->setAlignment(Qt::AlignCenter);
        UiZoom::setStyle(title, QStringLiteral("color:#171717;font-size: @body;font-weight:650;"));
        layout->addWidget(title);
        layout->addStretch();
        videoRows_->addWidget(empty);
    }
    for (const QJsonValue& value : videos) {
        const QJsonObject video = value.toObject();
        const QString id = video.value(QStringLiteral("id")).toString();
        const QString name = video.value(QStringLiteral("name")).toString();
        const bool image = video.value(QStringLiteral("media_type")).toString() ==
            QStringLiteral("image") ||
            video.value(QStringLiteral("content_type")).toString().startsWith(
                QStringLiteral("image/"));
        auto* row = new CloudMediaRow([this, id, name, image] {
            if (image) startImagePreview(id);
            else startPlayback(id, name);
        }, this);
        row->setObjectName(QStringLiteral("cloudDriveMediaRow"));
        row->setProperty("mediaId", id);
        row->setProperty("mediaType", image ? QStringLiteral("image") : QStringLiteral("video"));
        row->setAccessibleName(name);
        row->setMinimumHeight(82);
        row->setMaximumHeight(88);
        UiPalette::setStyleSheet(row, QStringLiteral("QFrame{background:#fff;border:1px solid #ededed;border-radius:9px;}"
                                          "QLabel{border:0;}QPushButton{border:0;}"));
        auto* layout = new QHBoxLayout(row);
        auto* thumbnail = new QLabel(image ? QStringLiteral("▣") : QStringLiteral("▶"), row);
        thumbnail->setObjectName(QStringLiteral("cloudDriveThumbnail"));
        thumbnail->setAlignment(Qt::AlignCenter);
        thumbnail->setFixedSize(64, 64);
        UiZoom::setStyle(thumbnail, QStringLiteral(
            "background:#f0f0f0;color:#171717;border-radius:9px;font-size: @heading1;"));
        layout->addWidget(thumbnail);
        auto* labels = new QVBoxLayout;
        auto* title = new QLabel(name, row);
        title->setToolTip(name);
        title->setMinimumWidth(0);
        title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        UiPalette::setStyleSheet(title, QStringLiteral("font-weight:600;"));
        labels->addWidget(title);
        auto* size = new QLabel(
            humanSize(quint64(video.value(QStringLiteral("size_bytes")).toDouble())), row);
        UiPalette::setStyleSheet(size, QStringLiteral("color:#737373;"));
        labels->addWidget(size);
        layout->addLayout(labels, 1);
        if (!image) {
            auto* save = new QPushButton(QStringLiteral("保存"), row);
            save->setObjectName(QStringLiteral("cloudDriveSaveVideo"));
            iconAction(save, QStyle::SP_DialogSaveButton, QStringLiteral("下载视频"));
            connect(save, &QPushButton::clicked, this,
                    [this, id, name] { saveVideo(id, name); });
            layout->addWidget(save);
        }
        auto* remove = new QPushButton(QStringLiteral("删除"), row);
        remove->setObjectName(QStringLiteral("cloudDriveDelete"));
        iconAction(remove, QStyle::SP_TrashIcon, QStringLiteral("删除文件"));
        connect(remove, &QPushButton::clicked, this,
                [this, id, name] { deleteVideo(id, name); });
        layout->addWidget(remove);
        videoRows_->addWidget(row);
        loadThumbnail(id, thumbnail);
    }
}

void CloudDriveDialog::startUpload(const QString& sourcePath,
                                    const QString& checkpointPath, const QString& originalName) {
    if (busy_ || !sameAccount()) return;
    const QFileInfo file(sourcePath);
    const QString name = originalName.isEmpty() ? file.fileName() : originalName;
    const QByteArray displayName = name.toUtf8();
    MaiCloudDriveMediaInfo media{};
    const bool supported = mai_cloud_drive_media_info(displayName.constData(), &media) == 1;
    const bool image = supported && QByteArray(media.media_type_utf8) == QByteArray("image");
    if (!supported) {
        setStatus(QStringLiteral("请选择 JPEG、PNG、WebP、HEIC 图片或 MP4、M4V、MOV 视频。"), true);
        return;
    }
    if (!file.isFile() || !file.isReadable() || file.size() < 1) {
        setStatus(QStringLiteral("无法读取所选文件。"), true);
        return;
    }
    if (quint64(file.size()) > media.max_size_bytes) {
        setStatus(QStringLiteral("%1最多支持 %2。")
            .arg(image ? QStringLiteral("图片") : QStringLiteral("视频"), humanSize(media.max_size_bytes)), true);
        return;
    }
    if (checkpointPath.isEmpty() && !AppMessageDialog::confirm(this,
        QStringLiteral("保存到我的云盘"),
        QStringLiteral("将“%1”（%2）保存到当前账号的私人云盘？")
            .arg(name, humanSize(quint64(file.size()))),
        QStringLiteral("开始上传"), false)) return;
    const QString dir = accountDirectory(openedAccountId_);
    if (dir.isEmpty()) { setStatus(QStringLiteral("无法建立云盘任务目录。"), true); return; }
    const QString checkpoint = checkpointPath.isEmpty() ?
        QDir(dir).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) +
                           QStringLiteral(".maicloud.json")) : checkpointPath;
    // Never accept a checkpoint from another account or an untrusted path.
    if (QFileInfo(checkpoint).absolutePath() != dir) {
        setStatus(QStringLiteral("上传任务不属于当前账号。"), true);
        return;
    }
    const DesktopVideoCircleAccess access = accessProvider_();
    const QString uploadFolderId = currentFolderId_;
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    requestCancel_ = cancel;
    const unsigned generation = ++generation_;
    setBusy(true, image ? QStringLiteral("正在校验图片并上传…") :
                          QStringLiteral("正在校验视频并上传…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this,
            [this, watcher, generation] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        setBusy(false);
        if (!sameAccount()) return;
        refreshCheckpoints();
        setStatus(reply.ok() ? QStringLiteral("文件已保存到云盘。") : reply.error, !reply.ok());
        if (reply.ok()) {
            if (reply.uploadedInRoot) {
                currentFolderId_.clear();
                refreshNotice_ = reply.notice;
            }
            refresh();
        }
    });
    watcher->setFuture(QtConcurrent::run([access, sourcePath, checkpoint, name,
                                         uploadFolderId,
                                         cancel] {
        Reply reply;
        const QByteArray base = access.authBaseUrl.toUtf8();
        const QByteArray token = access.accountToken.toUtf8();
        const QByteArray proxy = access.proxyUrl.toUtf8();
        const QByteArray host = access.signedUploadHostSuffix.toUtf8();
        const QByteArray roots = cloudDriveTrustedRoots(access);
        MaiCloudDriveOptions options{};
        options.auth_base_url_utf8 = base.constData();
        options.account_token_utf8 = token.constData();
        options.ca_pem = roots.isEmpty() ? nullptr : roots.constData();
        options.ca_pem_length = size_t(roots.size());
        options.proxy_url_utf8 = access.proxyUrl.isNull() ? nullptr : proxy.constData();
        options.signed_upload_host_suffix_utf8 = host.isEmpty() ? nullptr : host.constData();
        MaiCloudDriveResult result{};
        QString localError;
        uploadDesktopCloudDriveMedia(options, sourcePath, checkpoint, name, cancel.get(), &result, &localError);
        reply.status = result.status;
        reply.http = result.http_status;
        if (result.response_json_utf8)
            reply.body = QJsonDocument::fromJson(QByteArray(result.response_json_utf8,
                int(result.response_bytes))).object();
        if (!reply.ok()) reply.error = localError.isEmpty() ? errorText(reply.status, reply.http) : localError;
        mai_cloud_drive_result_free(&result);
        if (reply.ok() && !uploadFolderId.isEmpty()) {
            const QString mediaId = reply.body.value(QStringLiteral("video_id")).toString();
            const Reply moved = request(access, MAI_CLOUD_DRIVE_MOVE_MEDIA,
                {{QStringLiteral("media_id"), mediaId},
                 {QStringLiteral("folder_id"), uploadFolderId}}, cancel.get());
            if (!moved.ok()) {
                reply.uploadedInRoot = true;
                reply.notice = QStringLiteral("文件已上传到根目录，但未能移入原文件夹。%1")
                    .arg(moved.error);
            }
        }
        return reply;
    }));
}

// 快捷键跟着预览窗口释放。其他来源的播放器保留方向键快进和快退。
void CloudDriveDialog::bindPreview(QDialog* preview, const QString& mediaId) {
    preview->setProperty("cloudMediaId", mediaId);
    const auto account = openedAccountId_;
    const auto folder = currentFolderId_;
    for (int step : {-1, 1}) {
        auto* key = new QShortcut(QKeySequence(step < 0 ? Qt::Key_Left : Qt::Key_Right), preview);
        key->setAutoRepeat(false);
        connect(key, &QShortcut::activated, this, [this, preview, account, folder, step] {
            if (openedAccountId_ == account && currentFolderId_ == folder)
                navigatePreview(preview, step);
        });
    }
}

void CloudDriveDialog::navigatePreview(QDialog* preview, int step, bool allowPaging) {
    if (busy_ || !isVisible() || !preview->isVisible() || !sameAccount()) return;
    const auto current = preview->property("cloudMediaId").toString();
    // 以页面实际顺序为准。文件夹和空白占位不参与，图片和视频不分组。
    bool found = false;
    for (int i = step > 0 ? 0 : videoRows_->count() - 1;
         i >= 0 && i < videoRows_->count(); i += step) {
        QWidget* row = videoRows_->itemAt(i)->widget();
        if (!row) continue;
        const auto id = row->property("mediaId").toString();
        if (id.isEmpty()) continue;
        if (id == current) { found = true; continue; }
        if (!found) continue;
        if (row->property("mediaType").toString() == QStringLiteral("image"))
            startImagePreview(id, preview);
        else
            startPlayback(id, row->accessibleName(), preview);
        return;
    }
    if (found && step > 0 && allowPaging && !nextCursor_.isEmpty())
        refresh(true, preview);
}

void CloudDriveDialog::startPlayback(const QString& videoId, const QString& name, QDialog* previous) {
    if (busy_ || !sameAccount()) return;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    const auto vodCancel = std::shared_ptr<MaiCloudVodCancel>(
        mai_cloud_vod_cancel_create(), mai_cloud_vod_cancel_destroy);
    if (!cancel || !vodCancel) {
        setStatus(QStringLiteral("无法准备视频点播，请重试。"), true);
        return;
    }
    requestCancel_ = cancel;
    vodCancel_ = vodCancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在连接视频，获取开头片段…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this,
            [this, watcher, generation, name, videoId, switching = previous != nullptr,
             origin = QPointer<QDialog>(previous)] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        vodCancel_.reset();
        setBusy(false);
        if (!sameAccount() || !isVisible() || (switching && (!origin || !origin->isVisible()))) return;
        if (!reply.ok() || !reply.vod) {
            setStatus(reply.error.isEmpty() ? QStringLiteral("无法打开云盘视频，请重试。") :
                reply.error, true);
            return;
        }
        setStatus(QString());
        if (auto* player = play_ ? play_(reply.vod, name) : nullptr) {
            if (origin && origin != player && origin->isVisible()) origin->close();
            bindPreview(player, videoId);
            player->raise();
            player->activateWindow();
        }
    });
    watcher->setFuture(QtConcurrent::run([access, videoId, cancel, vodCancel] {
        Reply reply;
        MaiCloudVodResult result{};
        reply.vod = desktopOpenCloudVod(access, videoId, cancel, vodCancel, &result);
        reply.status = reply.vod ? MAI_CLOUD_DRIVE_OK :
            (result.status == MAI_CLOUD_VOD_CANCELED ? MAI_CLOUD_DRIVE_CANCELED :
             MAI_CLOUD_DRIVE_NETWORK_ERROR);
        reply.http = reply.vod ? 206 : result.http_status;
        if (!reply.vod)
            reply.error = result.status == MAI_CLOUD_VOD_CANCELED ?
                QStringLiteral("已取消播放。") : QStringLiteral("视频点播失败，请重试。");
        return reply;
    }));
}

void CloudDriveDialog::saveVideo(const QString& videoId, const QString& name) {
    if (busy_ || !sameAccount()) return;
    const QString fileName = QFileInfo(name).fileName();
    const QString target = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存云盘视频"),
        fileName.isEmpty() ? QStringLiteral("云盘视频.mp4") : fileName,
        QStringLiteral("视频文件 (*.mp4 *.mov *.m4v);;所有文件 (*)"));
    if (target.isEmpty()) return;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    const auto downloadCancel = std::shared_ptr<MaiDownloadCancel>(
        mai_download_cancel_create(), mai_download_cancel_destroy);
    if (!cancel || !downloadCancel) {
        setStatus(QStringLiteral("无法准备保存，请重试。"), true);
        return;
    }
    requestCancel_ = cancel;
    downloadCancel_ = downloadCancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在保存云盘视频…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this,
            [this, watcher, generation, target] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        downloadCancel_.reset();
        setBusy(false);
        if (!sameAccount() || !isVisible()) return;
        setStatus(reply.ok() ? QStringLiteral("已保存到 %1").arg(target) :
            (reply.error.isEmpty() ? QStringLiteral("保存失败，请重试。") : reply.error),
            !reply.ok());
    });
    watcher->setFuture(QtConcurrent::run([access, videoId, target, cancel, downloadCancel] {
        Reply reply = request(access, MAI_CLOUD_DRIVE_PLAY_LINK,
            {{QStringLiteral("video_id"), videoId}}, cancel.get());
        if (!reply.ok()) return reply;
        const QString signedUrl = reply.body.value(QStringLiteral("read_url")).toString();
        const qint64 size = reply.body.value(QStringLiteral("size_bytes")).toVariant().toLongLong();
        const QString type = reply.body.value(QStringLiteral("media_type")).toString();
        if (!signedUrl.startsWith(QStringLiteral("https://")) ||
            size <= 0 || quint64(size) > desktopCloudDriveMaximumBytes(false) || type != QStringLiteral("video")) {
            reply.status = MAI_CLOUD_DRIVE_INVALID_ARGUMENT;
            reply.error = QStringLiteral("云盘文件信息无效，无法保存。");
            return reply;
        }
        const MaiDownloadResult downloaded = downloadCloudFile(
            access, signedUrl, target, desktopCloudDriveMaximumBytes(false), desktopCloudDriveDownloadTimeoutMs(false),
            downloadCancel.get());
        if (downloaded.status != MAI_DOWNLOAD_OK) {
            reply.status = downloaded.status == MAI_DOWNLOAD_CANCELED ?
                MAI_CLOUD_DRIVE_CANCELED : MAI_CLOUD_DRIVE_NETWORK_ERROR;
            reply.http = downloaded.http_status;
            reply.error = downloaded.status == MAI_DOWNLOAD_CANCELED ?
                QStringLiteral("已取消保存。") : QStringLiteral("保存失败，请重试。");
        }
        return reply;
    }));
}

void CloudDriveDialog::startImagePreview(const QString& mediaId, QDialog* previous) {
    if (busy_ || !sameAccount()) return;
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cache.isEmpty() || !QDir().mkpath(cache)) {
        setStatus(QStringLiteral("无法建立图片预览缓存目录。"), true);
        return;
    }
    auto temporary = std::make_shared<QTemporaryDir>(
        QDir(cache).filePath(QStringLiteral("CloudDrivePreview-XXXXXX")));
    if (!temporary->isValid()) {
        setStatus(QStringLiteral("无法建立图片预览缓存目录。"), true);
        return;
    }
    const QString target = QDir(temporary->path()).filePath(QStringLiteral("image"));
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    const auto downloadCancel = std::shared_ptr<MaiDownloadCancel>(
        mai_download_cancel_create(), mai_download_cancel_destroy);
    requestCancel_ = cancel;
    downloadCancel_ = downloadCancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在打开图片…"));
    auto* watcher = new QFutureWatcher<ImageReply>(this);
    connect(watcher, &QFutureWatcher<ImageReply>::finished, this,
            [this, watcher, generation, mediaId, switching = previous != nullptr,
             origin = QPointer<QDialog>(previous)] {
        const ImageReply image = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        downloadCancel_.reset();
        setBusy(false);
        if (!sameAccount() || !isVisible() || (switching && (!origin || !origin->isVisible()))) return;
        if (!image.reply.ok()) { setStatus(image.reply.error, true); return; }
        if (image.image.isNull()) {
            setStatus(QStringLiteral("图片无法解码，请检查文件格式。"), true);
            return;
        }
        setStatus(QString());
        const QPixmap pixels = QPixmap::fromImage(image.image);
        if (pixels.isNull()) { setStatus(QStringLiteral("图片无法显示，请稍后重试。"), true); return; }
        if (auto* current = qobject_cast<ImagePreviewDialog*>(origin.data())) {
            current->replaceImage(pixels);
            current->setProperty("cloudMediaId", mediaId);
            return;
        }
        auto* preview = new ImagePreviewDialog(pixels, this);
        preview->setObjectName(QStringLiteral("cloudDriveImagePreview"));
        preview->setAttribute(Qt::WA_DeleteOnClose);
        bindPreview(preview, mediaId);
        if (origin) origin->close();
        preview->show();
    });
    watcher->setFuture(QtConcurrent::run([access, mediaId, target, temporary,
                                         cancel, downloadCancel] {
        ImageReply image;
        image.reply = request(access, MAI_CLOUD_DRIVE_READ_LINK,
            {{QStringLiteral("video_id"), mediaId}}, cancel.get());
        if (!image.reply.ok()) return image;
        const MaiDownloadResult downloaded = downloadCloudFile(access,
            image.reply.body.value(QStringLiteral("read_url")).toString(), target,
            desktopCloudDriveMaximumBytes(true), desktopCloudDriveDownloadTimeoutMs(true), downloadCancel.get());
        if (downloaded.status != MAI_DOWNLOAD_OK) {
            image.reply.status = downloaded.status == MAI_DOWNLOAD_CANCELED ?
                MAI_CLOUD_DRIVE_CANCELED : MAI_CLOUD_DRIVE_NETWORK_ERROR;
            image.reply.http = downloaded.http_status;
            image.reply.error = downloaded.status == MAI_DOWNLOAD_CANCELED ?
                QStringLiteral("已取消图片下载。") : QStringLiteral("图片下载失败，请重试。");
        } else {
            // Preserve the original raster for zoom. Fit the window only at
            // paint time; the shared reader still enforces its memory budget.
            const auto original = desktopReadRasterFile(target, {});
            image.image = original.image;
            if (image.image.isNull() && original.errorCode == -EFBIG) {
                image.reply.status = MAI_CLOUD_DRIVE_FILE_ERROR;
                image.reply.error = QStringLiteral("图片分辨率超出预览范围，请下载原图查看。");
            }
        }
        QFile::remove(target);
        return image;
    }));
}

void CloudDriveDialog::deleteVideo(const QString& videoId, const QString& name) {
    if (busy_ || !sameAccount()) return;
    if (!AppMessageDialog::confirm(this, QStringLiteral("删除云盘文件"),
        QStringLiteral("确定永久删除“%1”？此操作不可撤销。")
            .arg(name), QStringLiteral("删除"), true)) return;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    requestCancel_ = cancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在删除文件…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this, [this, watcher, generation] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        setBusy(false);
        if (!sameAccount()) return;
        if (!reply.ok()) { setStatus(reply.error, true); return; }
        refresh();
    });
    watcher->setFuture(QtConcurrent::run([access, videoId, cancel] {
        return request(access, MAI_CLOUD_DRIVE_DELETE_VIDEO,
            {{QStringLiteral("video_id"), videoId}}, cancel.get());
    }));
}

void CloudDriveDialog::discardUpload(const QString& checkpointPath, const QString& name) {
    if (busy_ || !sameAccount()) return;
    if (!AppMessageDialog::confirm(this, QStringLiteral("放弃上传"),
        QStringLiteral("放弃“%1”的续传任务并释放预留空间？")
            .arg(name), QStringLiteral("放弃上传"), true)) return;
    const QString dir = accountDirectory(openedAccountId_);
    if (QFileInfo(checkpointPath).absolutePath() != dir) return;
    const DesktopVideoCircleAccess access = accessProvider_();
    const auto cancel = std::shared_ptr<MaiCloudDriveCancel>(
        mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
    requestCancel_ = cancel;
    const unsigned generation = ++generation_;
    setBusy(true, QStringLiteral("正在放弃上传…"));
    auto* watcher = new QFutureWatcher<Reply>(this);
    connect(watcher, &QFutureWatcher<Reply>::finished, this, [this, watcher, generation] {
        const Reply reply = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        requestCancel_.reset();
        setBusy(false);
        if (!sameAccount()) return;
        refreshCheckpoints();
        if (!reply.ok()) { setStatus(reply.error, true); return; }
        refresh();
    });
    watcher->setFuture(QtConcurrent::run([access, checkpointPath, cancel] {
        Reply reply;
        const QByteArray base = access.authBaseUrl.toUtf8();
        const QByteArray token = access.accountToken.toUtf8();
        const QByteArray proxy = access.proxyUrl.toUtf8();
        const QByteArray host = access.signedUploadHostSuffix.toUtf8();
        const QByteArray roots = cloudDriveTrustedRoots(access);
        const QByteArray checkpoint = checkpointPath.toUtf8();
        MaiCloudDriveOptions options{};
        options.auth_base_url_utf8 = base.constData();
        options.account_token_utf8 = token.constData();
        options.ca_pem = roots.isEmpty() ? nullptr : roots.constData();
        options.ca_pem_length = size_t(roots.size());
        options.proxy_url_utf8 = access.proxyUrl.isNull() ? nullptr : proxy.constData();
        options.signed_upload_host_suffix_utf8 = host.isEmpty() ? nullptr : host.constData();
        MaiCloudDriveResult result{};
        mai_cloud_drive_abort_resumable(&options, checkpoint.constData(), cancel.get(), &result);
        reply.status = result.status;
        reply.http = result.http_status;
        if (reply.ok() && !finishDesktopCloudDriveImage(checkpointPath, true))
            qWarning("[cloud] discarded upload auxiliary cleanup remains pending");
        if (!reply.ok()) reply.error = errorText(reply.status, reply.http);
        mai_cloud_drive_result_free(&result);
        return reply;
    }));
}
