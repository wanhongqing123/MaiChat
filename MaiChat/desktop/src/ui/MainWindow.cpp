#include <QShortcut>
#include <QScopedValueRollback>
// 文件作用：桌面端共用界面；MainWindow 负责窗口呈现、输入处理和状态反馈，本文件给出其实现。
// 主要入口：event、updateWindowChromeBackground、closeEvent、eventFilter。
// 直接依赖：diagnostics/PerformanceLog.h、model/ContactGroups.h、model/MessageNotification.h、model/MessageQuote.h；实现与这些接口协作。
#include "ui/UiPalette.h"
#include "connector/HostCodexPage.h"
#include "ui/DesktopBrand.h"
#include "ui/MainWindow.h"
#include "../../../Presentation/MaiStudioSessionIcon.h"
#include "MaiCodexCredentialBridge.h"
#include "ui/MessageContextMenu.h"
#include "ui/ConversationHistoryTrigger.h"
#include "ui/ConversationMessageView.h"
#include "ui/ConversationProtocolPresentation.h"
#include "ui/ConversationMessageActions.h"
#include "agent/DesktopAgentStoragePreparation.h"
#include "ui/DesktopRasterImage.h"
#include "app/DesktopPasswordChangeRequests.h"
#include "diagnostics/PerformanceLog.h"

#include <QMenu>

#include "model/ContactGroups.h"
#include "model/MessageNotification.h"
#include "model/MessageQuote.h"
#include "model/MessageSearch.h"
#include "model/RemoteIMTimeline.h"
#include "ui/MessageImageLoader.h"
#include "ui/VideoCircleDialog.h"
#include "ui/CloudDriveDialog.h"
#include "ui/RemoteDiagnosticsDialog.h"
#include "MaiCloudModelCatalog.h"
#if defined(MAICHAT_FFMPEG_IMAGE_DECODE)
#include "MaiImageDecode.h"
#endif
#if defined(MAICHAT_HAS_FFPLAY)
#include "ui/MaiFfplayVideoDialog.h"
#endif

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontInfo>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPointer>
#include <QPolygon>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSaveFile>
#include <QSet>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSplitter>
#include <QSplitterHandle>
#include <QStandardPaths>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFormat>
#include <QTextFragment>
#include <QTextList>
#include <QTextOption>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QScreen>
#include <QVariant>
#include <QtMath>
#include <algorithm>
#include <functional>
#include <limits>
#include <mutex>
#include <utility>

#include <QtConcurrent/QtConcurrentRun>
#include <curl/curl.h>

#include "MaiSystemProxy.h"
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <dwmapi.h>
#endif

#include "im/VideoFileMetadata.h"
#include "markdown/MarkdownDocument.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownTheme.h"
#include "markdown/PreviewText.h"
#include "ui/AddContactDialog.h"
#include "ui/AppMessageDialog.h"
#include "ui/DesktopStorageDialog.h"
#include "ui/DesktopAudioPlayback.h"
#include "ui/AppTextInputDialog.h"
#include "ui/SlashCommandDefinitions.h"
#include "ui/BroadcastDialog.h"
#include "ui/ComposerResizeSplitter.h"
#include "ui/ComposerTextEdit.h"
#include "ui/FilePreviewDialog.h"
#include "ui/ImagePreviewDialog.h"
#include "ui/PdfPreviewDialog.h"
#include <QButtonGroup>
#include <QCache>
#include <QCheckBox>
#include <QLoggingCategory>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QSystemTrayIcon>

#include "remote/WebRtcEngine.h"
#include "ui/RemoteDesktopConsentDialog.h"
#include "ui/RemoteDesktopDeviceDialog.h"
#include "ui/RemoteDesktopSessionCard.h"
#include "ui/RemoteDesktopViewPanel.h"
#include "ui/SharingIndicatorBar.h"
#include "ui/ConversationActivityLine.h"
#include "ui/CreatorSurface.h"
#include "ui/UiZoom.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUuid>

#include "MaiChatTools/MaiChatHostTools.h"
#include "MaiChatTools/DesktopCloudDriveTools.h"
#include "agent/CreatorWelcome.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentSessionList.h"
#include "agent/DesktopCodexBackend.h"
#include "MaiChatTools/DesktopRemoteSessionTools.h"
#include "MaiSharedToolService.h"
#include "agent/DesktopAccountModelClient.h"
#include "widgets/ActionPopup.h"
#include "ui/ConversationSourceView.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/DesktopSessionAttachments.h"
#include "agent/DesktopScreenCaptureBar.h"
#include "agent/DesktopScreenCaptureControl.h"
#include "agent/RemoteAgentPanel.h"

namespace {

constexpr int UserIdRole = Qt::UserRole;
constexpr char kActiveWindowChromeBackground[] = "#f5f5f5";
constexpr char kInactiveWindowChromeBackground[] = "#f3f3f3";

void setSolidWindowBackground(QWidget *widget, const char *color) {
  QPalette palette = widget->palette();
  palette.setColor(QPalette::Window, QColor(QString::fromLatin1(color)));
  widget->setPalette(palette);
  widget->setAutoFillBackground(true);
}

// 切换会话时同步渲染的尾部消息条数。屏上可见的也就十几条；其余的排版纯是
// 切换延迟——200 条长 markdown 的会话首切实测排版占 3.8s。更早的消息由
// 「加载更早的消息」分批补渲染，布局缓存让补渲染接近免费。
constexpr int kMessageRenderWindow = 30;
constexpr int DisplayNameRole = Qt::UserRole + 1;
constexpr int PreviewRole = Qt::UserRole + 2;
constexpr int TimeRole = Qt::UserRole + 3;
constexpr int UnreadRole = Qt::UserRole + 4;
constexpr int AvatarUrlRole = Qt::UserRole + 5;
// 顶栏搜索结果项：记住它属于哪个会话、哪条消息，点开才能跳过去。
constexpr int SearchPeerRole = Qt::UserRole + 6;
constexpr int SearchMessageRole = Qt::UserRole + 7;
// 通讯录分组：分组表头和联系人共用一个 QListWidget（而不是换成 QTreeWidget），
// 表头就是一种特殊行。这样既不用重写已有的联系人绘制，也不必再套一层缩进。
constexpr int IsGroupHeaderRole = Qt::UserRole + 8;
constexpr int GroupNameRole = Qt::UserRole + 9;
constexpr int GroupCollapsedRole = Qt::UserRole + 10;
constexpr int GroupCountRole = Qt::UserRole + 11;
constexpr int IsChatGroupRole = Qt::UserRole + 12;
// Studio devices appear in both contacts and recent conversations. Match by device, never by name.
constexpr int StudioDeviceRole = Qt::UserRole + 13;
constexpr int StudioPlatformRole = Qt::UserRole + 14;
constexpr int StudioNumberRole = Qt::UserRole + 15;
// 未分组表头在列表里的 GroupNameRole 用空串——和联系人的 groupName 表示法一致。
// 结果太多时列表本身就没用了，截断并提示收窄关键词。
constexpr int MaxGlobalSearchResults = 60;
// 导航栏与会话栏头部的图标统一用这个尺寸：混用会让一列图标看起来大小不一。
constexpr int kNavIconPixels = 20;
// 桌面端、iOS 和 Android 共用 Tabler 的 24px 视觉网格。
constexpr int kNavRailIconPixels = 24;
constexpr int RemoteDesktopStopSendTimeoutMs = 800;

// 列表负责线前留白。线画在下一行内部，行内上边距还要计入线宽。
int imMessageGap() { return UiZoom::s(12); }

void setMessageRowDivider(QWidget *row, bool visible) {
  if (auto* message = dynamic_cast<ConversationMessageView*>(row))
    message->setDividerVisible(visible, imMessageGap() + UiZoom::s(1));
}

QString imToolGroupMemberKey(const QString &owner, const QString &peer,
                             const QString &messageId) {
  return QString::fromUtf8(QJsonDocument(QJsonArray{owner, peer, messageId})
                              .toJson(QJsonDocument::Compact));
}

class RemoteIMTypingBubble final : public QWidget {
public:
  explicit RemoteIMTypingBubble(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("remoteImActivityBubble"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAutoFillBackground(false);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFixedSize(sizeHint());
    // 人工输入每四帧推进一个圆点，约 360ms 一步。
    ticker_.setInterval(90);
    connect(&ticker_, &QTimer::timeout, this, [this] {
      phase_ = (phase_ + 1) % 12;
      update();
    });
    ticker_.start();
  }

  QSize sizeHint() const override { return QSize(UiZoom::s(74), UiZoom::s(38)); }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int index = 0; index < 3; ++index) {
      QColor dot(QStringLiteral("#171717"));
      dot.setAlpha(index == (phase_ / 4) % 3 ? 255 : 100);
      painter.setBrush(dot);
      const qreal radius =
          (index == (phase_ / 4) % 3 ? 4.0 : 3.5) * UiZoom::factor();
      const QPointF center(UiZoom::s(25 + index * 13), height() / 2.0);
      painter.drawEllipse(center, radius, radius);
    }
  }

private:
  QTimer ticker_;
  int phase_ = 0;
};

// 消息行、正文与菜单由 ConversationMessageView 共用；本窗口只适配 IM 数据和动作。

// 连接状态点自己画，不靠 QSS 的 border-radius：缩放倍率不是整数时，
// 尺寸和圆角各自四舍五入，半径会小于半边长，圆就塌成圆角方块——
// 用户看到的就是「一个又大又丑的绿方块」。
QPixmap statusDotPixmap(bool connected, int logicalSize, int ringWidth,
                        qreal dpr) {
  const QString key = QStringLiteral("statusdot:%1:%2:%3:%4")
                          .arg(connected)
                          .arg(logicalSize)
                          .arg(ringWidth)
                          .arg(dpr);
  static QHash<QString, QPixmap> cache;
  const auto found = cache.constFind(key);
  if (found != cache.cend())
    return found.value();

  const int physical = qMax(1, qRound(logicalSize * dpr));
  QPixmap pixmap(physical, physical);
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  // 状态只在白色的个人资料卡片中显示。
  painter.setBrush(Qt::white);
  painter.drawEllipse(QRectF(0, 0, logicalSize, logicalSize));
  painter.setBrush(connected ? QColor(0x52, 0x52, 0x52)
                             : QColor(0xa3, 0xa3, 0xa3));
  painter.drawEllipse(QRectF(ringWidth, ringWidth,
                             logicalSize - 2.0 * ringWidth,
                             logicalSize - 2.0 * ringWidth));
  painter.end();

  cache.insert(key, pixmap);
  return pixmap;
}

QPixmap defaultContactAvatar(const QString &userId, int size, qreal dpr) {
  quint32 hash = 2166136261u;
  for (const unsigned char byte : userId.toUtf8())
    hash = (hash ^ byte) * 16777619u;
  const int avatarIndex = static_cast<int>(hash % 26);
  const QString key = QStringLiteral("illustrated:%1:%2:%3")
                          .arg(avatarIndex)
                          .arg(size)
                          .arg(dpr);
  static QHash<QString, QPixmap> cache;
  const auto found = cache.constFind(key);
  if (found != cache.cend())
    return found.value();

  static const QPixmap atlas(
      QStringLiteral(":/maichat/avatars/chibi-atlas-v3.png"));
  const int tile = atlas.width() / 6;
  const QPixmap source = atlas.copy((avatarIndex % 6) * tile,
                                    (avatarIndex / 6) * tile, tile, tile);
  const int physical = qMax(1, qRound(size * dpr));
  QPixmap pixmap(physical, physical);
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(0, 0, size, size), size * 0.22, size * 0.22);
  painter.setClipPath(clip);
  painter.drawPixmap(QRectF(0, 0, size, size), source, QRectF(source.rect()));
  cache.insert(key, pixmap);
  return pixmap;
}

QHash<QString, QPixmap> &avatarPixmapCache() {
  static QHash<QString, QPixmap> cache;
  return cache;
}

QHash<QString, QList<QPointer<QWidget>>> &avatarRepaintWaiters() {
  static QHash<QString, QList<QPointer<QWidget>>> waiters;
  return waiters;
}

QSet<QString> &pendingAvatarUrls() {
  static QSet<QString> urls;
  return urls;
}

QSet<QString> &failedAvatarUrls() {
  static QSet<QString> urls;
  return urls;
}

QString avatarCachePath(const QString &url) {
  const QString root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  if (root.isEmpty()) return {};
  const QByteArray hash = QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha256).toHex();
  return QDir(root).filePath(QStringLiteral("avatars/") + QString::fromLatin1(hash) +
                             QStringLiteral(".png"));
}

bool restoreAvatarPixmap(const QString &url) {
  const QString path = avatarCachePath(url);
  if (path.isEmpty()) return false;
  const QFileInfo file(path);
  if (!file.isFile() || file.size() <= 0 || file.size() > 4 * 1024 * 1024) return false;
  MaiImageReadOptions options{};
  options.max_encoded_bytes = 4 * 1024 * 1024;
  options.max_source_width = options.max_source_height = 320;
  const auto decoded = desktopReadRasterFile(path, options);
  const QPixmap source = QPixmap::fromImage(decoded.image);
  if (decoded.info.format != MAI_IMAGE_FORMAT_PNG || source.isNull()) return false;
  avatarPixmapCache().insert(url, source);
  return true;
}

void persistAvatarPixmap(const QString &url, const QPixmap &source) {
  const QString path = avatarCachePath(url);
  if (path.isEmpty() || source.isNull() ||
      !QDir().mkpath(QFileInfo(path).absolutePath())) return;
  QSaveFile output(path);
  if (!output.open(QIODevice::WriteOnly)) return;
  if (!source.save(&output, "PNG") || output.size() > 4 * 1024 * 1024) {
    output.cancelWriting();
    return;
  }
  output.commit();
}

void requestAvatarPixmap(const QString &avatarUrl, QWidget *repaintTarget);

void finishAvatarPixmap(const QString &url, const QByteArray &data) {
  QPixmap source;
  if (data.size() <= 4 * 1024 * 1024) {
    MaiImageReadOptions options{};
    options.max_encoded_bytes = 4 * 1024 * 1024;
    options.max_output_width = options.max_output_height = 320;
    source = QPixmap::fromImage(desktopReadRasterBytes(data, options).image);
  }
  pendingAvatarUrls().remove(url);
  if (source.isNull()) {
    failedAvatarUrls().insert(url);
  } else {
    avatarPixmapCache().insert(url, source);
    persistAvatarPixmap(url, source);
  }
  const QList<QPointer<QWidget>> targets = avatarRepaintWaiters().take(url);
  for (const QPointer<QWidget> &target : targets) {
    if (!target.isNull()) target->update();
  }
  if (source.isNull()) {
    QTimer::singleShot(30'000, qApp, [url, targets] {
      failedAvatarUrls().remove(url);
      for (const QPointer<QWidget> &target : targets)
        if (!target.isNull()) requestAvatarPixmap(url, target.data());
    });
  }
}

size_t receiveSignedAvatar(char *bytes, size_t size, size_t count, void *context) {
  auto *result = static_cast<QByteArray *>(context);
  if (size != 0 && count > SIZE_MAX / size) return 0;
  const size_t length = size * count;
  if (length > size_t(4 * 1024 * 1024 - result->size())) return 0;
  result->append(bytes, int(length));
  return length;
}

QByteArray downloadAvatar(const QUrl& url) {
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || !url.userInfo().isEmpty() ||
        (scheme != QStringLiteral("https") && scheme != QStringLiteral("http")))
        return {};
    static std::once_flag initialization;
    static CURLcode initializationCode = CURLE_FAILED_INIT;
    std::call_once(initialization, [] { initializationCode = curl_global_init(CURL_GLOBAL_DEFAULT); });
    if (initializationCode != CURLE_OK) return {};
    CURL* curl = curl_easy_init();
    if (!curl) return {};
    QByteArray data;
    const QByteArray encoded = url.toString(QUrl::FullyEncoded).toUtf8();
    // Native PAC may block; this function runs only on the avatar worker.
    MaiSystemProxyResult proxy;
    const bool loopback = url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("localhost");
    if (loopback)
        proxy.mode = MaiSystemProxyMode::Direct;
    else
        proxy = maiSystemProxyForUrl(encoded.toStdString());
    if (proxy.mode != MaiSystemProxyMode::Direct && proxy.mode != MaiSystemProxyMode::Http &&
        proxy.mode != MaiSystemProxyMode::Socks5) {
        curl_easy_cleanup(curl);
        return {};
    }
    curl_easy_setopt(curl, CURLOPT_URL, encoded.constData());
    const char* protocols = scheme == QStringLiteral("https") ? "https" : "http,https";
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, protocols);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, protocols);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 20000L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_NETRC, CURL_NETRC_IGNORED);
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, curl_off_t(4 * 1024 * 1024));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receiveSignedAvatar);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &data);
#ifdef Q_OS_WIN
    curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_NATIVE_CA));
#elif defined(Q_OS_MACOS)
    QFile certificates(QStringLiteral(":/maichat/auth/cacert.pem"));
    if (!certificates.open(QIODevice::ReadOnly)) {
        curl_easy_cleanup(curl);
        return {};
    }
    const QByteArray caBundle = certificates.readAll();
    if (caBundle.isEmpty()) {
        curl_easy_cleanup(curl);
        return {};
    }
    curl_blob caBlob = {const_cast<char*>(caBundle.constData()), size_t(caBundle.size()), CURL_BLOB_COPY};
    curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &caBlob);
#endif
    curl_easy_setopt(curl, CURLOPT_PROXY, proxy.url.c_str());
    if (url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("localhost"))
        curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    const CURLcode transferred = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (transferred != CURLE_OK || status != 200)
        qWarning().noquote() << QStringLiteral("[im] avatar fetch failed: host=%1 status=%2 curl=%3")
                                    .arg(url.host())
                                    .arg(status)
                                    .arg(int(transferred));
    return transferred == CURLE_OK && status == 200 ? data : QByteArray{};
}

// 作用：异步读取头像并在目标控件仍有效时请求重绘。
void requestAvatarPixmap(const QString& avatarUrl, QWidget* repaintTarget) {
    const QString url = avatarUrl.trimmed();
    if (url.isEmpty() || avatarPixmapCache().contains(url)) return;
    if (restoreAvatarPixmap(url)) {
        if (repaintTarget) repaintTarget->update();
        return;
    }
    if (failedAvatarUrls().contains(url)) return;
    if (!repaintTarget || !repaintTarget->property("avatarRequestsEnabled").toBool()) return;

    if (repaintTarget) {
        QList<QPointer<QWidget>>& waiters = avatarRepaintWaiters()[url];
        const auto alreadyWaiting =
            std::any_of(waiters.cbegin(), waiters.cend(),
                        [repaintTarget](const QPointer<QWidget>& item) { return item.data() == repaintTarget; });
        if (!alreadyWaiting) waiters.append(QPointer<QWidget>(repaintTarget));
    }
    if (pendingAvatarUrls().contains(url)) return;
    pendingAvatarUrls().insert(url);

    const QUrl avatarLocation(url);
    QPointer<QApplication> application(qApp);
    QtConcurrent::run([avatarLocation, application, url] {
        const QByteArray data = downloadAvatar(avatarLocation);
        if (!application) return;
        QMetaObject::invokeMethod(
            application.data(), [url, data] { finishAvatarPixmap(url, data); }, Qt::QueuedConnection);
    });
}

void drawAvatarPixmap(QPainter *painter, const QRectF &target,
                      const QPixmap &source, qreal radius) {
  if (!painter || source.isNull())
    return;
  // 高分屏（DPR>1）下必须按物理分辨率缩放并声明 devicePixelRatio：
  // 按逻辑尺寸缩放的位图会被绘制层再放大一次，头像整体发虚。
  // 文字与 QSS 是矢量渲染不受影响，位图需要自己处理。
  const qreal dpr =
      painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
  QPixmap scaled =
      source.scaled((target.size() * dpr).toSize(),
                    Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
  scaled.setDevicePixelRatio(dpr);
  const QSizeF logicalSize = QSizeF(scaled.size()) / dpr;
  const QPointF topLeft(target.center().x() - logicalSize.width() / 2.0,
                        target.center().y() - logicalSize.height() / 2.0);
  QPainterPath clip;
  clip.addRoundedRect(target, radius, radius);
  painter->save();
  painter->setClipPath(clip);
  painter->drawPixmap(topLeft, scaled);
  painter->restore();
}

bool drawRemoteAvatar(QPainter *painter, const QRectF &target,
                      const QString &avatarUrl, qreal radius,
                      QWidget *repaintTarget) {
  const QString url = avatarUrl.trimmed();
  const auto cached = avatarPixmapCache().constFind(url);
  if (cached != avatarPixmapCache().cend()) {
    drawAvatarPixmap(painter, target, cached.value(), radius);
    return true;
  }
  requestAvatarPixmap(url, repaintTarget);
  return false;
}

class AccountAvatarLabel final : public QLabel {
public:
  using QLabel::QLabel;

  void setProfile(const RemoteIMContact &profile) {
    profile_ = profile;
    setPixmap(
        defaultContactAvatar(profile.userId, width(), devicePixelRatioF()));
    setAccessibleName(profile.displayName);
    update();
  }

protected:
  void paintEvent(QPaintEvent *event) override {
    if (!profile_.avatarUrl.isEmpty()) {
      QPainter painter(this);
      if (drawRemoteAvatar(&painter, rect(), profile_.avatarUrl, UiZoom::s(10),
                           this))
        return;
    }
    QLabel::paintEvent(event);
  }

private:
  RemoteIMContact profile_;
};

static void drawUnreadBadge(QPainter *painter, const QStyleOptionViewItem &option,
                            const QModelIndex &index, const QRect &rowRect, int top, QRect &label) {
    const int unread = index.data(UnreadRole).toInt();
    if (unread > 0) {
      const QString badgeText =
          unread > 99 ? QStringLiteral("99+") : QString::number(unread);
      QFont badgeFont = option.font;
      badgeFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
      badgeFont.setBold(true);
      const int badgeHeight = UiZoom::s(18);
      const int badgeWidth = qMax(
          badgeHeight,
          QFontMetrics(badgeFont).horizontalAdvance(badgeText) + UiZoom::s(10));
      const QRect badgeRect(rowRect.right() - badgeWidth - UiZoom::s(10),
                            top, badgeWidth, badgeHeight);
      painter->setPen(Qt::NoPen);
      painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#c62828"))));
      painter->drawRoundedRect(badgeRect, badgeHeight / 2.0, badgeHeight / 2.0);
      painter->setFont(badgeFont);
      painter->setPen(Qt::white);
      painter->drawText(badgeRect, Qt::AlignCenter, badgeText);
      label.setRight(badgeRect.left() - UiZoom::s(8));
    }
}

static void drawStudioAvatar(QPainter*, const QRect&, const QString&, int);

class ConversationListDelegate final : public QStyledItemDelegate {
public:
  explicit ConversationListDelegate(QObject *parent = nullptr)
      : QStyledItemDelegate(parent) {}

  QSize sizeHint(const QStyleOptionViewItem &,
                 const QModelIndex &) const override {
    return QSize(0, UiZoom::s(72));
  }

  // 会话行按实际视口宽度绘制选中背景、头像与预览；行内边距不能叠加 Qt 的滚动条留白。
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    // 上下各留 2px 是行间距；右侧不再内缩——那 6px 会在选中行右边留出一条
    // 空白，看起来像滚动条的位置一直空着。滚动条真的出现时 Qt 已经把它从视口
    // 里扣掉了，这里再缩一次只会让留白更宽。行内文字有自己的右边距，不靠它。
    // 另外这个 6 是裸值，不跟 UiZoom 缩放，放大后留白比例还会失真。
    const QRect rowRect = option.rect.adjusted(0, 2, 0, -2);
    if (option.state & QStyle::State_Selected) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f0f0f0"))));
      painter->drawRoundedRect(rowRect, 0, 0);
    }

    const QString userId = index.data(UserIdRole).toString();
    const QString name = index.data(DisplayNameRole).toString();
    const QString avatarUrl = index.data(AvatarUrlRole).toString();
    const QString preview = index.data(PreviewRole).toString();
    const QString time = index.data(TimeRole).toString();

    const QRect avatarRect(rowRect.left() + UiZoom::s(12),
                           rowRect.top() + UiZoom::s(10), UiZoom::s(40),
                           UiZoom::s(40));
    if (index.data(StudioDeviceRole).isValid()) {
      drawStudioAvatar(painter, avatarRect, index.data(StudioPlatformRole).toString(),
                       index.data(StudioNumberRole).toInt());
    } else if (index.data(IsChatGroupRole).toBool()) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f0f0f0"))));
      painter->drawRoundedRect(avatarRect, UiZoom::s(9), UiZoom::s(9));
      painter->setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#171717"))), UiZoom::s(2)));
      const QPoint center = avatarRect.center();
      painter->drawEllipse(QPoint(center.x() - UiZoom::s(8), center.y() - UiZoom::s(4)),
                           UiZoom::s(4), UiZoom::s(4));
      painter->drawEllipse(QPoint(center.x() + UiZoom::s(7), center.y() - UiZoom::s(4)),
                           UiZoom::s(4), UiZoom::s(4));
      painter->drawArc(QRect(center.x() - UiZoom::s(14), center.y() + UiZoom::s(1),
                             UiZoom::s(28), UiZoom::s(17)), 0, 180 * 16);
    } else if (!drawRemoteAvatar(painter, avatarRect, avatarUrl, UiZoom::s(8),
                          const_cast<QWidget *>(option.widget))) {
      const qreal dpr =
          option.widget ? option.widget->devicePixelRatioF() : 1.0;
      painter->drawPixmap(
          avatarRect.topLeft(),
          defaultContactAvatar(userId, avatarRect.width(), dpr));
    }

    const int textLeft = avatarRect.right() + UiZoom::s(14);
  // 时间列按真实文字宽度测量；短的 HH:mm 为名称让位，长日期也不会被裁切。
    QFont timeFont = option.font;
    timeFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
    const int timeWidth =
        time.isEmpty() ? 0 : QFontMetrics(timeFont).horizontalAdvance(time) + 2;
    const QRect timeRect(rowRect.right() - timeWidth - UiZoom::s(10),
                         rowRect.top() + UiZoom::s(12), timeWidth,
                         UiZoom::s(18));
    const int nameRight = time.isEmpty() ? rowRect.right() - UiZoom::s(12)
                                         : timeRect.left() - UiZoom::s(10);
    const QRect nameRect(textLeft, rowRect.top() + UiZoom::s(12),
                         qMax(0, nameRight - textLeft), UiZoom::s(20));
    const QRect previewRect(textLeft, rowRect.top() + UiZoom::s(41),
                            rowRect.right() - textLeft - UiZoom::s(12),
                            UiZoom::s(18));

    QFont nameFont = option.font;
    nameFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
    nameFont.setWeight(QFont::Medium);
    painter->setFont(nameFont);
    painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#262626"))));
    painter->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(nameFont).elidedText(name, Qt::ElideRight,
                                                        nameRect.width()));

    painter->setFont(timeFont);
    painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#a3a3a3"))));
    painter->drawText(timeRect, Qt::AlignRight | Qt::AlignVCenter, time);

    // 未读红点（钉钉/飞书风格）：预览行右侧画红色圆角计数徽标，99+ 封顶；
    // 打开会话即清零（ChatState::selectPeer），徽标随之消失。
    QRect clippedPreviewRect = previewRect;
    drawUnreadBadge(painter, option, index, rowRect, previewRect.top(), clippedPreviewRect);

    QFont previewFont = option.font;
    previewFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Detail));
    painter->setFont(previewFont);
    painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))));
    painter->drawText(
        clippedPreviewRect, Qt::AlignLeft | Qt::AlignVCenter,
        QFontMetrics(previewFont)
            .elidedText(preview, Qt::ElideRight, clippedPreviewRect.width()));

    painter->restore();
  }
};

// 通讯录分组表头的行高。比联系人行矮一截：它是分隔物，不是内容，
// 做成同高会让一列看起来全是等价的条目，反而看不出层次。
constexpr int kContactGroupHeaderHeight = 30;

// Draw the same 32-unit robot as Studio without rasterizing at a fixed DPI.
// Only the raw Studio session ID selects a color; the local room key is scoped
// to the receiving device and must not affect the avatar.
class StudioSessionIcon final : public QWidget {
public:
  StudioSessionIcon(const QString& sessionId, QWidget* parent)
      : QWidget(parent), colors_(maiStudioSessionColors(sessionId.toUtf8().constData())) {
    setObjectName("studioSessionIcon");
    setFixedSize(UiZoom::s(36), UiZoom::s(36));
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.scale(width() / 36.0, height() / 36.0);
    painter.setBrush(QColor::fromRgb(colors_.background));
    painter.drawRoundedRect(QRectF(0, 0, 36, 36), 10, 10);
    painter.translate(3, 3);
    painter.scale(30.0 / 32, 30.0 / 32);
    painter.setBrush(QColor::fromRgb(colors_.foreground));
    painter.drawRect(QRectF(15, 4, 2, 6));
    painter.drawEllipse(QPointF(16, 4), 2.4, 2.4);
    painter.drawRoundedRect(QRectF(3, 8, 26, 20), 8, 8);
    painter.drawRoundedRect(QRectF(0, 14, 32, 8), 3, 3);
    painter.setBrush(QColor(20, 34, 73, 158));
    painter.drawRoundedRect(QRectF(6, 12, 20, 12), 6, 6);
    painter.setBrush(Qt::white);
    for (const double x : {10.75, 18.75})
      painter.drawRoundedRect(QRectF(x, 15.35, 2.5, 5.5), 1.25, 1.25);
  }

private:
  const MaiStudioSessionColors colors_;
};

// Studio computers use the authenticated platform rather than the ordinary
// avatar atlas. Keep the number on the icon, away from the red unread count.
static void drawStudioAvatar(QPainter *painter, const QRect &rect, const QString &platform, int number) {
  const bool mac = platform == "mac" || platform == "macos";
  const bool windows = platform == "windows";
  const QColor light(mac ? "#666e82" : windows ? "#17abff" : "#1aae96");
  const QColor dark(mac ? "#1a1f2b" : windows ? "#054fdb" : "#055959");
  painter->save();
  painter->translate(rect.topLeft());
  painter->scale(rect.width() / 40.0, rect.height() / 40.0);
  painter->setPen(Qt::NoPen);
  QLinearGradient fill(0, 0, 40, 40);
  fill.setColorAt(0, light);
  fill.setColorAt(1, dark);
  painter->setBrush(fill);
  painter->drawRoundedRect(QRectF(0, 0, 40, 40), 10, 10);
  painter->save();
  const qreal center = number ? 18 : 20;
  painter->translate(center, center);
  painter->setBrush(Qt::white);
  if (mac) {
    // Use vector paths on both desktop hosts, including Windows where
    // platform-specific Apple font characters are not generally available.
    const qreal scale = number ? 22.0 / 24 : 1.0;
    painter->scale(scale, scale);
    QPainterPath mark;
    mark.moveTo(0, -6.3);
    mark.cubicTo(-0.4, -9.1, 2.2, -11.8, 5.0, -12);
    mark.cubicTo(5.1, -9.2, 2.6, -6.3, 0, -6.3);
    mark.moveTo(0, -4.9);
    mark.cubicTo(-2.1, -5.0, -3.0, -6.5, -6.1, -5.6);
    mark.cubicTo(-11.9, -3.6, -10.0, 5.4, -6.4, 10.0);
    mark.cubicTo(-3.9, 13.4, -2.7, 10.7, 0.1, 10.7);
    mark.cubicTo(3.1, 10.7, 4.2, 13.0, 6.5, 10.4);
    mark.cubicTo(8.1, 8.6, 9.2, 6.8, 9.9, 4.6);
    mark.cubicTo(5.7, 2.8, 5.5, -1.5, 8.8, -3.8);
    mark.cubicTo(5.6, -7.8, 2.3, -5.0, 0, -4.9);
    painter->drawPath(mark);
  } else if (windows) {
    const int side = number ? 9 : 10;
    for (int x : {-side - 1, 1})
      for (int y : {-side - 1, 1})
        painter->drawRect(QRectF(x, y, side, side));
  } else {
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(Qt::white, 2, Qt::SolidLine, Qt::RoundCap));
    painter->drawRoundedRect(QRectF(-11, -9, 22, 15), 2, 2);
    painter->drawLine(0, 6, 0, 10);
    painter->drawLine(-5, 10, 5, 10);
  }
  painter->restore();
  if (number > 0) {
    const auto text = QString::number(number);
    auto font = painter->font();
    font.setPixelSize(11);
    font.setBold(true);
    painter->setFont(font);
    const int width = qMax(16, QFontMetrics(font).horizontalAdvance(text) + 6);
    const QRectF badge(42 - width, 26, width, 16);
    auto border = dark;
    border.setAlphaF(0.38);
    painter->setPen(QPen(border, 1));
    painter->setBrush(Qt::white);
    painter->drawRoundedRect(badge, 8, 8);
    painter->setPen(dark);
    painter->drawText(badge, Qt::AlignCenter, text);
  }
  painter->restore();
}

class ContactListDelegate final : public QStyledItemDelegate {
public:
  explicit ContactListDelegate(QObject *parent = nullptr)
      : QStyledItemDelegate(parent) {}

  QSize sizeHint(const QStyleOptionViewItem &,
                 const QModelIndex &index) const override {
    if (index.data(IsGroupHeaderRole).toBool()) {
      return QSize(0, UiZoom::s(kContactGroupHeaderHeight));
    }
    return QSize(0, UiZoom::s(54));
  }

  // 联系人行与分组标题共用委托，先按角色分流，避免把不可选表头绘成普通联系人。
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    if (index.data(IsGroupHeaderRole).toBool()) {
      paintGroupHeader(painter, option, index);
      return;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    // 上下各留 2px 是行间距；右侧不再内缩——那 6px 会在选中行右边留出一条
    // 空白，看起来像滚动条的位置一直空着。滚动条真的出现时 Qt 已经把它从视口
    // 里扣掉了，这里再缩一次只会让留白更宽。行内文字有自己的右边距，不靠它。
    // 另外这个 6 是裸值，不跟 UiZoom 缩放，放大后留白比例还会失真。
    const QRect rowRect = option.rect.adjusted(0, 2, 0, -2);
    if (option.state & QStyle::State_Selected) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f0f0f0"))));
      painter->drawRoundedRect(rowRect, 0, 0);
    }

    const QString userId = index.data(UserIdRole).toString();
    const QString name = index.data(DisplayNameRole).toString();
    const QString avatarUrl = index.data(AvatarUrlRole).toString();
    // 属于某个分组的人往里缩一格；没有分组的人留在分组标题那一层。
    // 不这么做的话，排在最后一个分组后面的散人看起来就像那个分组的成员——
    // 唯一能纠正这个误会的只有标题右边那个人数，代价太大了。
    const int indent =
        index.data(GroupNameRole).toString().isEmpty() ? 0 : UiZoom::s(14);
    const QRect avatarRect(rowRect.left() + UiZoom::s(12) + indent,
                           rowRect.top() + UiZoom::s(7), UiZoom::s(36),
                           UiZoom::s(36));
    if (index.data(StudioDeviceRole).isValid()) {
      drawStudioAvatar(painter, avatarRect, index.data(StudioPlatformRole).toString(),
                       index.data(StudioNumberRole).toInt());
    } else if (!drawRemoteAvatar(painter, avatarRect, avatarUrl, UiZoom::s(8),
                                 const_cast<QWidget *>(option.widget))) {
      const qreal dpr =
          option.widget ? option.widget->devicePixelRatioF() : 1.0;
      painter->drawPixmap(
          avatarRect.topLeft(),
          defaultContactAvatar(userId, avatarRect.width(), dpr));
    }

    const int textLeft = avatarRect.right() + UiZoom::s(14);
    QRect nameRect(textLeft, rowRect.top(),
                         rowRect.right() - textLeft - UiZoom::s(12),
                         rowRect.height());

    drawUnreadBadge(painter, option, index, rowRect, rowRect.center().y() - UiZoom::s(9), nameRect);
    QFont nameFont = option.font;
    nameFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
    nameFont.setWeight(QFont::Medium);
    painter->setFont(nameFont);
    painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#262626"))));
    painter->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(nameFont).elidedText(name, Qt::ElideRight,
                                                        nameRect.width()));

    painter->restore();
  }

private:
  // 分组标题只承担导航和分隔；悬停可以提示位置，但不显示选中状态。
  void paintGroupHeader(QPainter *painter, const QStyleOptionViewItem &option,
                        const QModelIndex &index) const {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect rowRect = option.rect.adjusted(0, 0, -6, 0);
    // 表头不画选中底色：它不是可选中的行，画了会让人以为自己"选中"了一个分组。
    if (option.state & QStyle::State_MouseOver) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f5f5f5"))));
      painter->drawRoundedRect(rowRect, UiZoom::s(4), UiZoom::s(4));
    }

    const bool collapsed = index.data(GroupCollapsedRole).toBool();
    // 三角形箭头：展开朝下、折叠朝右，和绝大多数树形控件的习惯一致。
    const int arrowSize = UiZoom::s(8);
    const QPointF center(rowRect.left() + UiZoom::s(14),
                         rowRect.center().y() + 0.5);
    QPolygonF arrow;
    if (collapsed) {
      arrow << QPointF(center.x() - arrowSize / 3.0,
                       center.y() - arrowSize / 2.0)
            << QPointF(center.x() - arrowSize / 3.0,
                       center.y() + arrowSize / 2.0)
            << QPointF(center.x() + arrowSize * 2 / 3.0, center.y());
    } else {
      arrow << QPointF(center.x() - arrowSize / 2.0,
                       center.y() - arrowSize / 3.0)
            << QPointF(center.x() + arrowSize / 2.0,
                       center.y() - arrowSize / 3.0)
            << QPointF(center.x(), center.y() + arrowSize * 2 / 3.0);
    }
    painter->setPen(Qt::NoPen);
    painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#a3a3a3"))));
    painter->drawPolygon(arrow);

    QFont titleFont = option.font;
    titleFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
    titleFont.setWeight(QFont::Medium);
    painter->setFont(titleFont);
    painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))));

    const QString title = index.data(DisplayNameRole).toString();
    const QString count = QString::number(index.data(GroupCountRole).toInt());
    const QFontMetrics metrics(titleFont);
    const int countWidth = metrics.horizontalAdvance(count);
    const int textLeft = rowRect.left() + UiZoom::s(26);
    const int textRight =
        rowRect.right() - UiZoom::s(12) - countWidth - UiZoom::s(8);
    const QRect titleRect(textLeft, rowRect.top(),
                          qMax(0, textRight - textLeft), rowRect.height());
    painter->drawText(
        titleRect, Qt::AlignLeft | Qt::AlignVCenter,
        metrics.elidedText(title, Qt::ElideRight, titleRect.width()));
    // 人数右对齐。折叠之后这是唯一还能看出组里有没有人的线索。
    const QRect countRect(textRight, rowRect.top(), countWidth + UiZoom::s(8),
                          rowRect.height());
    painter->setPen(UiPalette::resolveColor(QColor(QStringLiteral("#a3a3a3"))));
    painter->drawText(countRect, Qt::AlignRight | Qt::AlignVCenter, count);

    painter->restore();
  }
};

enum class LineIconKind {
  Connector = 100,
  Messages = 1,
  Cloud,
  Contacts,
  Settings,
  Search,
  Add,
  More,
  Copy,
  Preview,
  Download,
  Link,
  SelectAll,
  Trash,
  Forward,
  Screen,           // 远程桌面：显示器轮廓 + 底座
  ScreenConnecting, // 连接中：显示器内三点
  ScreenDisconnect, // 已连接，点击断开：显示器内叉
  Send,
  Assistant, // 创作中心：带播放符号的场记板，强调图片和视频创作。
  Preferences, // 应用设置齿轮；与既有“我的”图标及枚举值分开。
  Refresh,
};

int lineIconKindValue(LineIconKind kind) { return static_cast<int>(kind); }

LineIconKind lineIconKindFromValue(int value) {
  switch (static_cast<LineIconKind>(value)) {
  case LineIconKind::Connector:
  case LineIconKind::Messages:
  case LineIconKind::Cloud:
  case LineIconKind::Contacts:
  case LineIconKind::Settings:
  case LineIconKind::Search:
  case LineIconKind::Add:
  case LineIconKind::More:
  case LineIconKind::Copy:
  case LineIconKind::Preview:
  case LineIconKind::Download:
  case LineIconKind::Link:
  case LineIconKind::SelectAll:
  case LineIconKind::Trash:
  case LineIconKind::Forward:
  case LineIconKind::Screen:
  case LineIconKind::ScreenConnecting:
  case LineIconKind::ScreenDisconnect:
  case LineIconKind::Send:
  case LineIconKind::Assistant:
  case LineIconKind::Preferences:
  case LineIconKind::Refresh:
    return static_cast<LineIconKind>(value);
  }
  return LineIconKind::Messages;
}

QIcon makeLineIcon(LineIconKind kind, const QColor &color) {
  constexpr int kRender = 48;
  QPixmap pixmap(kRender, kRender);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(color, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);

  switch (kind) {
  case LineIconKind::Connector:
    // A plug keeps this distinct from the remote desktop and Creator.
    painter.drawLine(17, 6, 17, 16);
    painter.drawLine(31, 6, 31, 16);
    painter.drawLine(8, 16, 40, 16);
    painter.drawPath([] {
      QPainterPath plug;
      plug.moveTo(12,16);
      plug.lineTo(12,23);
      plug.cubicTo(12,39,36,39,36,23);
      plug.lineTo(36,16);
      return plug;
    }());
    painter.drawLine(24, 35, 24, 42);
    break;
  case LineIconKind::Messages:
    painter.drawRoundedRect(QRectF(10, 12, 28, 22), 6, 6);
    painter.drawLine(QPointF(17, 20), QPointF(31, 20));
    painter.drawLine(QPointF(17, 27), QPointF(27, 27));
    painter.drawLine(QPointF(18, 34), QPointF(14, 40));
    break;
  case LineIconKind::Cloud: {
    QPainterPath cloud;
    cloud.moveTo(14, 36);
    cloud.cubicTo(7, 36, 6, 29, 10, 25);
    cloud.cubicTo(10, 20, 14, 16, 19, 16);
    cloud.cubicTo(22, 10, 28, 9, 33, 14);
    cloud.cubicTo(35, 16, 36, 18, 37, 21);
    cloud.cubicTo(43, 23, 43, 31, 38, 35);
    cloud.quadTo(36, 36, 33, 36);
    cloud.closeSubpath();
    painter.drawPath(cloud);
    break;
  }
  case LineIconKind::Contacts:
    painter.drawEllipse(QRectF(18, 10, 12, 12));
    painter.drawArc(QRectF(13, 21, 22, 18), 28 * 16, 124 * 16);
    painter.drawEllipse(QRectF(30, 15, 8, 8));
    painter.drawArc(QRectF(27, 24, 16, 13), 20 * 16, 105 * 16);
    break;
  case LineIconKind::Settings:
  case LineIconKind::Preferences:
    painter.drawEllipse(QRectF(17, 17, 14, 14));
    painter.drawLine(QPointF(24, 7), QPointF(24, 12));
    painter.drawLine(QPointF(24, 36), QPointF(24, 41));
    painter.drawLine(QPointF(7, 24), QPointF(12, 24));
    painter.drawLine(QPointF(36, 24), QPointF(41, 24));
    painter.drawLine(QPointF(12, 12), QPointF(16, 16));
    painter.drawLine(QPointF(32, 32), QPointF(36, 36));
    painter.drawLine(QPointF(36, 12), QPointF(32, 16));
    painter.drawLine(QPointF(16, 32), QPointF(12, 36));
    break;
  case LineIconKind::Search:
    painter.drawEllipse(QRectF(11, 11, 20, 20));
    painter.drawLine(QPointF(29, 29), QPointF(38, 38));
    break;
  case LineIconKind::Screen:
    // 显示器：圆角屏幕 + 底座横杠，16px 下轮廓依然清晰。
    painter.drawRoundedRect(QRectF(9, 12, 30, 21), 3, 3);
    painter.drawLine(QPointF(24, 33), QPointF(24, 37));
    painter.drawLine(QPointF(17, 38), QPointF(31, 38));
    break;
  case LineIconKind::ScreenConnecting:
    // 同一台显示器 + 屏内三点：与就绪态形状一致，只有内部符号变化，
    // 避免图标整体跳动造成"换了个按钮"的错觉。
    painter.drawRoundedRect(QRectF(9, 12, 30, 21), 3, 3);
    painter.drawLine(QPointF(24, 33), QPointF(24, 37));
    painter.drawLine(QPointF(17, 38), QPointF(31, 38));
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(QRectF(16, 20, 5, 5));
    painter.drawEllipse(QRectF(21.5, 20, 5, 5));
    painter.drawEllipse(QRectF(27, 20, 5, 5));
    break;
  case LineIconKind::ScreenDisconnect:
    // 屏内打叉 = 点击断开。
    painter.drawRoundedRect(QRectF(9, 12, 30, 21), 3, 3);
    painter.drawLine(QPointF(24, 33), QPointF(24, 37));
    painter.drawLine(QPointF(17, 38), QPointF(31, 38));
    painter.drawLine(QPointF(18, 17), QPointF(30, 28));
    painter.drawLine(QPointF(30, 17), QPointF(18, 28));
    break;
  case LineIconKind::Refresh:
    painter.drawArc(QRectF(8, 8, 32, 32), 40 * 16, 280 * 16);
    painter.drawLine(37, 7, 37, 15);
    painter.drawLine(37, 15, 28, 15);
    break;
  case LineIconKind::Add:
    painter.drawLine(QPointF(24, 13), QPointF(24, 35));
    painter.drawLine(QPointF(13, 24), QPointF(35, 24));
    break;
  case LineIconKind::More:
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(QRectF(13, 21, 6, 6));
    painter.drawEllipse(QRectF(21, 21, 6, 6));
    painter.drawEllipse(QRectF(29, 21, 6, 6));
    break;
  case LineIconKind::Copy:
    return MessageContextMenu::icon(MessageContextMenu::Icon::Copy, color);
  case LineIconKind::Preview: return ConversationMessageActions::icon(ConversationMessageActions::Icon::Preview, color);
  case LineIconKind::Download:
      return ConversationMessageActions::icon(ConversationMessageActions::Icon::Download, color);
  case LineIconKind::Link: return ConversationMessageActions::icon(ConversationMessageActions::Icon::Link, color);
  case LineIconKind::SelectAll:
    return MessageContextMenu::icon(MessageContextMenu::Icon::SelectAll, color);
  case LineIconKind::Trash:
    // 垃圾桶：提手 + 顶沿 + 桶身 + 两道内槽。
    painter.drawPolyline(QPolygonF(
        {QPointF(18, 12), QPointF(18, 8), QPointF(30, 8), QPointF(30, 12)}));
    painter.drawLine(QPointF(9, 13), QPointF(39, 13));
    painter.drawRoundedRect(QRectF(14, 13, 20, 26), 3, 3);
    painter.drawLine(QPointF(21, 20), QPointF(21, 33));
    painter.drawLine(QPointF(27, 20), QPointF(27, 33));
    break;
  case LineIconKind::Forward: return ConversationMessageActions::icon(ConversationMessageActions::Icon::Forward, color);
  case LineIconKind::Assistant: {
    // 图标资源缺失时仍绘制同一场记板轮廓，避免退回旧的星光符号。
    painter.drawRoundedRect(QRectF(8, 17, 32, 24), 4, 4);
    QPainterPath clapper;
    clapper.moveTo(8, 17);
    clapper.lineTo(7, 13);
    clapper.quadTo(6, 9, 10, 8);
    clapper.lineTo(35, 3);
    clapper.quadTo(39, 2, 40, 6);
    clapper.lineTo(41, 10);
    clapper.closeSubpath();
    painter.drawPath(clapper);
    painter.drawLine(QPointF(16, 7), QPointF(22, 15));
    painter.drawLine(QPointF(28, 5), QPointF(34, 13));
    painter.drawPolygon(QPolygonF({QPointF(20, 24), QPointF(29, 30),
                                   QPointF(20, 36)}));
    break;
  }
  case LineIconKind::Send:
    // 纸飞机：常见的消息发送语义，缩小到按钮尺寸后仍保持清晰轮廓。
    painter.drawPolygon(QPolygonF({
        QPointF(8, 22),
        QPointF(40, 8),
        QPointF(30, 40),
        QPointF(23, 28),
    }));
    painter.drawLine(QPointF(8, 22), QPointF(23, 28));
    painter.drawLine(QPointF(23, 28), QPointF(40, 8));
    break;
  }
  painter.end();
  return QIcon(pixmap);
}

QString navIconResource(LineIconKind kind) {
  switch (kind) {
  case LineIconKind::Messages:
    return QStringLiteral(":/maichat/icons/message-circle.svg");
  case LineIconKind::Cloud:
    return QStringLiteral(":/maichat/icons/cloud.svg");
  case LineIconKind::Assistant:
    return QStringLiteral(":/maichat/icons/creative-studio.svg");
  case LineIconKind::Connector:
    // Use the same outline/filled pair as the other rail items. The
    // add-contact menu continues to use the neutral painter outline.
    return QStringLiteral(":/maichat/icons/connector.svg");
  case LineIconKind::Contacts:
    return QStringLiteral(":/maichat/icons/users.svg");
  case LineIconKind::Screen:
    return QStringLiteral(":/maichat/icons/device-desktop.svg");
  case LineIconKind::Settings:
    return QStringLiteral(":/maichat/icons/user-circle.svg");
  case LineIconKind::Preferences:
    return QStringLiteral(":/maichat/icons/settings.svg");
  case LineIconKind::Send:
    return QStringLiteral(":/maichat/icons/arrow-up.svg");
  default:
    return {};
  }
}

QColor navIconColor() {
  // Inactive navigation stays neutral. The selected instance adds its own
  // blue ramp below; shared line icons and Send keep their existing colors.
  return UiPalette::secondary();
}

QIcon makeNavIcon(LineIconKind kind, const QColor &color, bool filled = false) {
  QString resource = navIconResource(kind);
  if (filled && !resource.isEmpty())
    resource.replace(QStringLiteral(".svg"), QStringLiteral("-filled.svg"));
  if (resource.isEmpty())
    return makeLineIcon(kind, color);

  QFile file(resource);
  if (!file.open(QIODevice::ReadOnly))
    return makeLineIcon(kind, color);
  QByteArray svg = file.readAll();
  svg.replace("currentColor", color.name(QColor::HexRgb).toUtf8());
  QSvgRenderer renderer(svg);
  if (!renderer.isValid())
    return makeLineIcon(kind, color);

  constexpr int kRender = 48;
  QPixmap pixmap(kRender, kRender);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  renderer.render(&painter, QRectF(0, 0, kRender, kRender));
  return QIcon(pixmap);
}

QPushButton *makeNavButton(const QString &title, const QString &objectName,
                           QWidget *parent) {
  // 只留图标，不显示文字。文字改挂 tooltip 与 accessibleName：纯图标对
  // 「远程」「设置」这类不常点的入口本来就不好认，去掉文字后必须留个说明，
  // accessibleName 同时让读屏软件和测试仍能按名字找到它。
  auto *button = new QPushButton(parent);
  button->setObjectName(objectName);
  button->setToolTip(title);
  button->setAccessibleName(title);
  button->setCursor(Qt::PointingHandCursor);
  return button;
}

void applyNavButtonIcon(QPushButton *button, bool selected) {
  const QVariant rawKind = button->property("navIconKind");
  if (!rawKind.isValid())
    return;
  const LineIconKind kind = lineIconKindFromValue(rawKind.toInt());
  if (!selected) {
    button->setIcon(makeNavIcon(kind, navIconColor(), false));
    return;
  }
  QPixmap glyph = makeNavIcon(kind, Qt::white, true).pixmap(QSize(48, 48));
  QLinearGradient ramp(0, 0, 0, glyph.height() / glyph.devicePixelRatioF());
  ramp.setColorAt(0, QColor(QStringLiteral("#1597d4")));
  ramp.setColorAt(1, QColor(QStringLiteral("#2563db")));
  QPainter painter(&glyph);
  painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
  painter.fillRect(glyph.rect(), ramp);
  painter.end();
  button->setIcon(QIcon(glyph));
}

// 只在绘制时省略长昵称，切换好友或调整宽度后仍可读取完整名称。
class ChatTitleLabel final : public QLabel {
public:
  explicit ChatTitleLabel(QWidget *parent) : QLabel(parent) {
    setTextFormat(Qt::PlainText);
    setAlignment(Qt::AlignCenter);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine,
                     fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
  }
};

// 两侧为两个远程按钮预留相同宽度，返回按钮显隐时标题仍对齐整个聊天区。
void sizeChatHeader(QGridLayout *layout) {
  const int gap = UiZoom::s(12);
  const int side = 2 * UiZoom::s(28) + 2 * gap;
  layout->setContentsMargins(UiZoom::s(28), UiZoom::s(8), UiZoom::s(28), UiZoom::s(8));
  layout->setHorizontalSpacing(0);
  layout->setColumnMinimumWidth(0, side);
  layout->setColumnMinimumWidth(2, side);
}

// 聊天标题栏使用飞书式无边框图标按钮。
QPushButton *makeHeaderIconButton(LineIconKind kind, const QString &tooltip,
                                  QWidget *parent) {
  auto *button = new QPushButton(parent);
  button->setObjectName(QStringLiteral("headerIconButton"));
  button->setProperty("chatHeaderIcon", true);
  button->setIcon(makeLineIcon(kind, UiPalette::resolveColor(QColor(QStringLiteral("#525252")))));
  button->setIconSize(QSize(17, 17));
  button->setToolTip(tooltip);
  button->setCursor(Qt::PointingHandCursor);
  return button;
}

// 附件右键菜单统一图标色（与聊天头部图标一致）。
const QColor kMenuIconColor(QStringLiteral("#525252"));

// 飞书式消息右键菜单：白底圆角卡片、条目悬浮淡蓝高亮、分组分隔线。
// QMenu 是原生弹窗，QSS 圆角需要无边框 + 透明底配合，否则圆角外露出直角底色。
void applyMessageContextMenuStyle(QMenu &menu) {
  MessageContextMenu::applyStyle(menu);
}

// 文本气泡右键菜单：复制（有选区复制选区，否则复制渲染后的整条消息）/
// 复制原始数据（保留 Markdown 源语法）/ 复制链接（点在链接上时出现）/ 全选。
// 样式与图片/文件气泡的菜单一致。
QString conversationMarkdownPreview(const QString &source) {
// 仅在 UI 线程、条目委托的绘制路径之外解析；限制输入和缓存开销，
// 避免很长的 Agent 回复拖慢每次列表刷新。
  static QCache<QString, QString> cache(2 * 1024 * 1024);
  QString input = source.left(8192);
  if (!input.isEmpty() && QChar(input.back()).isHighSurrogate())
    input.chop(1);
  if (const auto *cached = cache.object(input))
    return *cached;
  // 原来是「渲染成 HTML → 塞进 QTextDocument → 再把文字抠出来」，绕了一大圈，
  // 只为了把 **粗体** 的星号去掉。块树自己就能摊平成纯文本，少一条渲染路径。
  QString result = MarkdownDocument::parse(input).plainText().simplified();
  result = PreviewText::truncate(result);
  cache.insert(input, new QString(result),
               (input.size() + result.size()) * 2 + 1);
  return result;
}

QString latestMessageText(const RemoteIMMessage *message) {
  if (!message)
    return QStringLiteral("暂无消息");
  if (message->hasImage || message->hasFile || message->hasVideo ||
      message->hasVoice) {
    QString text = message->text;
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return text;
  }
  const QString preview = conversationMarkdownPreview(message->text);
  return preview.isEmpty() ? QStringLiteral("新消息") : preview;
}

QString relativeMessageTimeText(qint64 createdAtMillis) {
  const QDateTime messageTime = QDateTime::fromMSecsSinceEpoch(createdAtMillis);
  const QDate messageDate = messageTime.date();
  const QDate today = QDate::currentDate();
  if (messageDate == today)
    return messageTime.toString(QStringLiteral("HH:mm"));
  if (messageDate == today.addDays(-1))
    return QStringLiteral("昨天 ") +
           messageTime.toString(QStringLiteral("HH:mm"));
  return messageTime.toString(QStringLiteral("M 月 d 日 HH:mm"));
}

// 会话列表使用紧凑时间戳：今天显示时分，昨天及更早显示日期，
// 让窄时间列仍有空间容纳联系人名称。
// 时间文本不能被裁成残字，例如“昨天 14:30”不能只剩“天 14:30”。
QString conversationListTimeText(qint64 createdAtMillis) {
  if (createdAtMillis <= 0)
    return QString();
  const QDateTime messageTime = QDateTime::fromMSecsSinceEpoch(createdAtMillis);
  const QDate messageDate = messageTime.date();
  const QDate today = QDate::currentDate();
  if (messageDate == today)
    return messageTime.toString(QStringLiteral("HH:mm"));
  if (messageDate == today.addDays(-1))
    return QStringLiteral("昨天");
  if (messageDate.year() == today.year())
    return messageTime.toString(QStringLiteral("M月d日"));
  return messageTime.toString(QStringLiteral("yyyy/M/d"));
}

QString latestMessageTime(const RemoteIMMessage *message) {
  return message ? conversationListTimeText(message->createdAtMillis)
                 : QString();
}

QString messageTimeText(const RemoteIMMessage &message) {
  return relativeMessageTimeText(message.createdAtMillis);
}

using namespace ConversationMessageFile;

// 输入框里内联附件的资源名前缀：QTextEdit
// 只认得住一个「资源名」，把类型编码进去 是这里区分图片 / 文件 /
// 视频的唯一手段（图片没有前缀，资源名就是原路径）。
const QString kComposerFilePrefix = QStringLiteral("pending-file://");
const QString kComposerVideoPrefix = QStringLiteral("pending-video://");

bool hasValidGitDiffIntegrity(const RemoteIMFileAttachment &attachment) {
  const QRegularExpression pattern(QStringLiteral("-([0-9a-f]{64})\\.html$"));
  const QRegularExpressionMatch match =
      pattern.match(attachment.fileName.toLower());
  if (!match.hasMatch())
    return false;
  QFile file(attachment.localPath);
  if (!file.open(QIODevice::ReadOnly))
    return false;
  const QByteArray actual =
      QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256)
          .toHex();
  return actual == match.captured(1).toLatin1();
}



QString readTextFile(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return QStringLiteral("文件暂不可预览");
  }
  return QString::fromUtf8(file.readAll());
}

} // namespace

namespace {

// 此处只给新会话和旧空值会话提供初始化默认；会话选择由核心持久化。
// 模型凭据领取后仅驻留当前进程内存，实际协议按请求的型号选路。
// Model routes are shared by catalog restoration and explicit creation.
// Credentials are resolved by the host binding for the selected provider.
MaiConversationModelState desktopCreatorModels() {
  MaiConversationModelState models;
  models.modelId = "deepseek-flash";
  for (const auto& id : DesktopAccountModelClient::supportedModels()) {
    MaiConversationModelOption option;
    option.id = id.toStdString();
    option.title = DesktopAccountModelClient::displayName(id).toStdString();
    option.providerTitle = DesktopAccountModelClient::providerTitle(id).toStdString();
    models.choices.push_back(std::move(option));
  }
  return models;
}

DesktopAccountModelClient::Config desktopModelEndpoints() {
  DesktopAccountModelClient::Config endpoints;
  endpoints.glmBaseUrl = QStringLiteral("https://open.bigmodel.cn/api/v1");
  endpoints.deepseekBaseUrl = QStringLiteral("https://api.deepseek.com");
  endpoints.openrouterBaseUrl = QStringLiteral("https://openrouter.ai/api/v1");
  endpoints.openaiBaseUrl = QStringLiteral("https://api.openai.com/v1");
  return endpoints;
}

#ifdef Q_OS_WIN
// Keep the perimeter independent of page layouts and hit testing. In particular,
// adding transparent outer margins would shrink maximized content and turn the
// native resize strip into a visible gutter. The compositor owns the soft shadow.
class WindowBoundaryOutline final : public QWidget {
public:
  explicit WindowBoundaryOutline(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("windowBoundaryOutline"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
  }

  void setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    update();
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    const QColor color = active_ ? QColor(163, 163, 163) : QColor(212, 212, 212);
    painter.fillRect(QRect(0, 0, width(), 1), color);
    painter.fillRect(QRect(0, height() - 1, width(), 1), color);
    painter.fillRect(QRect(0, 0, 1, height()), color);
    painter.fillRect(QRect(width() - 1, 0, 1, height()), color);
  }

private:
  bool active_ = false;
};

void configureWindowsWindowShadow(QWidget* window) {
  // Resolve DWM at runtime: the UI target does not gain a platform library
  // dependency, and a missing compositor leaves the opaque client frame intact.
  struct DwmApi {
    HMODULE module = LoadLibraryW(L"dwmapi.dll");
    decltype(&DwmSetWindowAttribute) setAttribute = module
        ? reinterpret_cast<decltype(&DwmSetWindowAttribute)>(GetProcAddress(module, "DwmSetWindowAttribute"))
        : nullptr;
    decltype(&DwmExtendFrameIntoClientArea) extendFrame = module
        ? reinterpret_cast<decltype(&DwmExtendFrameIntoClientArea)>(GetProcAddress(module, "DwmExtendFrameIntoClientArea"))
        : nullptr;
    ~DwmApi() { if (module) FreeLibrary(module); }
  };
  static const DwmApi api;
  if (!api.setAttribute || !api.extendFrame) return;
  const HWND handle = reinterpret_cast<HWND>(window->winId());
  const DWMNCRENDERINGPOLICY policy = DWMNCRP_ENABLED;
  api.setAttribute(handle, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
  // A one-physical-pixel extended frame lets DWM retain its native external
  // shadow after NCCALCSIZE removes the caption. The client stays fully opaque.
  const int edge = window->isMaximized() || window->isFullScreen() ? 0 : 1;
  const MARGINS margins{edge, edge, edge, edge};
  api.extendFrame(handle, &margins);
}

// Caption glyphs remain vector lines at any UiZoom/DPI. The maximize button also
// receives native hover/press feedback when Windows recognizes its Snap target.
class WindowCaptionButton final : public QPushButton {
public:
  enum class Action { Minimize, Maximize, Close };
  WindowCaptionButton(Action action, QWidget* parent)
      : QPushButton(parent), action_(action) {
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::ArrowCursor);
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    // Close keeps the idle appearance on hover; an explicit press still gets
    // feedback so the destructive action remains visibly distinct.
    const bool hovered = action_ != Action::Close &&
                         (underMouse() || property("captionHovered").toBool());
    const bool pressed = isDown() || property("captionPressed").toBool();
    if (hovered || pressed) {
      painter.fillRect(rect(), action_ == Action::Close
          ? QColor("#c62828")
          : QColor(pressed ? "#dedede" : "#f0f0f0"));
    }
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal glyph = UiZoom::s(10);
    const QRectF mark((width() - glyph) / 2.0, (height() - glyph) / 2.0,
                      glyph, glyph);
    painter.setPen(QPen(action_ == Action::Close && pressed
                            ? QColor(Qt::white) : QColor("#525252"),
                        qMax(1.0, UiZoom::factor())));
    if (action_ == Action::Minimize) {
      painter.drawLine(QPointF(mark.left(), mark.center().y()),
                       QPointF(mark.right(), mark.center().y()));
    } else if (action_ == Action::Close) {
      painter.drawLine(mark.topLeft(), mark.bottomRight());
      painter.drawLine(mark.topRight(), mark.bottomLeft());
    } else if (window()->isMaximized()) {
      const qreal offset = UiZoom::s(2);
      const QRectF front = mark.adjusted(0, offset, -offset, 0);
      painter.drawLine(mark.topLeft() + QPointF(offset, 0), mark.topRight());
      painter.drawLine(mark.topRight(), mark.bottomRight() - QPointF(0, offset));
      painter.drawLine(mark.topLeft() + QPointF(offset, 0), front.topLeft() + QPointF(offset, 0));
      painter.drawRect(front);
    } else {
      painter.drawRect(mark);
    }
  }

private:
  Action action_;
};

void configureWindowsTitleBar(QWidget* window) {
  const HWND handle = reinterpret_cast<HWND>(window->winId());
  const LONG_PTR before = GetWindowLongPtrW(handle, GWL_STYLE);
  const LONG_PTR after = (before | WS_THICKFRAME | WS_SYSMENU |
                          WS_MINIMIZEBOX | WS_MAXIMIZEBOX) & ~WS_CAPTION;
  if (before == after) return;
  // Keep the system move/size loop and Snap semantics while NCCALCSIZE removes
  // the native top strip. Maximized bounds are constrained below to rcWork.
  SetWindowLongPtrW(handle, GWL_STYLE, after);
  SetWindowPos(handle, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}
#endif

} // namespace

MainWindow::MainWindow(RemoteIMApplication &app, QWidget *parent)
    : MainWindow(app, 0, parent) {}

MainWindow::MainWindow(RemoteIMApplication& app, DesktopScreenCaptureControl& captureControl,
                       QWidget* parent)
    : MainWindow(app, 0, parent, &captureControl) {}

MainWindow::MainWindow(
    RemoteIMApplication &app, int imSdkAppId,
    QWidget *parent, DesktopScreenCaptureControl* captureControl,
    std::function<QPair<QString, QString>()> initialMediaAccess,
    std::function<DesktopVideoCircleAccess()> initialVideoAccess)
    : QMainWindow(parent), app_(app), imSdkAppId_(imSdkAppId),
      notificationTracker_(QDateTime::currentMSecsSinceEpoch()) {
  studio_ = new StudioSessions(app_.client(), this);
  mediaServiceAccessProvider_ = std::move(initialMediaAccess);
  videoCircleAccessProvider_ = std::move(initialVideoAccess);
  Q_INIT_RESOURCE(resources);
  // 缩放只作用于主界面：登录窗（先于此构造）保持设计尺寸，
  // 进入主界面时才把全局字体切到基准 16px × 倍率。
  QFont scaledFont = QApplication::font();
  scaledFont.setFamilies(UiZoom::fontFamilies());
  scaledFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
  QApplication::setFont(scaledFont);
  auto updatePerformanceContext = [this] {
    const auto account = app_.client().currentAccount();
    RemoteDiagnostics::PerformanceLog::shared().setContext(
        account.isValid()
            ? QString::number(account.sdkAppId) + ":" + account.ownerUserId
            : QString());
  };
  updatePerformanceContext();
  connect(&app_, &RemoteIMApplication::stateChanged, this,
          updatePerformanceContext);
  connect(&app_, &RemoteIMApplication::connectionChanged, this,
          updatePerformanceContext);
  auto *performanceTimer = new QTimer(this);
  performanceTimer->setInterval(250);
  auto clock = std::make_shared<QElapsedTimer>();
  clock->start();
  connect(performanceTimer, &QTimer::timeout, this, [clock] {
    RemoteDiagnostics::PerformanceLog::shared().heartbeat(
        clock->elapsed(), qApp->applicationState() == Qt::ApplicationActive);
  });
  connect(qApp, &QGuiApplication::applicationStateChanged, this,
          [clock](Qt::ApplicationState) {
            RemoteDiagnostics::PerformanceLog::shared().heartbeat(
                clock->elapsed(), false);
          });
  performanceTimer->start();
  passwordChangeRequests_ = new DesktopPasswordChangeRequests(this, this);
  QPointer<MainWindow> passwordWindow(this);
  app_.setPasswordChangeHandler([passwordWindow](const QJsonObject& arguments) {
    return passwordWindow && passwordWindow->passwordChangeRequests_ ?
        passwordWindow->passwordChangeRequests_->request(arguments) : QJsonObject{};
  });
  screenCaptureControl_ = captureControl;
  buildUi();
  applyStyle();
  bindSignals();
  // 必须在 buildUi 之后：设置页的控件已建好，这里创建控制器并把当前配置
  // 回填到界面上。
  setupRemoteDesktop();
  refreshRemoteDesktopSettings();
  connect(qApp, &QGuiApplication::applicationStateChanged, this,
          [this](Qt::ApplicationState state) {
            if (studioMode_) studio_->setReading(state == Qt::ApplicationActive && !isMinimized());
            // A selected remote room does not count as read behind other apps.
            if (sessionSync_) {
              auto *connector = connectorPage_ ? connectorPage_->remotePanel() : nullptr;
              auto *panel = connector && connector->isVisible() ? connector : agentRemotePanel_;
              if (panel && panel->isVisible())
                sessionSync_->setWatchVisible(panel->session(), state == Qt::ApplicationActive && !isMinimized());
            }
            // 从 macOS 系统设置返回时重新检查输入权限。
            if (state == Qt::ApplicationActive) {
              refreshRemoteDesktopSettings();
              // 回到前台后系统通知已失去意义；清掉「已经提醒过」状态，
              // 下次重新退后台时，真正的新消息仍可正常提醒一次。
              notificationTracker_.clearAll();
              lastNotifiedPeerId_.clear();
            }
          });
  connect(qApp, &QCoreApplication::aboutToQuit, this,
          [this] { stopRemoteDesktopForShutdown(); });
  // 放在 refresh 之前：refresh 会重建列表但不产生入站消息，先后顺序无所谓，
  // 重要的是通知在第一条实时消息到达之前就已经接好线。
  setUpMessageNotifications();
  if (videoCircleAccessProvider_) probeCloudDriveAvailability();
  refresh();
}

bool MainWindow::event(QEvent *event) {
  const bool handled = QMainWindow::event(event);
  if (studioMode_ && event->type() == QEvent::WindowStateChange)
    studio_->setReading(appIsForegroundVisible());
  if (event->type() == QEvent::Move)
    QTimer::singleShot(0, this, [this] { syncVideoDock(); });
#ifdef Q_OS_WIN
  if (event->type() == QEvent::WindowStateChange) {
    updateWindowCaptionControls();
    updateWindowBoundary();
    configureWindowsWindowShadow(this);
  }
  if (event->type() == QEvent::WindowActivate) {
    updateWindowChromeBackground(true);
  } else if (event->type() == QEvent::WindowDeactivate) {
    updateWindowChromeBackground(false);
  }
#endif
  if (event->type() == QEvent::WindowActivate) updateVisibleReadCursor();
  return handled;
}

void MainWindow::toggleWindowMaximized() {
  if (isMaximized()) showNormal();
  else showMaximized();
}

void MainWindow::updateWindowCaptionControls() {
#ifdef Q_OS_WIN
  if (!windowCaptionControls_) return;
  QWidget* titleBar = windowCaptionControls_->parentWidget();
  // 窗口控制始终留在独立标题栏；业务页的投屏、更多、上传等动作在下一行。
  // 不按当前页面或滚动位置移动窗口按钮，也不占用业务标题行的尾部空间。
  titleBar->setFixedHeight(UiZoom::s(36));
  titleBar->setVisible(!isFullScreen());
  windowCaptionControls_->setVisible(!isFullScreen());
  if (isFullScreen()) {
    windowCaptionDragRect_ = QRect();
    return;
  }
  const int buttonWidth = UiZoom::s(36);
  const int buttonHeight = UiZoom::s(30);
  for (auto* button : {windowMinimizeButton_, windowMaximizeButton_, windowCloseButton_})
    button->setFixedSize(buttonWidth, buttonHeight);
  const QString maximizeText = isMaximized() ? QStringLiteral("还原") : QStringLiteral("最大化");
  windowMaximizeButton_->setAccessibleName(maximizeText);
  windowMaximizeButton_->setToolTip(maximizeText);
  windowMaximizeButton_->update();

  windowCaptionDragRect_ = QRect(titleBar->mapTo(this, QPoint()), titleBar->size());
  // 36px 标题栏保留完整高度，按钮顶部留 5px，视觉中心比栏中心略低。
  windowCaptionControls_->setGeometry(titleBar->width() - UiZoom::s(8) - buttonWidth * 3,
                                      UiZoom::s(5), buttonWidth * 3, buttonHeight);
  windowCaptionControls_->raise();
#endif
}

#ifdef Q_OS_WIN
bool MainWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result) {
  auto* native = static_cast<MSG*>(message);
  if (native->message == WM_DWMCOMPOSITIONCHANGED)
    configureWindowsWindowShadow(this);
  if (native->message == WM_NCCALCSIZE && !isFullScreen()) {
    *result = 0;
    return true;
  }
  if (native->message == WM_GETMINMAXINFO && !isFullScreen()) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(MonitorFromWindow(native->hwnd, MONITOR_DEFAULTTONEAREST), &info)) {
      auto* bounds = reinterpret_cast<MINMAXINFO*>(native->lParam);
      bounds->ptMaxPosition = {info.rcWork.left - info.rcMonitor.left,
                               info.rcWork.top - info.rcMonitor.top};
      bounds->ptMaxSize = {info.rcWork.right - info.rcWork.left,
                           info.rcWork.bottom - info.rcWork.top};
      bounds->ptMinTrackSize = {qRound(minimumWidth() * devicePixelRatioF()),
                                qRound(minimumHeight() * devicePixelRatioF())};
      *result = 0;
      return true;
    }
  }
  const auto nativeClientPoint = [&] {
    POINT point{static_cast<short>(LOWORD(native->lParam)),
                 static_cast<short>(HIWORD(native->lParam))};
    if (native->message != WM_LBUTTONUP)
      ScreenToClient(native->hwnd, &point);
    const qreal ratio = devicePixelRatioF();
    return QPoint(qRound(point.x / ratio), qRound(point.y / ratio));
  };
  if (native->message == WM_NCHITTEST && !isFullScreen() && windowCaptionControls_) {
    const QPoint point = nativeClientPoint();
    if (!isMaximized()) {
      const int edge = UiZoom::s(6);
      const bool left = point.x() < edge;
      const bool right = point.x() >= width() - edge;
      const bool top = point.y() < edge;
      const bool bottom = point.y() >= height() - edge;
      const int hit = top ? (left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP)
          : bottom ? (left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM)
          : left ? HTLEFT : right ? HTRIGHT : HTCLIENT;
      if (hit != HTCLIENT) { *result = hit; return true; }
    }
    const QRect maximizeRect(windowMaximizeButton_->mapTo(this, QPoint()),
                              windowMaximizeButton_->size());
    if (maximizeRect.contains(point)) {
      *result = HTMAXBUTTON;
      return true;
    }
    QWidget* child = childAt(point);
    const bool passive = !child || child == centralWidget() || child == contentStack_ ||
        qobject_cast<QLabel*>(child) ||
        (child->metaObject() == &QWidget::staticMetaObject && child != windowCaptionControls_);
    if (passive && windowCaptionDragRect_.contains(point)) {
      // Native HTCAPTION keeps double-click maximize, drag restore and Snap move.
      *result = HTCAPTION;
      return true;
    }
  }
  if (windowMaximizeButton_) {
    if (native->message == WM_NCMOUSEMOVE) {
      const bool hovered = native->wParam == HTMAXBUTTON;
      windowMaximizeButton_->setProperty("captionHovered", hovered);
      windowMaximizeButton_->update();
      TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE | TME_NONCLIENT,
                               native->hwnd, 0};
      TrackMouseEvent(&tracking);
    } else if (native->message == WM_NCMOUSELEAVE) {
      windowMaximizeButton_->setProperty("captionHovered", false);
      windowMaximizeButton_->update();
    } else if ((native->message == WM_NCLBUTTONDOWN || native->message == WM_NCLBUTTONDBLCLK) &&
               native->wParam == HTMAXBUTTON) {
      windowMaximizePressed_ = true;
      windowMaximizeButton_->setProperty("captionPressed", true);
      windowMaximizeButton_->update();
      // Capture gives us the release even if the pointer leaves the Snap hit
      // target; releasing outside cancels instead of leaving a pressed glyph.
      SetCapture(native->hwnd);
      *result = 0;
      return true;
    } else if ((native->message == WM_NCLBUTTONUP || native->message == WM_LBUTTONUP) &&
               windowMaximizePressed_) {
      windowMaximizePressed_ = false;
      windowMaximizeButton_->setProperty("captionPressed", false);
      windowMaximizeButton_->update();
      const QRect maximizeRect(windowMaximizeButton_->mapTo(this, QPoint()),
                                windowMaximizeButton_->size());
      const bool activate = maximizeRect.contains(nativeClientPoint());
      if (GetCapture() == native->hwnd) ReleaseCapture();
      if (activate) toggleWindowMaximized();
      *result = 0;
      return true;
    } else if (native->message == WM_CANCELMODE || native->message == WM_CAPTURECHANGED) {
      windowMaximizePressed_ = false;
      windowMaximizeButton_->setProperty("captionPressed", false);
      windowMaximizeButton_->update();
    }
  }
  return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

void MainWindow::updateWindowChromeBackground(bool active) {
#ifdef Q_OS_WIN
  const char *color =
      active ? kActiveWindowChromeBackground : kInactiveWindowChromeBackground;
  if (auto *inset = findChild<QWidget *>(QStringLiteral("windowTopInset"))) {
    setSolidWindowBackground(inset, color);
  }
  if (navRail_ != nullptr)
    setSolidWindowBackground(navRail_, color);
  if (windowBoundaryOutline_)
    static_cast<WindowBoundaryOutline*>(windowBoundaryOutline_)->setActive(active);
#else
  Q_UNUSED(active);
#endif
}

void MainWindow::updateWindowBoundary() {
#ifdef Q_OS_WIN
  if (!windowBoundaryOutline_) return;
  windowBoundaryOutline_->setGeometry(rect());
  windowBoundaryOutline_->setVisible(!isMaximized() && !isFullScreen());
  windowBoundaryOutline_->raise();
#endif
}

void MainWindow::closeEvent(QCloseEvent *event) {
  if (videoDialog_) videoDialog_->close();
  if (cloudDriveDialog_) cloudDriveDialog_->close();
  if (accountDisconnectPending_) {
    event->ignore();
    return;
  }
  if (remoteDesktopShutdownComplete_) {
    QMainWindow::closeEvent(event);
    return;
  }

  // IM 发送是异步的。先拦住本次关闭，等 stop 已交给 SDK（或短超时）
  // 再真正关闭，否则进程退出会让对端永远停在共享/控制状态。
  event->ignore();
  if (remoteDesktopShutdown_)
    return;

  QPointer<MainWindow> window(this);
  stopRemoteDesktopForShutdown([window] {
    if (!window || window->accountDisconnectPending_)
      return;
    QTimer::singleShot(0, window, [window] {
      if (window && !window->accountDisconnectPending_)
        window->close();
    });
  });
}

MainWindow::~MainWindow() {
  saveStudioDraft();
  if (studioMode_) app_.chatState().setPeerViewSuspended(false);
  // 原生视频句柄归独立窗口所有，先停止接收回调，再释放其渲染表面。
  remoteInputCapture_.reset();
  delete remoteDesktop_;
  remoteDesktop_ = nullptr;
  if (sharedTools_) sharedTools_->revoke();
  if (codexPanel_) codexPanel_->detachSource();
  delete codexBackend_;
  codexBackend_ = nullptr;
}

void MainWindow::prepareForAccountDisconnect(std::function<void()> completion) {
  accountDisconnectPending_ = true;
  delete connectorPage_;
  connectorPage_ = nullptr;
  if (sharedTools_) sharedTools_->revoke();
  if (codexPanel_) codexPanel_->detachSource();
  delete codexBackend_;
  codexBackend_ = nullptr;
  codexCreatePending_ = false;
  codexOpenPending_ = false;
  if (passwordChangeRequests_) passwordChangeRequests_->cancelForAccountChange();
  ++videoCircleProbeGeneration_;
  videoCircleAvailable_ = false;
  ++cloudDriveProbeGeneration_;
  cloudDriveAvailable_ = false;
  if (videoCircleDialog_) videoCircleDialog_->close();
  if (cloudDriveDialog_) cloudDriveDialog_->close();
  if (videoDialog_) videoDialog_->close();
  stopRemoteDesktopForShutdown(std::move(completion));
}

void MainWindow::finishAccountDisconnect() {
  accountDisconnectPending_ = false;
  close();
}

void MainWindow::setLogoutHandler(std::function<void()> handler) {
  logoutHandler_ = std::move(handler);
  if (settingsLogoutButton_)
    settingsLogoutButton_->setEnabled(static_cast<bool>(logoutHandler_));
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {

#ifdef Q_OS_WIN
  if (windowCaptionControls_ && (event->type() == QEvent::Resize ||
      event->type() == QEvent::Move || event->type() == QEvent::LayoutRequest ||
      event->type() == QEvent::Show))
    QTimer::singleShot(0, this, [this] { updateWindowCaptionControls(); });
#endif
  if ((watched == messageEditor_ || watched == commandButton_) &&
      (event->type() == QEvent::Resize || event->type() == QEvent::Move ||
       event->type() == QEvent::Show)) {
    QTimer::singleShot(0, this, [this] {
      if (messageEditor_) static_cast<ComposerTextEdit*>(messageEditor_)->positionCornerAction();
    });
  }
  if (watched == videoDockSlot_ &&
      (event->type() == QEvent::Resize || event->type() == QEvent::Move))
    QTimer::singleShot(0, this, [this] { syncVideoDock(); });
  if (watched == videoDockPane_ && event->type() == QEvent::Resize)
    QTimer::singleShot(0, this, [this] { syncVideoDock(); });
  if (watched == videoDialog_ &&
      (event->type() == QEvent::WindowStateChange || event->type() == QEvent::Show ||
       event->type() == QEvent::Hide))
    QTimer::singleShot(0, this, [this] { syncVideoDock(); });
  if (watched == messageComposerHandle_ && messageScroll_) {
    if (event->type() == QEvent::MouseButtonPress &&
        static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
      QObject::disconnect(composerResizeRangeConn_);
      QScrollBar *bar = messageScroll_->verticalScrollBar();
      composerResizePeerId_ = app_.chatState().selectedPeerId();
      composerResizeStartedAtBottom_ =
          bar->value() >= bar->maximum() - UiZoom::s(40);
      if (composerResizeStartedAtBottom_) {
        const QString peerId = composerResizePeerId_;
        composerResizeRangeConn_ =
            connect(bar, &QAbstractSlider::rangeChanged, this,
                    [this, peerId](int, int) {
                      QTimer::singleShot(0, this, [this, peerId] {
                        if (messageScroll_ &&
                            app_.chatState().selectedPeerId() == peerId)
                          messageScroll_->verticalScrollBar()->setValue(
                              messageScroll_->verticalScrollBar()->maximum());
                      });
                    });
      }
    } else if ((event->type() == QEvent::MouseButtonRelease &&
                static_cast<QMouseEvent *>(event)->button() ==
                    Qt::LeftButton) ||
               event->type() == QEvent::Hide ||
               event->type() == QEvent::UngrabMouse) {
      QObject::disconnect(composerResizeRangeConn_);
      if (composerResizeStartedAtBottom_) {
        const QString peerId = composerResizePeerId_;
        QTimer::singleShot(0, this, [this, peerId] {
          if (messageScroll_ && app_.chatState().selectedPeerId() == peerId)
            messageScroll_->verticalScrollBar()->setValue(
                messageScroll_->verticalScrollBar()->maximum());
        });
      }
      composerResizeStartedAtBottom_ = false;
      composerResizePeerId_.clear();
    }
  }
  if (watched == commandButton_ && event->type() == QEvent::Enter) {
    showSlashCommandMenu();
  }
  if (watched == commandButton_ && event->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent *>(event)->key();
    if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter) {
      showSlashCommandMenu();
      return true;
    }
  }
  if (watched == messageEditor_ && event->type() == QEvent::FocusOut) {
    app_.setHumanTypingActive(false);
  }
  if (watched == messageEditor_ && (event->type() == QEvent::KeyPress ||
                                    event->type() == QEvent::InputMethod)) {
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    const auto account = app_.client().currentAccount();
    QTimer::singleShot(0, this, [this, clock, account] {
      if (app_.client().currentAccount() == account)
        RemoteDiagnostics::PerformanceLog::shared().record(
            "composer-event-queue", clock->nsecsElapsed() / 1000000.0);
    });
  }
  if ((watched == conversationList_ || watched == contactsList_) &&
      event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->key() == Qt::Key_Delete ||
        keyEvent->key() == Qt::Key_Backspace) {
      deleteSelectedContactFromList(qobject_cast<QListWidget *>(watched));
      return true;
    }
  }
  if (watched == messageEditor_ && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    const bool isReturn =
        keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter;
    if (isReturn &&
        (keyEvent->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))) {
      messageEditor_->insertPlainText(QStringLiteral("\n"));
      return true;
    }
    if (isReturn && !(keyEvent->modifiers() & Qt::ShiftModifier)) {
      sendCurrentText();
      return true;
    }
    // Ctrl+V：剪贴板里有图片/文件则直接发送（消费按键）；否则交给默认粘贴文本。
    if (keyEvent->key() == Qt::Key_V &&
        (keyEvent->modifiers() & Qt::ControlModifier) &&
        !(keyEvent->modifiers() & (Qt::ShiftModifier | Qt::AltModifier))) {
      if (handleComposerPaste())
        return true;
    }
  }
  if (messageScroll_ && watched == messageScroll_->viewport() &&
      event->type() == QEvent::Resize) {
    // 校准实际视口宽度后再让子控件绘制。延后到零时定时器会让首帧仍使用
    // 构造时的窄上限，附件即使有最小尺寸也会被气泡裁成细条。
    updateMessageBubbleWidths();
    scheduleTextWindow();
  }
  return QMainWindow::eventFilter(watched, event);
}

void MainWindow::resizeEvent(QResizeEvent *event) {
  QMainWindow::resizeEvent(event);
  updateWindowBoundary();
  // 先按新的客户区宽度收回窗口按钮；内容布局完成后再校准标题行高度。
  updateWindowCaptionControls();
  QTimer::singleShot(0, this, [this] {
    updateWindowCaptionControls();
    updateMessageBubbleWidths();
    // 结果面板是按搜索框位置摆的浮层，不在布局里，窗口一变它就得重新对位。
    layoutGlobalSearchResults();
    syncVideoDock();
  });
}

void MainWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
#ifdef Q_OS_WIN
  if (!isFullScreen()) configureWindowsTitleBar(this);
  configureWindowsWindowShadow(this);
#endif
  updateWindowBoundary();
  updateWindowCaptionControls();
  QTimer::singleShot(0, this, [this] { updateMessageBubbleWidths(); });
}

void MainWindow::buildUi() {
#ifdef Q_OS_WIN
  // 自绘完整的窗口标题栏；窗口控制与下方业务标题分行，保留 Windows 原生拖动/缩放。
  setWindowFlag(Qt::FramelessWindowHint);
#endif
  // 单个空格而不是空串：空标题时 Qt 会回退显示 applicationDisplayName
  // （"MaiChat"），飞书风格的标题栏不显示文字。
  setWindowTitle(QStringLiteral(" "));
  resize(UiZoom::s(1280), UiZoom::s(820));
  setMinimumSize(UiZoom::s(980), UiZoom::s(640));

  auto *root = new QWidget(this);
  root->setObjectName(QStringLiteral("root"));
  // 纵向根布局：共享指示条常驻最顶部并横贯整宽，下方才是原有的横向主体。
  // 指示条必须压在所有内容之上，不能被侧栏或会话区挤掉。
  auto *rootColumn = new QVBoxLayout(root);
  rootColumn->setContentsMargins(0, 0, 0, 0);
  rootColumn->setSpacing(0);
  setCentralWidget(root);

#ifdef Q_OS_WIN
  // 完整标题栏横贯窗口，窗口控制属于这里，不随当前业务页面切换位置。
  auto *windowTopInset = new QWidget(root);
  windowTopInset->setObjectName(QStringLiteral("windowTopInset"));
  windowTopInset->setFixedHeight(UiZoom::s(36));
  windowTopInset->installEventFilter(this);
  setSolidWindowBackground(windowTopInset, kInactiveWindowChromeBackground);
  rootColumn->addWidget(windowTopInset);
#endif

  sharingIndicator_ = new SharingIndicatorBar(root);
  rootColumn->addWidget(sharingIndicator_);

  // 结果面板浮在窗口上，不进布局：它要盖住下方内容，进布局会把主体挤下去。
  globalSearchResults_ = new QListWidget(root);
  globalSearchResults_->setObjectName(QStringLiteral("globalSearchResults"));
  globalSearchResults_->setWindowFlags(Qt::Widget);
  globalSearchResults_->setFrameShape(QFrame::NoFrame);
  globalSearchResults_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  globalSearchResults_->hide();

  auto *rootContent = new QWidget(root);
  rootContent->setObjectName(QStringLiteral("rootContent"));
  auto *rootLayout = new QHBoxLayout(rootContent);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);
  rootColumn->addWidget(rootContent, 1);

  auto *rootNavigationSplitter = new QSplitter(Qt::Horizontal, rootContent);
  rootNavigationSplitter->setObjectName(
      QStringLiteral("rootNavigationSplitter"));
  rootNavigationSplitter->setChildrenCollapsible(false);
  rootNavigationSplitter->setHandleWidth(1);

  auto *contentArea = new QWidget(rootNavigationSplitter);
  auto *contentLayout = new QHBoxLayout(contentArea);
  contentLayout->setContentsMargins(0, 0, 0, 0);
  contentLayout->setSpacing(0);
  videoContentSplitter_ = new QSplitter(Qt::Horizontal, contentArea);
  videoContentSplitter_->setObjectName(QStringLiteral("videoContentSplitter"));
  videoContentSplitter_->setChildrenCollapsible(false);
  videoContentSplitter_->setHandleWidth(UiZoom::s(7));
  UiPalette::setStyleSheet(videoContentSplitter_, QStringLiteral(
      "QSplitter#videoContentSplitter::handle { background: #dedede; }"
      "QSplitter#videoContentSplitter::handle:hover { background: #b3b3b3; }"));
  contentLayout->addWidget(videoContentSplitter_);
  videoDockPane_ = new QWidget(videoContentSplitter_);
  videoDockPane_->setObjectName(QStringLiteral("videoDockPane"));
  UiPalette::setStyleSheet(videoDockPane_, QStringLiteral("background:#fafafa;"));
  videoDockPane_->installEventFilter(this);
  auto *videoPaneLayout = new QVBoxLayout(videoDockPane_);
  videoPaneLayout->setContentsMargins(0, 0, 0, 0);
  videoPaneLayout->setSpacing(0);
  videoDockSlot_ = new QWidget(videoDockPane_);
  videoDockSlot_->setObjectName(QStringLiteral("videoDockSlot"));
  UiPalette::setStyleSheet(videoDockSlot_, QStringLiteral("background:#171717;"));
  videoDockSlot_->installEventFilter(this);
  videoDockSlot_->hide();
  videoPaneLayout->addWidget(videoDockSlot_, 0, Qt::AlignTop);
  videoPaneLayout->addStretch(1);
  videoContentSplitter_->addWidget(videoDockPane_);
  videoDockPane_->hide();
  contentStack_ = new QStackedWidget(videoContentSplitter_);
  contentStack_->setObjectName(QStringLiteral("contentStack"));
  videoContentSplitter_->addWidget(contentStack_);
  videoContentSplitter_->setStretchFactor(0, 0);
  videoContentSplitter_->setStretchFactor(1, 1);
  videoContentSplitter_->handle(1)->setToolTip(QStringLiteral("拖动调整播放器大小"));
  connect(videoContentSplitter_, &QSplitter::splitterMoved, this,
          [this] {
            const int extent = videoContentSplitter_->sizes().value(0);
            if (extent > 0) {
              if (videoContentSplitter_->orientation() == Qt::Horizontal)
                videoDockHorizontalExtent_ = extent;
              else
                videoDockVerticalExtent_ = extent;
            }
            syncVideoDock();
          });

  messagesPage_ = new QWidget(contentStack_);
  messagesPage_->setObjectName(QStringLiteral("messagesPage"));
  auto *messagesPageLayout = new QHBoxLayout(messagesPage_);
  messagesPageLayout->setContentsMargins(0, 0, 0, 0);
  messagesPageLayout->setSpacing(0);

  auto *contentSplitter = new QSplitter(Qt::Horizontal, messagesPage_);
  contentSplitter->setObjectName(QStringLiteral("contentSplitter"));
  contentSplitter->setChildrenCollapsible(false);
// Qt 会把 1px 分隔手柄的拖动命中区域扩展到相邻控件；
// 因此无需画出很宽的间隔，也能保留可用的拖动目标。
  contentSplitter->setHandleWidth(1);

  navRail_ = new QWidget(rootNavigationSplitter);
  navRail_->setObjectName(QStringLiteral("navRail"));
  setSolidWindowBackground(navRail_, kInactiveWindowChromeBackground);
  // 纯图标之后不需要那么宽：按「图标 + 两侧留白」定宽，不再让它可拉伸。
  navRail_->setFixedWidth(UiZoom::s(64));
  auto *navLayout = new QVBoxLayout(navRail_);
  navLayout->setContentsMargins(8, 0, 8, 12);
  navLayout->setSpacing(8);

  selfProfileButton_ = new QPushButton(navRail_);
  auto *logoContainer = selfProfileButton_;
  logoContainer->setObjectName(QStringLiteral("navLogoContainer"));
  logoContainer->setFixedSize(UiZoom::s(44), UiZoom::s(44));
  logoContainer->setCursor(Qt::PointingHandCursor);
  logoContainer->setToolTip(QStringLiteral("查看我的资料"));
  logoContainer->setAccessibleName(QStringLiteral("查看我的资料"));

  auto *logo = new AccountAvatarLabel(logoContainer);
  logo->setObjectName(QStringLiteral("navLogo"));
  logo->setAlignment(Qt::AlignCenter);
  logo->setFixedSize(UiZoom::s(34), UiZoom::s(34));
  logo->move(UiZoom::s(5), UiZoom::s(5));
  logo->setProfile(app_.selfProfile());
  logo->setAttribute(Qt::WA_TransparentForMouseEvents);

  // 头像独占一行居中；IM 连接状态放在点击头像后打开的个人资料中。
  navLayout->addWidget(logoContainer, 0, Qt::AlignHCenter);
  navLayout->addSpacing(UiZoom::s(6));

  messageNavButton_ = makeNavButton(
      QStringLiteral("消息"), QStringLiteral("messagesNavButton"), navRail_);
  cloudNavButton_ = makeNavButton(
      QStringLiteral("云盘"), QStringLiteral("cloudNavButton"), navRail_);
  agentNavButton_ = makeNavButton(
      QStringLiteral("创作中心"), QStringLiteral("agentNavButton"), navRail_);
  connectorNavButton_ = makeNavButton(
      QStringLiteral("连接器"), QStringLiteral("connectorNavButton"), navRail_);
  connectorNavButton_->setProperty("navIconKind", lineIconKindValue(LineIconKind::Connector));
  contactsNavButton_ = makeNavButton(
      QStringLiteral("好友列表"), QStringLiteral("contactsNavButton"), navRail_);
  settingsNavButton_ = makeNavButton(
      QStringLiteral("我的"), QStringLiteral("settingsNavButton"), navRail_);
  preferencesNavButton_ = makeNavButton(
      QStringLiteral("设置"), QStringLiteral("preferencesNavButton"), navRail_);
  messageNavButton_->setProperty("navIconKind",
                                 lineIconKindValue(LineIconKind::Messages));
  cloudNavButton_->setProperty("navIconKind",
                               lineIconKindValue(LineIconKind::Cloud));
  agentNavButton_->setProperty("navIconKind",
                               lineIconKindValue(LineIconKind::Assistant));
  contactsNavButton_->setProperty("navIconKind",
                                  lineIconKindValue(LineIconKind::Contacts));
  settingsNavButton_->setProperty("navIconKind",
                                  lineIconKindValue(LineIconKind::Settings));
  preferencesNavButton_->setProperty("navIconKind",
                                     lineIconKindValue(LineIconKind::Preferences));
  messageNavButton_->setProperty("selected", true);
  for (QPushButton *navButton :
       {messageNavButton_, cloudNavButton_, agentNavButton_, connectorNavButton_,
        contactsNavButton_, settingsNavButton_, preferencesNavButton_}) {
    navButton->setIconSize(QSize(kNavRailIconPixels, kNavRailIconPixels));
  }
  applyNavButtonIcon(messageNavButton_, true);
  applyNavButtonIcon(cloudNavButton_, false);
  applyNavButtonIcon(agentNavButton_, false);
  applyNavButtonIcon(connectorNavButton_, false);
  applyNavButtonIcon(contactsNavButton_, false);
  applyNavButtonIcon(settingsNavButton_, false);
  applyNavButtonIcon(preferencesNavButton_, false);
  navLayout->addWidget(messageNavButton_);
  navLayout->addWidget(cloudNavButton_);
  navLayout->addWidget(agentNavButton_);
  navLayout->addWidget(connectorNavButton_);
  navLayout->addWidget(contactsNavButton_);
  navLayout->addWidget(settingsNavButton_);
  // 设置与“我的”是并列入口，紧邻其下；不再把应用偏好藏进个人资料页。
  navLayout->addWidget(preferencesNavButton_);
  navLayout->addStretch(1);

  auto *conversationPane = new QWidget(messagesPage_);
  conversationPane->setObjectName(QStringLiteral("conversationPane"));
  conversationPane->setMinimumWidth(UiZoom::s(220));
  auto *conversationLayout = new QVBoxLayout(conversationPane);
  // Row padding belongs to the delegate; the toolbar meets the viewport directly.
  conversationLayout->setContentsMargins(0, 0, 0, 0);
  conversationLayout->setSpacing(0);

  // 会话栏不再展示手动搜索，联系人和消息检索统一由 AI 助手完成。
  // 暂保留内部搜索对象供迁移期兼容旧回调，但不展示也不绑定快捷键。
  auto *conversationToolbar = new QWidget(conversationPane);
  conversationToolbar->setObjectName(QStringLiteral("conversationToolbar"));
  // The following one-pixel divider completes the same height as chatHeader.
  conversationToolbar->setFixedHeight(UiZoom::s(44) - 1);
  auto *conversationHeader = new QHBoxLayout(conversationToolbar);
  conversationHeader->setContentsMargins(0, 0, UiZoom::s(16), 0);
  conversationHeader->setSpacing(8);
  navSearchInput_ = new QLineEdit(conversationPane);
  navSearchInput_->setObjectName(QStringLiteral("globalSearchBox"));
  navSearchInput_->setPlaceholderText(QStringLiteral("搜索消息 (Ctrl+F)"));
  navSearchInput_->setClearButtonEnabled(true);
  navSearchInput_->addAction(
      makeLineIcon(LineIconKind::Search, UiPalette::resolveColor(QColor(QStringLiteral("#a3a3a3")))),
      QLineEdit::LeadingPosition);
  navSearchInput_->hide();
  addContactButton_ = new QPushButton(conversationToolbar);
  addContactButton_->setObjectName(QStringLiteral("addConversationButton"));
  addContactButton_->setIcon(
      makeLineIcon(LineIconKind::Add, UiPalette::resolveColor(QColor(QStringLiteral("#525252")))));
  addContactButton_->setIconSize(QSize(kNavIconPixels, kNavIconPixels));
  addContactButton_->setToolTip(QStringLiteral("添加"));
  addContactButton_->setAccessibleName(QStringLiteral("添加会话或好友"));
  addContactButton_->setAccessibleDescription(
      QStringLiteral("发起群聊、添加朋友、连接 Codex 好友或处理好友申请"));
  addContactButton_->setCursor(Qt::PointingHandCursor);
  // 列表入口始终查当前账号，未选择好友或打开群聊时也能使用。
  myComputerButton_ = makeHeaderIconButton(
      LineIconKind::Screen, QStringLiteral("我的电脑"), conversationToolbar);
  myComputerButton_->setObjectName(QStringLiteral("myComputerButton"));
  myComputerButton_->setAccessibleName(QStringLiteral("我的电脑"));
  connect(myComputerButton_, &QPushButton::clicked, this, [this] {
    requestRemoteDesktop(app_.chatState().ownerUserId());
  });
  // The device directory shares the ordinary toolbar and divider. Its
  // eliding title also supplies the flexible space in the recent list.
  studioHeading_ = new ChatTitleLabel(conversationToolbar);
  studioHeading_->setObjectName(QStringLiteral("conversationSectionTitle"));
  studioHeading_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  studioHeading_->setContentsMargins(UiZoom::s(16), 0, 0, 0);
  conversationHeader->addWidget(studioHeading_, 1);
  studioRefresh_ = makeHeaderIconButton(LineIconKind::Refresh, tr("刷新会话"), conversationToolbar);
  studioRefresh_->setObjectName("studioRefresh");
  studioRefresh_->setAccessibleName(studioRefresh_->toolTip());
  conversationHeader->addWidget(studioRefresh_);
  studioRefresh_->hide();
  conversationHeader->addWidget(myComputerButton_, 0);
  conversationHeader->addWidget(addContactButton_, 0);

  conversationList_ = new QListWidget(conversationPane);
  conversationList_->setObjectName(QStringLiteral("conversationList"));
  conversationList_->setFrameShape(QFrame::NoFrame);
  conversationList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  conversationList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  conversationList_->setUniformItemSizes(true);
  conversationList_->setItemDelegate(
      new ConversationListDelegate(conversationList_));

  conversationLayout->addWidget(conversationToolbar);
  auto *conversationHeaderDivider = new QFrame(conversationPane);
  conversationHeaderDivider->setObjectName(QStringLiteral("conversationHeaderDivider"));
  conversationHeaderDivider->setFixedHeight(1);
  conversationLayout->addWidget(conversationHeaderDivider);
  conversationLayout->addWidget(conversationList_, 1);

  // Only the directory changes. The active Studio room uses the same chat
  // splitter, composer, timeline, bubbles and preview/save actions as IM.
  studioPanel_ = new QWidget(conversationPane);
  auto* studioLayout = new QVBoxLayout(studioPanel_);
  studioLayout->setContentsMargins(8, 8, 8, 8);
  studioNotice_ = new QLabel(studioPanel_);
  studioNotice_->setTextFormat(Qt::PlainText);
  studioNotice_->setWordWrap(true);
  studioLayout->addWidget(studioNotice_);
  studioList_ = new QListWidget(studioPanel_);
  studioList_->setObjectName("studioList");
  studioList_->setFrameShape(QFrame::NoFrame);
  studioList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  studioList_->setStyleSheet("QListWidget{background:transparent} QListWidget::item{border-radius:8px;}"
                             " QListWidget::item:selected{background:rgba(0,124,245,38);color:palette(text)}");
  studioLayout->addWidget(studioList_, 1);
  conversationLayout->addWidget(studioPanel_, 1);
  studioPanel_->hide();
  connect(studioRefresh_, &QPushButton::clicked, this, [this] {
    studio_->list(studio_->currentDevice(), true);
  });
  auto openStudioItem = [this](QListWidgetItem* item) {
    const auto key = item->data(Qt::UserRole).toString();
    saveStudioDraft();
    if (studio_->select(key)) messageEditor_->setFocus();
  };
  connect(studioList_, &QListWidget::itemClicked, this, openStudioItem);
  auto* activateStudio = new QShortcut(QKeySequence(Qt::Key_Return), studioList_);
  activateStudio->setContext(Qt::WidgetShortcut);
  connect(activateStudio,&QShortcut::activated,this,[this, openStudioItem] {
    if (auto* item = studioList_->currentItem()) openStudioItem(item);
  });


  chatConversationStack_ = new QStackedWidget(messagesPage_);
  chatConversationStack_->setObjectName(QStringLiteral("chatConversationStack"));
  auto *chatContentPane = new QWidget(chatConversationStack_);
  chatContentPane->setObjectName(QStringLiteral("chatContentPane"));
  chatContentPane->setMinimumWidth(UiZoom::s(520));
  auto *chatLayout = new QVBoxLayout(chatContentPane);
  chatLayout->setContentsMargins(0, 0, 0, 0);
  chatLayout->setSpacing(0);

  auto *header = new QWidget(chatContentPane);
  header->setObjectName(QStringLiteral("chatHeader"));
  header->setFixedHeight(UiZoom::s(44));
  auto *headerLayout = new QGridLayout(header);
  sizeChatHeader(headerLayout);
  headerLayout->setColumnStretch(1, 1);
  titleLabel_ = new ChatTitleLabel(header);
  titleLabel_->setObjectName(QStringLiteral("chatTitle"));
  headerLayout->addWidget(titleLabel_, 0, 1);
  auto *headerActions = new QHBoxLayout;
  headerActions->setSpacing(UiZoom::s(12));
  headerActions->addStretch();
  headerLayout->addLayout(headerActions, 0, 2);
  // 私聊入口固定查对方的电脑，不与消息列表的账号范围混用。
  remoteDesktopButton_ = makeHeaderIconButton(
      LineIconKind::Screen, QStringLiteral("远程桌面"), header);
  remoteDesktopButton_->setObjectName(QStringLiteral("remoteDesktopButton"));
  remoteDesktopButton_->setAccessibleName(QStringLiteral("对方的电脑"));
  connect(remoteDesktopButton_, &QPushButton::clicked, this, [this] {
    requestRemoteDesktop(app_.chatState().selectedPeerId());
  });
  headerActions->addWidget(remoteDesktopButton_);
  remoteViewerReturnButton_ = makeHeaderIconButton(
      LineIconKind::Screen, QStringLiteral("查看远程画面"), header);
  remoteViewerReturnButton_->setObjectName(
      QStringLiteral("remoteViewerReturnButton"));
  remoteViewerReturnButton_->hide();
  connect(remoteViewerReturnButton_, &QPushButton::clicked, this,
          &MainWindow::raiseRemoteDesktopViewer);
  headerActions->addWidget(remoteViewerReturnButton_);
  // The removed peer-diagnostics action was the only More item. Local log
  // troubleshooting now belongs to Creation; retain the independent remote desktop action.

  messageScroll_ = new QScrollArea(chatContentPane);
  messageScroll_->setObjectName(QStringLiteral("messageScroll"));
  messageScroll_->setWidgetResizable(true);
  messageScroll_->setFrameShape(QFrame::NoFrame);
  messageScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // 滚动条常显：按需出现的话，内容一超高视口就变窄、全部气泡按新宽度重排一轮
  // （首访时缓存全未命中），切换成本直接翻倍。常显让排版宽度恒定。样式在 QSS
  // 里收成细条，不会占地方。
  messageScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  messageScroll_->viewport()->installEventFilter(this);
  messageContainer_ = new QWidget(messageScroll_);
  messageContainer_->setObjectName(QStringLiteral("messageContainer"));
  messageLayout_ = new QVBoxLayout(messageContainer_);
  messageLayout_->setObjectName(QStringLiteral("messageLayout"));
  const int messageInset = ConversationMessageView::timelineHorizontalInset();
  messageLayout_->setContentsMargins(messageInset, 22, messageInset, 22);
  messageLayout_->setSpacing(imMessageGap());
  messageScroll_->setWidget(messageContainer_);
  textPool_ = new QWidget(messageScroll_);
  textPool_->hide();
  connect(messageScroll_->verticalScrollBar(), &QAbstractSlider::rangeChanged, this,
          [this] { textWindowTop_ = -1; scheduleTextWindow(); });
  connect(messageScroll_->verticalScrollBar(), &QAbstractSlider::valueChanged, this, [this](int value) {
    if (textWindowTop_ < 0 || qAbs(value - textWindowTop_) >= textWindowHeight_ / 3)
      scheduleTextWindow();
    if (!adjustingMessageBottom_ && value < messageScroll_->verticalScrollBar()->maximum())
      followingMessageBottom_ = false;
  });
  historyTrigger_ = new ConversationHistoryTrigger(
      messageScroll_, this, [this] { return !earlierMessagesPending_ && !renderedPeerId_.isEmpty(); },
      [this] { requestEarlierMessages(); }, [this] { cancelEarlierMessages(); });

  auto *composer = new QWidget(chatContentPane);
  composer->setObjectName(QStringLiteral("composerPanel"));
  composer->setMinimumHeight(UiZoom::s(96));
  auto *composerLayout = new QVBoxLayout(composer);
  composerLayout->setContentsMargins(12, 2, 12, 8);
  composerLayout->setSpacing(6);

  messageEditor_ = new ComposerTextEdit(composer);
  messageEditor_->setObjectName(QStringLiteral("messageEditor"));
  messageEditor_->setAccessibleName(QStringLiteral("消息输入"));
  // 输入框保持干净；隐藏内部滚动条仍保留光标导航、滚轮及多行编辑。
  messageEditor_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  messageEditor_->setAcceptRichText(false);
  messageEditor_->setMinimumHeight(UiZoom::s(64));
  messageEditor_->installEventFilter(this);
  // 拖进来的文件走和 Ctrl+V 完全相同的路由，不再被当成 file:/// 文本插入。
  static_cast<ComposerTextEdit *>(messageEditor_)
      ->setMimeHandler([this](const QMimeData *mime) {
        return insertComposerMimeData(mime);
      });

  sendButton_ = new QPushButton(messageEditor_);
  sendButton_->setObjectName(QStringLiteral("sendButton"));
  sendButton_->setIcon(
      makeNavIcon(LineIconKind::Send, UiPalette::resolveColor(QColor(QStringLiteral("#ffffff")))));
  sendButton_->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
  sendButton_->setFixedSize(UiZoom::s(36), UiZoom::s(36));
  sendButton_->setToolTip(QStringLiteral("发送消息"));
  sendButton_->setAccessibleName(QStringLiteral("发送消息"));
  sendButton_->setCursor(Qt::PointingHandCursor);
  static_cast<ComposerTextEdit *>(messageEditor_)->setCornerAction(sendButton_);

  commandButton_ = new QPushButton(messageEditor_);
  commandButton_->setIcon(
      QIcon(QStringLiteral(":/maichat/icons/terminal-2.svg")));
  commandButton_->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
  commandButton_->setObjectName(QStringLiteral("composerCommandButton"));
  commandButton_->setAccessibleName(QStringLiteral("命令"));
  commandButton_->setCursor(Qt::PointingHandCursor);
  commandButton_->installEventFilter(this);
  connect(commandButton_, &QPushButton::clicked, this, [this] {
    if (studioMode_) showSlashCommandMenu();
  });
  commandButton_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
  UiZoom::setStyle(commandButton_, QStringLiteral(
      "QPushButton{background:transparent;border:0;border-radius:8px;color:#"
      "737373;"
      "font-size: @title;padding:0;}QPushButton:hover{background:#f0f0f0;}"
      "QPushButton:pressed{background:#dedede;}"));
  static_cast<ComposerTextEdit *>(messageEditor_)
      ->setLeadingAction(commandButton_);
  commandMenu_ = new QMenu(commandButton_);
  commandMenu_->setObjectName(QStringLiteral("composerCommandMenu"));
  applyMessageContextMenuStyle(*commandMenu_);
  for (const SlashCommandDefinition &definition : slashCommandDefinitions()) {
    QAction *action =
        commandMenu_->addAction(definition.command.trimmed() +
                                QStringLiteral("    ") + definition.label);
    action->setObjectName(definition.objectName);
    action->setData(definition.command.trimmed());
    connect(
        action, &QAction::triggered, this,
        [this, command = definition.command] { sendSlashCommand(command); });
  }
  studioSeparator_ = new QAction(commandMenu_);
  studioSeparator_->setSeparator(true);
  studioAttach_ = new QAction(tr("选择原图或文件…"), commandMenu_);
  studioAttach_->setObjectName("studioAttachOriginal");
  connect(studioAttach_, &QAction::triggered, this, [this] {
    const auto current = commandMenu_->property("peerId").toString();
    if (!studioMode_ || current.isEmpty() || current != displayedPeer()) return;
    QPointer<MainWindow> owner(this);
    const auto path = QFileDialog::getOpenFileName(this, tr("选择原图或文件"));
    if (!owner || path.isEmpty() || !studioMode_ || current != displayedPeer()) return;
    if (QStringList{"png","jpg","jpeg","gif","webp"}.contains(QFileInfo(path).suffix().toLower()))
      insertComposerImageFile(path);
    else insertComposerFile(path);
  });

  pendingReplyBar_ = new QWidget(composer);
  pendingReplyBar_->setObjectName(QStringLiteral("pendingReplyBar"));
  auto *replyBarLayout = new QHBoxLayout(pendingReplyBar_);
  replyBarLayout->setContentsMargins(UiZoom::s(10), UiZoom::s(6), UiZoom::s(6),
                                     UiZoom::s(6));
  replyBarLayout->setSpacing(UiZoom::s(8));
  pendingReplyLabel_ = new QLabel(pendingReplyBar_);
  pendingReplyLabel_->setObjectName(QStringLiteral("pendingReplyLabel"));
  pendingReplyLabel_->setWordWrap(false);
  pendingReplyLabel_->setSizePolicy(QSizePolicy::Ignored,
                                    QSizePolicy::Preferred);
  auto *cancelReplyButton =
      new QPushButton(QStringLiteral("×"), pendingReplyBar_);
  cancelReplyButton->setObjectName(QStringLiteral("cancelReplyButton"));
  cancelReplyButton->setCursor(Qt::PointingHandCursor);
  cancelReplyButton->setFixedSize(UiZoom::s(22), UiZoom::s(22));
  cancelReplyButton->setToolTip(QStringLiteral("取消回复"));
  cancelReplyButton->setAccessibleName(QStringLiteral("取消回复"));
  connect(cancelReplyButton, &QPushButton::clicked, this,
          &MainWindow::cancelPendingReply);
  replyBarLayout->addWidget(pendingReplyLabel_, 1);
  replyBarLayout->addWidget(cancelReplyButton);
  UiZoom::setStyle(pendingReplyBar_, QStringLiteral(R"(
        #pendingReplyBar {
            background: #f0f0f0;
            border: 1px solid #dedede;
            border-radius: 10px;
        }
        #pendingReplyLabel {
            color: #525252;
            font-size: @metadata;
            background: transparent;
        }
        QPushButton#cancelReplyButton {
            background: transparent;
            border: none;
            color: #737373;
            font-size: @body;
        }
        QPushButton#cancelReplyButton:hover {
            background: #dedede;
            border-radius: 11px;
        }
    )"));
  pendingReplyBar_->hide();
  composerLayout->addWidget(pendingReplyBar_);

  composerLayout->addWidget(messageEditor_, 1);

  auto *messageComposerSplitter = new ComposerResizeSplitter(chatContentPane);
  messageComposerSplitter->setObjectName(
      QStringLiteral("messageComposerSplitter"));
  messageComposerSplitter->setChildrenCollapsible(false);
  messageComposerSplitter->addWidget(messageScroll_);
  messageComposerSplitter->addWidget(composer);
  messageComposerHandle_ = messageComposerSplitter->handle(1);
  messageComposerHandle_->installEventFilter(this);
  messageComposerSplitter->setStretchFactor(0, 1);
  messageComposerSplitter->setStretchFactor(1, 0);
  messageComposerSplitter->setSizes(QList<int>() << 620 << 166);

  chatLayout->addWidget(header);
  diagnosticsStatusLabel_ = new QLabel(chatContentPane);
  diagnosticsStatusLabel_->setObjectName(
      QStringLiteral("remoteDiagnosticsStatus"));
  diagnosticsStatusLabel_->setTextFormat(Qt::PlainText);
  diagnosticsStatusLabel_->setWordWrap(true);
  diagnosticsStatusLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  diagnosticsStatusLabel_->setContentsMargins(UiZoom::s(12), UiZoom::s(8),
                                              UiZoom::s(12), UiZoom::s(8));
  diagnosticsStatusLabel_->hide();
  chatLayout->addWidget(diagnosticsStatusLabel_);
  chatLayout->addWidget(messageComposerSplitter, 1);

  chatConversationStack_->addWidget(chatContentPane);
  groupConversationPane_ = new QWidget(chatConversationStack_);
  groupConversationPane_->setObjectName(QStringLiteral("groupConversationPane"));
  auto *groupLayout = new QVBoxLayout(groupConversationPane_);
  groupLayout->setContentsMargins(0, 0, 0, 0);
  groupLayout->setSpacing(0);
  auto *groupHeader = new QWidget(groupConversationPane_);
  groupHeader->setObjectName(QStringLiteral("groupChatHeader"));
  groupHeader->setFixedHeight(UiZoom::s(58));
  auto *groupHeaderLayout = new QVBoxLayout(groupHeader);
  groupHeaderLayout->setContentsMargins(UiZoom::s(28), UiZoom::s(7), UiZoom::s(28), UiZoom::s(7));
  groupHeaderLayout->setSpacing(1);
  groupTitleLabel_ = new QLabel(groupHeader);
  groupTitleLabel_->setObjectName(QStringLiteral("groupChatTitle"));
  QFont groupTitleFont = groupTitleLabel_->font();
  groupTitleFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
  groupTitleFont.setWeight(QFont::DemiBold);
  UiZoom::setFont(groupTitleLabel_, UiZoom::TextRole::Body, groupTitleFont);
  groupSubtitleLabel_ = new QLabel(groupHeader);
  groupSubtitleLabel_->setObjectName(QStringLiteral("groupChatSubtitle"));
  UiZoom::setStyle(groupSubtitleLabel_, QStringLiteral("color:#a3a3a3;font-size: @metadata;"));
  groupHeaderLayout->addWidget(groupTitleLabel_);
  groupHeaderLayout->addWidget(groupSubtitleLabel_);
  if (app_.usesMaiIM()) {
    auto* bar=new QHBoxLayout;
    bar->addWidget(groupHeader,1);
    auto* manage=new QPushButton(tr("群管理"),groupConversationPane_);
    manage->setObjectName("groupManage");
    bar->addWidget(manage);
    groupLayout->addLayout(bar);
    connect(manage,&QPushButton::clicked,this,[this,manage] {
        const auto id=activeGroupId_;
        const auto generation=app_.connectionGeneration();
        QPointer<MainWindow> self(this);
        if (id.isEmpty()) return;
        app_.imClient().Groups().GetGroupMemberList(id.toStdString(),{
            [self,id,generation,button=QPointer<QPushButton>(manage)](const std::vector<std::string>& members) {
                if (!self || !button || self->activeGroupId_!=id || generation!=self->app_.connectionGeneration()) return;
                self->showNativeGroupMenu(id,button,members);
            },[self](auto,const auto&) { if (self) self->showToast(tr("未能获取群成员"),14,2500); }});
    });
  } else groupLayout->addWidget(groupHeader);
  groupMessageScroll_ = new QScrollArea(groupConversationPane_);
  groupMessageScroll_->setObjectName(QStringLiteral("groupMessageScroll"));
  groupMessageScroll_->setWidgetResizable(true);
  groupMessageScroll_->setFrameShape(QFrame::NoFrame);
  groupMessageScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  groupMessageContainer_ = new QWidget(groupMessageScroll_);
  groupMessageContainer_->setObjectName(QStringLiteral("groupMessageContainer"));
  groupMessageLayout_ = new QVBoxLayout(groupMessageContainer_);
  groupMessageLayout_->setContentsMargins(UiZoom::s(28), UiZoom::s(18),
                                          UiZoom::s(28), UiZoom::s(18));
  groupMessageLayout_->setSpacing(UiZoom::s(12));
  groupMessageLayout_->addStretch(1);
  groupMessageScroll_->setWidget(groupMessageContainer_);
  groupHistoryTrigger_ = new ConversationHistoryTrigger(
      groupMessageScroll_, this,
      [this] {
          return !activeGroupId_.isEmpty() && !groupEarlierPending_ &&
                 (app_.hasEarlierGroupMessages(activeGroupId_) || app_.isGroupHistoryLoading(activeGroupId_));
      },
      [this] { requestEarlierGroupMessages(); }, [this] { cancelEarlierGroupMessages(); });
  const auto retryGroupIntent = [this](const QString& group, bool) {
      if (group == activeGroupId_ && groupEarlierIntent_ && !groupEarlierPending_)
          QTimer::singleShot(0, this, [this] {
              if (groupEarlierIntent_) requestEarlierGroupMessages();
          });
  };
  connect(&app_, &RemoteIMApplication::groupLocalHistoryFinished, this, retryGroupIntent);
  connect(&app_, &RemoteIMApplication::groupHistoryFinished, this, retryGroupIntent);
  connect(&app_, &RemoteIMApplication::stateChanged, this, [this] {
      if (groupEarlierIntent_ && !groupEarlierPending_)
          QTimer::singleShot(0, this, [this] {
              if (groupEarlierIntent_) requestEarlierGroupMessages();
          });
  });
  connect(&app_, &RemoteIMApplication::connectionChanged, this, [this](bool) {
      cancelEarlierGroupMessages();
      ++groupPageGeneration_;
  });
  connect(chatConversationStack_, &QStackedWidget::currentChanged, this, [this](int) {
      if (chatConversationStack_->currentWidget() == groupConversationPane_) return;
      if (!renderedGroupId_.isEmpty()) groupAnchors_[renderedGroupId_] = groupViewportAnchor();
      cancelEarlierGroupMessages();
      ++groupPageGeneration_;
      if (groupHistoryTrigger_) groupHistoryTrigger_->reset();
  });

  groupLayout->addWidget(groupMessageScroll_, 1);
  auto *groupComposer = new QWidget(groupConversationPane_);
  groupComposer->setObjectName(QStringLiteral("groupComposer"));
  auto *groupComposerLayout = new QHBoxLayout(groupComposer);
  groupComposerLayout->setContentsMargins(UiZoom::s(20), UiZoom::s(12),
                                          UiZoom::s(20), UiZoom::s(16));
  groupComposerLayout->setSpacing(UiZoom::s(10));
  groupMessageEditor_ = new QTextEdit(groupComposer);
  groupMessageEditor_->setObjectName(QStringLiteral("groupMessageEditor"));
  groupMessageEditor_->setPlaceholderText(QStringLiteral("发送群消息"));
  groupMessageEditor_->setAcceptRichText(false);
  groupMessageEditor_->setMaximumHeight(UiZoom::s(86));
  groupMessageEditor_->setToolTip(QStringLiteral("Ctrl+Enter 发送"));
  groupSendButton_ = new QPushButton(QStringLiteral("发送"), groupComposer);
  groupSendButton_->setObjectName(QStringLiteral("groupSendButton"));
  groupSendButton_->setCursor(Qt::PointingHandCursor);
  groupSendButton_->setFixedSize(UiZoom::s(76), UiZoom::s(42));
  if (app_.usesMaiIM()) {
    auto* attach = new QPushButton(tr("附件"), groupComposer);
    attach->setObjectName("groupAttachment");
    connect(attach,&QPushButton::clicked,this,[this] {
      const auto group=activeGroupId_;
      const auto path=QFileDialog::getOpenFileName(this,tr("选择群聊附件"));
      if (!path.isEmpty() && group==activeGroupId_) app_.sendGroupAttachment(group,path);
    });
    groupComposerLayout->addWidget(attach);
  }
  groupComposerLayout->addWidget(groupMessageEditor_, 1);
  groupComposerLayout->addWidget(groupSendButton_, 0, Qt::AlignBottom);
  groupLayout->addWidget(groupComposer);
  UiPalette::setStyleSheet(groupConversationPane_, QStringLiteral(
      "#groupConversationPane {background:#fff;}"
      "#groupChatHeader {background:#fff;border-bottom:1px solid #ededed;}"
      "#groupMessageContainer {background:#fff;}"
      "#groupComposer {border-top:1px solid #ededed;background:#fff;}"
      "#groupMessageEditor {border:1px solid #dedede;border-radius:11px;"
      "padding:9px;background:#fff;color:#171717;}"
      "#groupSendButton {background:#171717;color:white;border:0;border-radius:11px;}"
      "#groupSendButton:disabled {background:#dedede;}"));
  chatConversationStack_->addWidget(groupConversationPane_);
  studioEmpty_ = new QWidget(chatConversationStack_);
  auto* studioEmptyLayout = new QVBoxLayout(studioEmpty_);
  studioEmptyLayout->addStretch();
  auto* studioIcon = new QLabel(tr("MaiStudio"), studioEmpty_);
  studioIcon->setAlignment(Qt::AlignCenter);
  studioIcon->setStyleSheet("font-size:26px;font-weight:600;");
  studioEmptyLayout->addWidget(studioIcon);
  auto* hint = new QLabel(tr("从左侧选择会话"), studioEmpty_);
  hint->setAlignment(Qt::AlignCenter);
  studioEmptyLayout->addWidget(hint);
  studioEmptyLayout->addStretch();
  chatConversationStack_->addWidget(studioEmpty_);

  contentSplitter->addWidget(conversationPane);
  contentSplitter->addWidget(chatConversationStack_);
  contentSplitter->setStretchFactor(0, 0);
  contentSplitter->setStretchFactor(1, 1);
  contentSplitter->setSizes(QList<int>() << 320 << 960);
  messagesPageLayout->addWidget(contentSplitter, 1);

  contactsPage_ = new QWidget(contentStack_);
  contactsPage_->setObjectName(QStringLiteral("contactsPage"));
  auto *contactsPageLayout = new QHBoxLayout(contactsPage_);
  contactsPageLayout->setContentsMargins(0, 0, 0, 0);
  contactsPageLayout->setSpacing(0);

  auto *contactsDirectoryPane = new QWidget(contactsPage_);
  contactsDirectoryPane->setObjectName(QStringLiteral("contactsDirectoryPane"));
  contactsDirectoryPane->setMinimumWidth(UiZoom::s(300));
  contactsDirectoryPane->setMaximumWidth(UiZoom::s(420));
  auto *contactsDirectoryLayout = new QVBoxLayout(contactsDirectoryPane);
  // Keep the delegate's row inset without a second rail gutter or empty header strip.
  contactsDirectoryLayout->setContentsMargins(0, UiZoom::s(4), 0, 18);
  contactsDirectoryLayout->setSpacing(16);

  // 通讯录列表不再展示搜索框，联系人检索由 AI 助手完成。
  contactsSearchInput_ = new QLineEdit(contactsDirectoryPane);
  contactsSearchInput_->setObjectName(QStringLiteral("contactsSearchBox"));
  contactsSearchInput_->setPlaceholderText(
      QStringLiteral("搜索联系人 (Ctrl+F)"));
  contactsSearchInput_->setClearButtonEnabled(true);
  contactsSearchInput_->addAction(
      makeLineIcon(LineIconKind::Search, UiPalette::resolveColor(QColor(QStringLiteral("#a3a3a3")))),
      QLineEdit::LeadingPosition);
  contactsSearchInput_->hide();

  contactsList_ = new QListWidget(contactsDirectoryPane);
  contactsList_->setObjectName(QStringLiteral("contactsList"));
  contactsList_->setFrameShape(QFrame::NoFrame);
  contactsList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  contactsList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  // 分组表头比联系人行矮，行高不再统一——开着这个优化会让所有行都按第一行的
  // 高度画，表头和联系人会叠在一起。
  contactsList_->setUniformItemSizes(false);
  contactsList_->setItemDelegate(new ContactListDelegate(contactsList_));
  contactsDirectoryLayout->addWidget(contactsList_, 1);
  connect(studio_, &StudioSessions::changed, this, &MainWindow::updateStudio);
  connect(studio_, &StudioSessions::problem, this, [this](const QString& error) { showToast(error,14,3200); });
  connect(&app_, &RemoteIMApplication::connectionChanged, this, [this](bool connected) {
    closeStudio();
    if (connected) setStudioDevicesProvider(studioLoader_);
    else {
      studio_->configure({}, {}, {});
      updateStudio();
    }
  });
  connect(contentStack_, &QStackedWidget::currentChanged, this, [this] {
    if (studioMode_ && contentStack_->currentWidget()!=messagesPage_) closeStudio();
  });

  contactProfileStack_ = new QStackedWidget(contactsPage_);
  contactProfileStack_->setObjectName(QStringLiteral("contactProfileStack"));
  auto *contactHintPane = new QWidget(contactProfileStack_);
  contactHintPane->setObjectName(QStringLiteral("contactHintPane"));
  auto *contactHintLayout = new QVBoxLayout(contactHintPane);
  contactHintLayout->setContentsMargins(36, 36, 36, 36);
  contactHintLayout->setSpacing(10);
  auto *contactHintTitle =
      new QLabel(QStringLiteral("选择联系人查看资料"), contactHintPane);
  contactHintTitle->setObjectName(QStringLiteral("contactHintTitle"));
  auto *contactHintSubtitle = new QLabel(
      QStringLiteral("点击左侧联系人查看资料，再从资料页发消息。"),
      contactHintPane);
  contactHintSubtitle->setObjectName(QStringLiteral("contactHintSubtitle"));
  contactHintLayout->addStretch(1);
  contactHintLayout->addWidget(contactHintTitle, 0, Qt::AlignHCenter);
  contactHintLayout->addWidget(contactHintSubtitle, 0, Qt::AlignHCenter);
  contactHintLayout->addStretch(1);

  auto *contactProfilePane = new QWidget(contactProfileStack_);
  contactProfilePane->setObjectName(QStringLiteral("contactProfilePane"));
  auto *profileLayout = new QVBoxLayout(contactProfilePane);
  profileLayout->setContentsMargins(UiZoom::s(40), UiZoom::s(38),
                                    UiZoom::s(40), UiZoom::s(38));
  profileLayout->setSpacing(UiZoom::s(18));
  contactProfileAvatar_ = new AccountAvatarLabel(contactProfilePane);
  contactProfileAvatar_->setObjectName(QStringLiteral("contactProfileAvatar"));
  contactProfileAvatar_->setFixedSize(UiZoom::s(88), UiZoom::s(88));
  contactProfileAvatar_->setProperty("avatarRequestsEnabled", true);
  profileLayout->addWidget(contactProfileAvatar_, 0, Qt::AlignHCenter);
  contactProfileName_ = new QLabel(contactProfilePane);
  contactProfileName_->setObjectName(QStringLiteral("contactProfileName"));
  contactProfileName_->setAlignment(Qt::AlignCenter);
  contactProfileName_->setWordWrap(true);
  profileLayout->addWidget(contactProfileName_);

  auto *accountCard = new QWidget(contactProfilePane);
  accountCard->setObjectName(QStringLiteral("contactProfileAccountCard"));
  auto *accountLayout = new QVBoxLayout(accountCard);
  accountLayout->setContentsMargins(UiZoom::s(18), UiZoom::s(14),
                                    UiZoom::s(18), UiZoom::s(14));
  auto *accountTitle = new QLabel(QStringLiteral("MaiChat ID"), accountCard);
  accountTitle->setObjectName(QStringLiteral("contactProfileAccountTitle"));
  accountLayout->addWidget(accountTitle);
  auto *accountLine = new QHBoxLayout;
  contactProfileId_ = new QLabel(accountCard);
  contactProfileId_->setObjectName(QStringLiteral("contactProfileAccountId"));
  contactProfileId_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  accountLine->addWidget(contactProfileId_, 1);
  auto *copyAccount = new QPushButton(QStringLiteral("复制"), accountCard);
  copyAccount->setObjectName(QStringLiteral("contactProfileCopyButton"));
  connect(copyAccount, &QPushButton::clicked, this, [this] {
    if (contactProfileId_ && contactProfileId_->isEnabled())
      QApplication::clipboard()->setText(contactProfileId_->text());
  });
  accountLine->addWidget(copyAccount);
  accountLayout->addLayout(accountLine);
  profileLayout->addWidget(accountCard);

  contactProfileMessageButton_ = new QPushButton(QStringLiteral("发消息"), contactProfilePane);
  contactProfileMessageButton_->setObjectName(QStringLiteral("contactProfileMessageButton"));
  connect(contactProfileMessageButton_, &QPushButton::clicked, this, [this] {
    if (selectedContactProfileUserId_.isEmpty()) return;
    app_.selectPeer(selectedContactProfileUserId_);
    showMessagesPage();
  });
  profileLayout->addWidget(contactProfileMessageButton_);
  // The optional sharing UI only sees application grants, never a provider
  // selector, IM credentials or another account's actual Session directory.
  if (app_.hasSessionRelay()) {
    auto* relay = new QPushButton(tr("共享会话"), contactProfilePane);
    relay->setObjectName("contactSessionRelay");
    profileLayout->addWidget(relay);
    connect(relay, &QPushButton::clicked, this, [this,relay] {
      const auto peer = selectedContactProfileUserId_;
      const auto name = contactProfileName_->text();
      if (peer.isEmpty() || !app_.isAcceptedFriend(peer)) return;
      const QPointer<MainWindow> self(this);
      const auto current = [self,peer,generation=app_.connectionGeneration()] {
        return self && self->app_.connectionGeneration()==generation && self->app_.connectionReady() &&
               self->selectedContactProfileUserId_==peer && self->app_.isAcceptedFriend(peer);
      };
      app_.sessionGrants(peer,[this,current,peer,name,relay](int status,QJsonObject grants) {
        if (!current()) return;
        const auto notify = [this,current](const QString& text) {
          if (current()) AppMessageDialog::show(this,AppMessageDialog::Kind::Info,tr("共享会话"),text);
        };
        if (status!=200) return notify(tr("暂时无法读取授权，请确认双方已启用会话转交。"));
        ActionPopup menu(this);
        QHash<QAction*,QJsonObject> send, share, revoke;
        for (const auto& entry : grants["grants"].toArray()) {
          const auto grant=entry.toObject();
          send.insert(menu.addAction(tr("发给 %1").arg(grant["label"].toString())),grant);
        }
        for (const auto& entry : grants["mine"].toArray()) {
          const auto grant=entry.toObject();
          revoke.insert(menu.addAction(tr("撤销共享 · %1").arg(grant["label"].toString())),grant);
        }
        if (sessionSync_) {
          for (const auto& entry : sessionSync_->remoteSessions()) {
            const auto room=entry.toObject();
            const bool connector=room["id"].toString().startsWith("hcx_");
            if (room[connector?"invoke_epoch":"session_epoch"].toString().isEmpty() || !room["online"].toBool()) continue;
            share.insert(menu.addAction(tr("共享 · %1 / %2").arg(room["device_name"].toString(),
                         room["title"].toString().left(36))),room);
          }
        }
        if (send.isEmpty() && share.isEmpty() && revoke.isEmpty())
          return notify(tr("好友尚未共享会话。要共享自己的会话，请先在另一台设备打开会话并保持在线。"));
        auto* choice=menu.exec(relay->mapToGlobal(QPoint(0,relay->height())));
        if (!choice || !current()) return;
        if (revoke.contains(choice)) {
          app_.revokeSession(peer,revoke[choice]["share"].toString(),[notify](int code,QJsonObject) {
            notify(code==200?tr("已撤销授权。已经开始的任务不会被自动停止。"):tr("撤销失败，请刷新授权。"));
          });
          return;
        }
        if (share.contains(choice)) {
          const auto room=share[choice];
          AppTextInputDialog::Options options;
          options.title=tr("共享给 %1").arg(name);
          options.description=tr("授权 15 分钟。对方可向“%1”发送文字并获得该轮文字回复。请只共享可信会话。")
              .arg(room["title"].toString().left(48));
          options.placeholder=tr("填写好友可见的别名");
          options.confirmText=tr("确认授权");
          bool accepted=false;
          const auto label=AppTextInputDialog::getText(this,options,&accepted).trimmed();
          if (!current() || !accepted || label.isEmpty()) return;
          app_.shareSession(peer,room,label,[notify](int code,QJsonObject) {
            notify(code==200?tr("已授权。保持本机在线，可在共享会话菜单中撤销。"):tr("授权失败，请刷新会话后重试。"));
          });
          return;
        }
        if (!send.contains(choice)) return;
        const auto grant=send[choice];
        AppTextInputDialog::Options options;
        options.title=tr("发送到 %1").arg(grant["label"].toString());
        options.description=tr("由 %1 的麦作转交。回复会出现在你们的私聊里。").arg(name);
        options.confirmText=tr("发送");
        bool accepted=false;
        const auto input=AppTextInputDialog::getText(this,options,&accepted).trimmed();
        if (!current() || !accepted || input.isEmpty()) return;
        app_.sendSessionInput(peer,grant["share"].toString(),input,{},[this,current,notify,peer](bool ok,const QString&) {
          if (!current()) return;
          if (!ok) return notify(tr("尚未确认转交，请先核对会话，避免重复发送。"));
          app_.selectPeer(peer);
          showMessagesPage();
        });
      });
    });
  }
  contactProfileDeleteButton_ = new QPushButton(QStringLiteral("删除好友"), contactProfilePane);
  contactProfileDeleteButton_->setObjectName(QStringLiteral("contactProfileDeleteButton"));
  connect(contactProfileDeleteButton_, &QPushButton::clicked, this, [this] {
    if (selectedContactProfileUserId_.isEmpty()) return;
    const QString name = contactProfileName_->text();
    if (AppMessageDialog::confirm(this, QStringLiteral("删除好友"),
          QStringLiteral("确定将“%1”移出好友列表吗？聊天历史会保留。").arg(name),
          QStringLiteral("删除"), /*destructive=*/true))
      app_.deleteContact(selectedContactProfileUserId_);
  });
  profileLayout->addWidget(contactProfileDeleteButton_);
  profileLayout->addStretch(1);
  contactProfileStack_->addWidget(contactHintPane);
  contactProfileStack_->addWidget(contactProfilePane);
  contactProfileStack_->setCurrentWidget(contactHintPane);

  contactsPageLayout->addWidget(contactsDirectoryPane);
  contactsPageLayout->addWidget(contactProfileStack_, 1);

  // 限制阅读列宽，宽窗口也不把字段和值拉到两端；小窗口仍随可用宽度收缩。
  const auto makePersonalPageLayout = [](QWidget* content, const char* bodyName) {
    auto* outer = new QVBoxLayout(content);
    outer->setContentsMargins(UiZoom::s(32), UiZoom::s(28), UiZoom::s(32), UiZoom::s(28));
    outer->setSpacing(0);
    auto* center = new QHBoxLayout;
    center->setContentsMargins(0, 0, 0, 0);
    auto* body = new QWidget(content);
    body->setObjectName(QString::fromLatin1(bodyName));
    body->setMaximumWidth(UiZoom::s(840));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(UiZoom::s(18));
    center->addStretch(1);
    center->addWidget(body, 100);
    center->addStretch(1);
    outer->addLayout(center);
    outer->addStretch(1);
    return column;
  };

  // 个人资料与本机偏好使用独立页面；往返只切换已有控件，不重建账号或偏好状态。
  profilePage_ = new QWidget(contentStack_);
  profilePage_->setObjectName(QStringLiteral("profilePage"));
  auto* profilePageLayout = new QVBoxLayout(profilePage_);
  profilePageLayout->setContentsMargins(0, 0, 0, 0);
  profilePageLayout->setSpacing(0);
  auto* profileHeader = new QWidget(profilePage_);
  profileHeader->setObjectName(QStringLiteral("profileHeader"));
  auto* profileHeaderLayout = new QHBoxLayout(profileHeader);
#ifdef Q_OS_WIN
  profileHeader->setFixedHeight(UiZoom::s(54));
  profileHeaderLayout->setContentsMargins(UiZoom::s(36), 0, UiZoom::s(36), 0);
  profilePageLayout->addWidget(profileHeader);
#else
  profileHeaderLayout->setContentsMargins(0, 0, 0, 0);
#endif
  auto* profileTitle = new QLabel(QStringLiteral("我的"), profileHeader);
  profileTitle->setObjectName(QStringLiteral("pageTitle"));
  profileHeaderLayout->addWidget(profileTitle);
  profileHeaderLayout->addStretch(1);


  auto* profileScroll = new QScrollArea(profilePage_);
  profileScroll->setObjectName(QStringLiteral("profileScroll"));
  profileScroll->setWidgetResizable(true);
  profileScroll->setFrameShape(QFrame::NoFrame);
  profileScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  profilePageLayout->addWidget(profileScroll);
  auto* profileContent = new QWidget(profileScroll);
  profileContent->setObjectName(QStringLiteral("profileContent"));
  profileScroll->setWidget(profileContent);
  auto* myPageLayout = makePersonalPageLayout(profileContent, "profileBody");
#ifndef Q_OS_WIN
  myPageLayout->addWidget(profileHeader);
#endif

  auto *profileCard = new QWidget(profileContent);
  profileCard->setObjectName(QStringLiteral("selfProfileCard"));
  auto *selfProfileLayout = new QHBoxLayout(profileCard);
  selfProfileLayout->setContentsMargins(UiZoom::s(18), UiZoom::s(16),
                                       UiZoom::s(18), UiZoom::s(16));
  selfProfileLayout->setSpacing(UiZoom::s(16));
  settingsProfileAvatar_ = new AccountAvatarLabel(profileCard);
  settingsProfileAvatar_->setObjectName(QStringLiteral("selfProfileAvatar"));
  settingsProfileAvatar_->setProperty("avatarRequestsEnabled", true);
  settingsProfileAvatar_->setFixedSize(UiZoom::s(72), UiZoom::s(72));
  selfProfileLayout->addWidget(settingsProfileAvatar_);
  auto *profileText = new QWidget(profileCard);
  auto *profileTextLayout = new QVBoxLayout(profileText);
  profileTextLayout->setContentsMargins(0, 0, 0, 0);
  profileTextLayout->setSpacing(UiZoom::s(5));
  settingsProfileName_ = new QLabel(profileText);
  settingsProfileName_->setObjectName(QStringLiteral("selfProfileName"));
  settingsProfileName_->setWordWrap(true);
  settingsProfileId_ = new QLabel(profileText);
  settingsProfileId_->setObjectName(QStringLiteral("selfProfileId"));
  settingsProfileId_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  settingsProfileId_->setWordWrap(true);
  profileTextLayout->addWidget(settingsProfileName_);
  profileTextLayout->addWidget(settingsProfileId_);
  auto *connectionRow = new QWidget(profileText);
  auto *connectionLayout = new QHBoxLayout(connectionRow);
  connectionLayout->setContentsMargins(0, 0, 0, 0);
  connectionLayout->setSpacing(UiZoom::s(6));
  statusLabel_ = new QLabel(connectionRow);
  statusLabel_->setObjectName(QStringLiteral("connectionStatusDot"));
  statusLabel_->setFixedSize(UiZoom::s(9), UiZoom::s(9));
  statusLabel_->setScaledContents(false);
  statusLabel_->setAccessibleName(QStringLiteral("IM 连接状态"));
  connectionLayout->addWidget(statusLabel_);
  settingsConnectionText_ = new QLabel(connectionRow);
  settingsConnectionText_->setObjectName(QStringLiteral("selfConnectionStatus"));
  connectionLayout->addWidget(settingsConnectionText_);
  connectionLayout->addStretch(1);
  profileTextLayout->addWidget(connectionRow);
  selfProfileLayout->addWidget(profileText, 1);

  auto *settingsPanel = new QWidget(profileContent);
  settingsPanel->setObjectName(QStringLiteral("settingsPanel"));
  auto *settingsPanelLayout = new QVBoxLayout(settingsPanel);
  // 上下留白：边距为 0 时首行标题会紧贴面板上边框，末行也贴着下边框。
  // 左右仍为 0，让行的分隔线横贯整个面板宽度。
  settingsPanelLayout->setContentsMargins(0, UiZoom::s(8), 0, UiZoom::s(8));
  settingsPanelLayout->setSpacing(0);

  settingsNicknameButton_ = new QPushButton(QStringLiteral("编辑昵称"), profileCard);
  settingsNicknameButton_->setObjectName(QStringLiteral("settingsNicknameButton"));
  settingsNicknameButton_->setProperty("settingsRowButton", true);
  settingsNicknameButton_->setEnabled(false);
  selfProfileLayout->addWidget(settingsNicknameButton_);
  connect(settingsNicknameButton_, &QPushButton::clicked, this, [this] {
    if (!maiChatNicknameUpdater_) return;
    AppTextInputDialog::Options options;
    options.title = QStringLiteral("修改昵称");
    options.description = QStringLiteral("最多 32 个字符；留空后显示 MaiChat ID。");
    options.placeholder = QStringLiteral("昵称");
    options.initialText = nicknameDraftPending_ ? pendingNicknameDraft_ :
        (maiChatNicknameProvider_ ? maiChatNicknameProvider_() : QString());
    options.confirmText = QStringLiteral("保存");
    bool accepted = false;
    const QString nickname = AppTextInputDialog::getText(this, options, &accepted).trimmed();
    if (!accepted) return;
    if (nickname.toUcs4().size() > 32 || nickname.toUtf8().size() > 120) {
      pendingNicknameDraft_ = nickname;
      nicknameDraftPending_ = true;
      AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                             QStringLiteral("昵称格式不符合要求"),
                             QStringLiteral("昵称最多 32 个字符，且不能超过 120 字节。"));
      return;
    }
    pendingNicknameDraft_ = nickname;
    nicknameDraftPending_ = true;
    settingsNicknameButton_->setEnabled(false);
    QPointer<MainWindow> self(this);
    maiChatNicknameUpdater_(nickname, [self](bool ok, const QString& error) {
      if (!self) return;
      self->settingsNicknameButton_->setEnabled(true);
      if (!ok) {
        AppMessageDialog::show(self, AppMessageDialog::Kind::Warning,
                               QStringLiteral("昵称保存失败"), error);
        return;
      }
      self->nicknameDraftPending_ = false;
      self->pendingNicknameDraft_.clear();
      self->refreshSettings();
      self->updateStudio();
    });
  });
  auto* accountHeading = new QLabel(QStringLiteral("账号安全"), settingsPanel);
  accountHeading->setObjectName(QStringLiteral("settingsSectionTitle"));
  settingsPanelLayout->addWidget(accountHeading);
  auto* passwordRow = createSettingsRow(QStringLiteral("登录密码"), nullptr, {});
  passwordRow->setToolTip(QStringLiteral("修改后其他设备会退出登录，此电脑保持登录。"));
  settingsPasswordButton_ = new QPushButton(QStringLiteral("修改"), passwordRow);
  settingsPasswordButton_->setObjectName(QStringLiteral("settingsPasswordButton"));
  settingsPasswordButton_->setProperty("settingsRowButton", true);
  settingsPasswordButton_->setEnabled(false);
  qobject_cast<QHBoxLayout*>(passwordRow->layout())->addWidget(settingsPasswordButton_);
  connect(settingsPasswordButton_, &QPushButton::clicked, this, [this] {
    if (passwordChangeRequests_) passwordChangeRequests_->open();
  });
  settingsPanelLayout->addWidget(passwordRow);
  auto *logoutValue = new QLabel(QStringLiteral("当前电脑"), settingsPanel);
  auto *logoutRow = createSettingsRow(
      QStringLiteral("当前登录"), logoutValue, {});
  settingsLogoutButton_ = new QPushButton(QStringLiteral("退出登录"), logoutRow);
  settingsLogoutButton_->setObjectName(QStringLiteral("settingsLogoutButton"));
  settingsLogoutButton_->setProperty("settingsRowButton", true);
  settingsLogoutButton_->setProperty("destructive", true);
  settingsLogoutButton_->setEnabled(false);
  qobject_cast<QHBoxLayout *>(logoutRow->layout())
      ->addWidget(settingsLogoutButton_);
  connect(settingsLogoutButton_, &QPushButton::clicked, this, [this] {
    if (!logoutHandler_) return;
    if (!AppMessageDialog::confirm(
            this, QStringLiteral("退出登录"),
            QStringLiteral("将撤销此电脑的登录并关闭 MaiChat。下次打开可重新登录。"),
            QStringLiteral("退出登录"), true))
      return;
    settingsLogoutButton_->setEnabled(false);
    logoutHandler_();
  });
  settingsPanelLayout->addWidget(logoutRow);

  myPageLayout->addWidget(profileCard);
  myPageLayout->addWidget(settingsPanel);

  myPageLayout->addStretch(1);

  // 本机设置保留同一组控件、连接与持久化路径；个人资料不再混入偏好列表。
  settingsPage_ = new QWidget(contentStack_);
  settingsPage_->setObjectName(QStringLiteral("settingsPage"));
  auto* settingsPageLayout = new QVBoxLayout(settingsPage_);
  settingsPageLayout->setContentsMargins(0, 0, 0, 0);
  settingsPageLayout->setSpacing(0);
  auto* settingsHeader = new QWidget(settingsPage_);
  settingsHeader->setObjectName(QStringLiteral("settingsHeader"));
  auto* settingsHeaderLayout = new QHBoxLayout(settingsHeader);
#ifdef Q_OS_WIN
  // Windows 两页标题固定在滚动区外，切换页面不移动窗口控制。
  settingsHeader->setFixedHeight(UiZoom::s(54));
  settingsHeaderLayout->setContentsMargins(UiZoom::s(36), 0, UiZoom::s(36), 0);
  settingsPageLayout->addWidget(settingsHeader);
#else
  settingsHeaderLayout->setContentsMargins(0, 0, 0, 0);
#endif
  auto* settingsTitle = new QLabel(QStringLiteral("设置"), settingsHeader);
  settingsTitle->setObjectName(QStringLiteral("pageTitle"));
  settingsHeaderLayout->addWidget(settingsTitle);
  settingsHeaderLayout->addStretch(1);

  // 设置项增多时始终滚动，不把各行压缩成重叠控件。
  auto* settingsScroll = new QScrollArea(settingsPage_);
  settingsScroll->setObjectName(QStringLiteral("settingsScroll"));
  settingsScroll->setWidgetResizable(true);
  settingsScroll->setFrameShape(QFrame::NoFrame);
  settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  settingsPageLayout->addWidget(settingsScroll);
  auto* settingsContent = new QWidget(settingsScroll);
  settingsContent->setObjectName(QStringLiteral("settingsContent"));
  settingsScroll->setWidget(settingsContent);
  auto* settingsLayout = makePersonalPageLayout(settingsContent, "settingsBody");
#ifndef Q_OS_WIN
  settingsLayout->addWidget(settingsHeader);
#endif
  auto* appearancePanel = new QWidget(settingsContent);
  appearancePanel->setObjectName(QStringLiteral("settingsPanel"));
  auto* appearanceLayout = new QVBoxLayout(appearancePanel);
  appearanceLayout->setContentsMargins(0, UiZoom::s(8), 0, UiZoom::s(8));
  appearanceLayout->setSpacing(0);
  auto* appearanceHeading = new QLabel(QStringLiteral("通用"), appearancePanel);
  appearanceHeading->setObjectName(QStringLiteral("settingsSectionTitle"));
  appearanceLayout->addWidget(appearanceHeading);
  settingsLayout->addWidget(appearancePanel);

  // This device's notification policy is independent of the signed-in account.
  // Keep the existing settings-row style and preserve message/unread processing.
  settingsDoNotDisturb_ = new QCheckBox(QStringLiteral("开启"), settingsContent);
  settingsDoNotDisturb_->setObjectName(QStringLiteral("settingsDoNotDisturb"));
  settingsDoNotDisturb_->setAccessibleName(QStringLiteral("免打扰模式"));
  settingsDoNotDisturb_->setChecked(MessageNotification::doNotDisturbEnabled());
  auto* doNotDisturbRow = createSettingsRow(
      QStringLiteral("免打扰模式"), nullptr, {});
  settingsDoNotDisturb_->setToolTip(QStringLiteral("不弹出新消息通知，仍接收消息并保留未读数。"));
  doNotDisturbRow->setObjectName(QStringLiteral("settingsDoNotDisturbRow"));
  qobject_cast<QHBoxLayout*>(doNotDisturbRow->layout())->addWidget(settingsDoNotDisturb_);
  appearanceLayout->addWidget(doNotDisturbRow);
  connect(settingsDoNotDisturb_, &QCheckBox::toggled, this,
          &MainWindow::updateDoNotDisturbPreference);

  auto *familyChoice = new QComboBox(settingsContent);
  familyChoice->setObjectName(QStringLiteral("settingsFontFamily"));
  familyChoice->setAccessibleName(QStringLiteral("字体"));
  for (const QString& id : UiZoom::availableFontFamilyIds())
    familyChoice->addItem(UiZoom::fontFamilyTitle(id), id);
  familyChoice->setCurrentIndex(qMax(0, familyChoice->findData(UiZoom::fontFamilyId())));
  auto *familyRow = createSettingsRow(QStringLiteral("字体"), nullptr, {});
  familyChoice->setToolTip(QStringLiteral("普通文字使用所选字体；代码保持等宽。"));
  qobject_cast<QHBoxLayout *>(familyRow->layout())->addWidget(familyChoice);
  appearanceLayout->addWidget(familyRow);
  connect(familyChoice, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
      [this, familyChoice](int index) {
        UiZoom::setFontFamilyId(familyChoice->itemData(index).toString());
        applyUiZoom(false);
      });

  auto *fontChoice = new QComboBox(settingsContent);
  fontChoice->setObjectName(QStringLiteral("settingsTextSize"));
  fontChoice->setAccessibleName(QStringLiteral("字体大小"));
  fontChoice->addItem(QStringLiteral("小"), QStringLiteral("small"));
  fontChoice->addItem(QStringLiteral("标准"), QStringLiteral("standard"));
  fontChoice->addItem(QStringLiteral("大"), QStringLiteral("large"));
  fontChoice->addItem(QStringLiteral("特大"), QStringLiteral("extraLarge"));
  fontChoice->setCurrentIndex(qMax(0, fontChoice->findData(UiZoom::textPreset())));
  auto *fontRow = createSettingsRow(QStringLiteral("字号"), nullptr, {});
  fontChoice->setToolTip(QStringLiteral("调整应用文字和 Markdown，保留标题层级。"));
  qobject_cast<QHBoxLayout *>(fontRow->layout())->addWidget(fontChoice);
  appearanceLayout->addWidget(fontRow);
  connect(fontChoice, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
      [this, fontChoice](int index) {
        UiZoom::setTextPreset(fontChoice->itemData(index).toString());
        applyUiZoom(false);
      });

  auto* storageRow = createSettingsRow(tr("存储空间"), nullptr, {});
  auto* storage = new QPushButton(tr("查看占用"), storageRow);
  storage->setObjectName("settingsStorage");
  qobject_cast<QHBoxLayout*>(storageRow->layout())->addWidget(storage);
  appearanceLayout->addWidget(storageRow);
  connect(storage, &QPushButton::clicked, this, [this] {
    const auto owner = app_.chatState().ownerUserId();
    const auto base = accountAgentDirectory(owner);
    const auto temporary = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (owner.isEmpty() || base.isEmpty() || temporary.isEmpty() || cache.isEmpty()) {
      showToast(tr("请登录后再查看存储空间"), 14, 2800);
      return;
    }
    // Use exactly the directories registered by the desktop storage tool.
    auto* dialog = new DesktopStorageDialog(
        {QDir(temporary).filePath("MaiChatAgentTemp"), cache, QDir(base).filePath("Workspace")},
        [this, owner] { return owner == app_.chatState().ownerUserId(); }, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(&app_, &RemoteIMApplication::connectionChanged, dialog, &QDialog::reject);
    dialog->open();
  });
  settingsLayout->addWidget(buildRemoteDesktopSettingsPanel(settingsContent));
  settingsLayout->addStretch(1);

  cloudDrivePage_ = new QWidget(contentStack_);
  cloudDrivePage_->setObjectName(QStringLiteral("cloudDrivePage"));
  auto* cloudDriveLayout = new QVBoxLayout(cloudDrivePage_);
  cloudDriveLayout->setContentsMargins(0, 0, 0, 0);
  cloudDriveLayout->setSpacing(0);
  cloudDriveDialog_ = new CloudDriveDialog(
      [this] { return videoCircleAccessProvider_ ? videoCircleAccessProvider_()
                                                  : DesktopVideoCircleAccess{}; },
      [this] { return maiChatAccountIdProvider_ ? maiChatAccountIdProvider_()
                                                 : QString(); },
      [this](std::shared_ptr<MaiCloudVod> source, const QString& name) {
        const QString display = QFileInfo(name).fileName().isEmpty() ?
            QStringLiteral("云盘视频.mp4") : QFileInfo(name).fileName();
        auto* player = openCloudVideo(display, std::move(source));
        if (!player) showToast(QStringLiteral("视频无法播放"), 13, 3000);
        return player;
      }, cloudDrivePage_, {}, true);
  cloudDriveDialog_->setErrorHandler([this](const QString& error) {
    showToast(error, 13, 4000);
  });
  cloudDriveLayout->addWidget(cloudDriveDialog_);

  // 远控与主窗口并列，切换聊天或最小化主窗口不会重建视频句柄。
  remoteDesktopView_ = std::make_unique<RemoteDesktopViewPanel>();
  remoteDesktopView_->setAttribute(Qt::WA_QuitOnClose, false);
  connect(remoteDesktopView_.get(), &RemoteDesktopViewPanel::fullScreenChanged,
          this, &MainWindow::applyRemoteDesktopFullScreen);
  connect(remoteDesktopView_.get(), &RemoteDesktopViewPanel::controlToggleRequested,
          this, &MainWindow::toggleRemoteDesktopControl);
  connect(remoteDesktopView_.get(), &RemoteDesktopViewPanel::disconnectRequested,
          this, [this] {
            if (remoteDesktop_ && !remoteDesktopShutdown_)
              remoteDesktop_->stopSession();
          });

  // 采集状态属于本机进程，放在创作中心公共层：左右会话列表和任意
  // 本地/远端会话面板都在它下方，重建会话面板也不能销毁停止入口。
  agentPage_ = new QWidget(contentStack_);
  agentPage_->setObjectName(QStringLiteral("agentPage"));
  {
    // 和消息页一样的两栏：左边会话列表，右边内容。这里不复用消息页那套——
    // 那边一项是"一个人"（头像、未读数、在线状态），这边一项是"一段工作"
    // （标题、工作目录），硬凑到一起两边都别扭。
    auto *agentLayout = new QVBoxLayout(agentPage_);
    agentLayout->setContentsMargins(0, 0, 0, 0);
    agentLayout->setSpacing(0);
    const bool ownsCaptureControl = !screenCaptureControl_;
    if (ownsCaptureControl) screenCaptureControl_ = new DesktopScreenCaptureControl(this);
    auto* captureBar = new DesktopScreenCaptureBar(*screenCaptureControl_, agentPage_);
    // QObject destroys an object's children after its derived destructor. Keep
    // an owned control alive throughout the bar's lifetime, including teardown.
    if (ownsCaptureControl) screenCaptureControl_->setParent(captureBar);
    agentLayout->addWidget(captureBar);

    auto *agentSplitter = new QSplitter(Qt::Horizontal, agentPage_);
    agentSplitter->setObjectName(QStringLiteral("agentContentSplitter"));
    agentSplitter->setChildrenCollapsible(false);
    agentSplitter->setHandleWidth(1);
    agentLayout->addWidget(agentSplitter, 1);

    rebuildAgentPage();
  }

  contentStack_->addWidget(messagesPage_);
  contentStack_->addWidget(cloudDrivePage_);
  contentStack_->addWidget(contactsPage_);
  contentStack_->addWidget(profilePage_);
  contentStack_->addWidget(settingsPage_);
  // **排在最后**。QStackedWidget 默认显示第 0 个，插在 messagesPage_ 前面会让
  // 应用一启动就停在 AI 页——原来的默认页就被我改掉了。
  contentStack_->addWidget(agentPage_);

  rootNavigationSplitter->addWidget(navRail_);
  rootNavigationSplitter->addWidget(contentArea);
  rootNavigationSplitter->setStretchFactor(0, 0);
  rootNavigationSplitter->setStretchFactor(1, 1);
  // 第一格给导航栏的实际定宽。原先写死 180，是导航栏还带文字时的宽度：
  // 收窄成纯图标条之后，多出来的那截就成了导航栏和内容之间一条空白列。
  rootNavigationSplitter->setSizes(QList<int>() << UiZoom::s(64) << 1100);
  rootLayout->addWidget(rootNavigationSplitter, 1);
#ifdef Q_OS_WIN
  windowCaptionControls_ = new QWidget(windowTopInset);
  windowCaptionControls_->setObjectName(QStringLiteral("windowCaptionControls"));
  auto* captionRow = new QHBoxLayout(windowCaptionControls_);
  captionRow->setContentsMargins(0, 0, 0, 0);
  captionRow->setSpacing(0);
  const auto makeCaptionButton = [&](WindowCaptionButton::Action action, const char* name,
                                      const QString& title) {
    auto* button = new WindowCaptionButton(action, windowCaptionControls_);
    button->setObjectName(QString::fromLatin1(name));
    button->setAccessibleName(title);
    button->setToolTip(title);
    captionRow->addWidget(button);
    return button;
  };
  windowMinimizeButton_ = makeCaptionButton(WindowCaptionButton::Action::Minimize,
      "windowMinimizeButton", QStringLiteral("最小化"));
  windowMaximizeButton_ = makeCaptionButton(WindowCaptionButton::Action::Maximize,
      "windowMaximizeButton", QStringLiteral("最大化"));
  windowCloseButton_ = makeCaptionButton(WindowCaptionButton::Action::Close,
      "windowCloseButton", QStringLiteral("关闭"));
  connect(windowMinimizeButton_, &QPushButton::clicked, this, &MainWindow::showMinimized);
  connect(windowMaximizeButton_, &QPushButton::clicked, this, &MainWindow::toggleWindowMaximized);
  connect(windowCloseButton_, &QPushButton::clicked, this, &MainWindow::close);
  connect(contentStack_, &QStackedWidget::currentChanged, this, [this] {
    updateWindowCaptionControls();
    QTimer::singleShot(0, this, [this] { updateWindowCaptionControls(); });
  });
  connect(chatConversationStack_, &QStackedWidget::currentChanged, this,
          [this] { updateWindowCaptionControls(); });
  root->installEventFilter(this);
  rootContent->installEventFilter(this);
  windowBoundaryOutline_ = new WindowBoundaryOutline(this);
  updateWindowBoundary();
  updateWindowCaptionControls();
#endif
}

void MainWindow::applyStyle() {
  QString style = QStringLiteral(R"(
        QMainWindow, #root {
            background: #fafafa;
            color: #171717;
            font-size: @detail;
        }
        /* Qt adds left padding to every tooltip margin, so keep its CSS box small. */
        QToolTip {
            font-family: @font;
            font-size: @metadata;
            padding: 2px 1px;
        }
        #navLogoContainer {
            background: transparent;
        }
        #navLogo {
            min-width: 34px;
            max-width: 34px;
            min-height: 34px;
            max-height: 34px;
            background: transparent;
        }
        /* 形状和颜色都由 statusDotPixmap 画。 */
        #connectionStatusDot {
            background: transparent;
            border: 0;
        }
        #globalSearchBox, #contactsSearchBox {
            min-height: 34px;
            border: 1px solid #dedede;
            border-radius: 9px;
            background: #ffffff;
            color: #171717;
            padding: 0 8px;
            font-size: @detail;
        }
        #globalSearchBox:focus, #contactsSearchBox:focus {
            border-color: #d4d4d4;
        }
        #globalSearchResults {
            background: #ffffff;
            border: 1px solid #dedede;
            border-radius: 10px;
            padding: 4px;
            font-size: @detail;
        }
        #globalSearchResults::item {
            border-radius: 8px;
            padding: 6px 10px;
            color: #171717;
        }
        #globalSearchResults::item:selected, #globalSearchResults::item:hover {
            background: #ededed;
            color: #171717;
        }
        /* 纯图标：不再留文字的左内边距，图标居中，宽高一致，
           否则一列图标会因为各自的留白不同而看起来大小不一。 */
        #messagesNavButton, #cloudNavButton, #agentNavButton, #connectorNavButton,
        #contactsNavButton, #settingsNavButton, #preferencesNavButton {
            min-width: 44px;
            max-width: 44px;
            min-height: 44px;
            max-height: 44px;
            border: 0;
            border-radius: 10px;
            padding: 0;
            background: transparent;
        }
        #messagesNavButton[selected="false"]:hover, #cloudNavButton[selected="false"]:hover,
        #agentNavButton[selected="false"]:hover, #connectorNavButton[selected="false"]:hover, #contactsNavButton[selected="false"]:hover,
        #settingsNavButton[selected="false"]:hover, #preferencesNavButton[selected="false"]:hover {
            background: #ededed;
        }
        #messagesNavButton[selected="true"], #cloudNavButton[selected="true"],
        #agentNavButton[selected="true"], #connectorNavButton[selected="true"], #contactsNavButton[selected="true"],
        #settingsNavButton[selected="true"], #preferencesNavButton[selected="true"] {
            border: 0;
            background: transparent;
        }
        #navLogoContainer {
            border: 0;
            border-radius: 10px;
            padding: 0;
            background: transparent;
        }
        #navLogoContainer:hover { background: #ededed; }
        #conversationPane {
            background: #fafafa;
            border: 0;
        }
        #conversationToolbar {background:#f5f5f5;}
        #conversationHeaderDivider {background:#dedede;border:0;}
        #conversationSectionTitle {
            color: #171717;
            font-size: @title;
            font-weight: 600;
        }
        #friendRequestsButton {
            min-height: 30px;
            border: 1px solid #dedede;
            border-radius: 8px;
            background: #ffffff;
            color: #171717;
            font-size: @metadata;
            padding: 0 10px;
        }
        #friendRequestsButton:hover { background: #f0f0f0; }
        #pageTitle {
            color: #171717;
            font-size: @title;
            font-weight: 600;
        }
        QPushButton[chatHeaderIcon="true"] {
            min-width: 28px;
            max-width: 28px;
            min-height: 28px;
            max-height: 28px;
            border: 0;
            border-radius: 8px;
            background: transparent;
        }
        #addConversationButton {
            min-width: 34px;
            max-width: 34px;
            min-height: 34px;
            max-height: 34px;
            border: 0;
            border-radius: 8px;
            background: transparent;
            padding: 0;
        }
        QPushButton[chatHeaderIcon="true"]:hover, #addConversationButton:hover {
            background: #ededed;
        }
        #addConversationButton:pressed { background: #ededed; }
        #addConversationButton:focus { border: 1px solid #d4d4d4; }
        #conversationList {
            background: #ffffff;
            outline: 0;
        }
        #conversationList::item {
            min-height: 72px;
            padding: 0;
            color: #404040;
        }
        #conversationList::item:selected {
            background: #f0f0f0;
            border: 0;
        }
        #contactsPage { background: #ffffff; }
        #profilePage, #profileContent, #profileScroll, #profileBody,
        #settingsPage, #settingsContent, #settingsScroll, #settingsBody {
            background: #fafafa;
        }
        #contactsDirectoryPane {
            background: #fafafa;
            border-right: 1px solid #dedede;
        }
        #contactHintPane, #contactProfilePane, #contactProfileStack {
            background: #ffffff;
        }
        #contactProfileName {
            color: #171717;
            font-size: @heading1;
            font-weight: 600;
        }
        #contactProfileAccountCard {
            background: #fafafa;
            border: 1px solid #dedede;
            border-radius: 12px;
        }
        #contactProfileAccountTitle { color: #737373; font-size: @metadata; }
        #contactProfileAccountId { color: #171717; font-size: @detail; }
        #contactProfileCopyButton { color: #171717; border: 0; background: transparent; }
        /* Match the iOS profile action; the deeper sky start preserves white text contrast. */
        #contactProfileMessageButton {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #087bb7, stop:1 #2563db);
            color: #ffffff; border: 0;
            border-radius: 12px; min-height: 44px; font-weight: 600;
        }
        #contactSessionRelay {
            background: #ffffff; color: #1759b8; border: 1px solid #dedede;
            border-radius: 12px; min-height: 44px; font-weight: 500;
        }
        #contactProfileDeleteButton {
            background: #ffffff; color: #c62828; border: 1px solid #dedede;
            border-radius: 12px; min-height: 44px;
        }
        #contactsList {
            background: transparent;
            outline: 0;
        }
        #contactsList::item {
            min-height: 52px;
            padding: 0;
            color: #404040;
        }
        #contactsList::item:selected {
            background: #f0f0f0;
            border: 0;
        }
        /* 左侧两个列表的纵向滚动条收窄到 8px。Qt 默认那条约 17px，
           再乘上界面缩放就更宽——用户看到的就是行右边一整条灰带。
           这里只改这两个列表：消息区和其它滚动条不动。
           仍然是 Qt 原生滚动条（没有换成覆盖式控件），所以拖动滑块、
           滚轮、点轨道翻页这些行为都保持原样。
           px 值会被 UiZoom::scaleQss 按当前缩放换算，不写死物理像素。 */
        #conversationList QScrollBar:vertical, #contactsList QScrollBar:vertical {
            background: transparent;
            width: 8px;
            margin: 0;
        }
        #conversationList QScrollBar::handle:vertical,
        #contactsList QScrollBar::handle:vertical {
            background: #dedede;
            border-radius: 4px;
            min-height: 24px;
        }
        #conversationList QScrollBar::handle:vertical:hover,
        #contactsList QScrollBar::handle:vertical:hover {
            background: #b3b3b3;
        }
        /* 上下箭头按钮置零，否则 8px 宽度下它们会挤成两个色块。 */
        #conversationList QScrollBar::add-line:vertical,
        #conversationList QScrollBar::sub-line:vertical,
        #contactsList QScrollBar::add-line:vertical,
        #contactsList QScrollBar::sub-line:vertical {
            height: 0;
            border: 0;
            background: transparent;
        }
        #conversationList QScrollBar::add-page:vertical,
        #conversationList QScrollBar::sub-page:vertical,
        #contactsList QScrollBar::add-page:vertical,
        #contactsList QScrollBar::sub-page:vertical {
            background: transparent;
        }
        #contactHintTitle {
            color: #171717;
            font-size: @body;
            font-weight: 600;
        }
        #contactHintSubtitle {
            color: #737373;
            font-size: @detail;
        }
        #selfProfileCard {
            background: #ffffff;
            border: 1px solid #ededed;
            border-radius: 16px;
        }
        #selfProfileName { color: #171717; font-size: @title; font-weight: 600; }
        #selfProfileId { color: #737373; font-size: @detail; }
        #selfConnectionStatus { color: #737373; font-size: @metadata; }
        #selfConnectionStatus[connected="true"] { color: #737373; }
        #settingsPanel {
            background: #ffffff;
            border: 1px solid #ededed;
            border-radius: 14px;
        }
        /* 左边距跟各行标题（行内边距 18px）对齐；上边距不能是 0，
           否则标题直接贴在面板上边框上，看着像挤在线上。 */
        #settingsSectionTitle {
            color: #171717;
            font-size: @body;
            font-weight: 700;
            padding: 10px 0 10px 18px;
        }
        #settingsRadio {
            color: #404040;
            font-size: @detail;
            spacing: 8px;
        }
        #settingsRowButton, QPushButton[settingsRowButton="true"] {
            background: #f0f0f0;
            border: 1px solid #dedede;
            border-radius: 8px;
            color: #171717;
            font-size: @detail;
            font-weight: 700;
            padding: 6px 16px;
        }
        #settingsRowButton:hover, QPushButton[settingsRowButton="true"]:hover {
            background: #dedede;
        }
        QPushButton[settingsRowButton="true"][destructive="true"] {
            color: #c62828;
            background: #f5f5f5;
            border-color: #dedede;
        }
        QPushButton[settingsRowButton="true"]:disabled {
            color: #a3a3a3;
            background: #fafafa;
            border-color: #ededed;
        }
        /* 背景必须透明：面板布局边距为 0，行控件正好铺在面板那 1px 边框上，
           行一旦有不透明背景就会把左右竖边整段盖掉（只剩标题区那一小截还在）。
           白底由 #settingsPanel 提供，行只负责底部分隔线。 */
        #settingsRow {
            background: transparent;
            border-bottom: 1px solid #f0f0f0;
        }
        #settingsRowTitle {
            color: #171717;
            font-size: @body;
            font-weight: 400;
        }
        #settingsRowHelper {
            color: #737373;
            font-size: @metadata;
        }
        #chatContentPane {
            background: #ffffff;
        }
        #chatHeader {
            background: #ffffff;
            border-bottom: 1px solid #dedede;
        }
        #chatTitle {
            color: #171717;
            font-size: @body;
            font-weight: 600;
        }
        #messageScroll, #messageContainer {
            background: #ffffff;
        }
        /* 消息区滚动条常显（见构造处的说明），样式与左侧列表一致：细条、透明轨道、
           无箭头按钮，常显也不碍眼。 */
        #messageScroll QScrollBar:vertical {
            background: transparent;
            width: 8px;
            margin: 0;
        }
        #messageScroll QScrollBar::handle:vertical {
            background: #dedede;
            border-radius: 4px;
            min-height: 24px;
        }
        #messageScroll QScrollBar::handle:vertical:hover {
            background: #b3b3b3;
        }
        #messageScroll QScrollBar::add-line:vertical,
        #messageScroll QScrollBar::sub-line:vertical {
            height: 0;
            border: 0;
            background: transparent;
        }
        #messageScroll QScrollBar::add-page:vertical,
        #messageScroll QScrollBar::sub-page:vertical {
            background: transparent;
        }
        #composerPanel {
            background: #ffffff;
            border: 0;
        }
        #messageEditor {
            border: 1px solid #d4d4d4;
            border-radius: 14px;
            background: #ffffff;
            color: #171717;
            padding: 10px 52px 46px 13px;
            font-size: @body;
        }
        #messageEditor:focus {
            border-color: #b3b3b3;
        }
        #sendButton {
            border-radius: 18px;
            border: 0;
            background: #171717;
            padding: 0;
        }
        #sendButton:hover {
            background: #171717;
        }
        #sendButton:pressed {
            background: #171717;
        }
        #sendButton:disabled {
            background: #dedede;
        }
        QSplitter::handle {
            background: transparent;
        }
        QSplitter::handle:horizontal {
            width: 1px;
        }
        QSplitter::handle:vertical {
            height: 1px;
        }
        QSplitter::handle:hover {
            background: transparent;
        }
        /* Distinguish the conversation column without widening its drag handle. */
        QSplitter#contentSplitter::handle:horizontal {
            background: #dedede;
        }
    )");
#ifdef Q_OS_MACOS
  // Cocoa's native checkbox indicator sits above Qt's pixel-font label. Paint
  // these two indicators in the same QSS content box; keep QCheckBox's normal
  // text hit target, keyboard handling, accessibility and preference signals.
  style += QStringLiteral(R"(
        #settingsDoNotDisturb, #remoteControlToggle { spacing: 6px; }
        #settingsDoNotDisturb::indicator, #remoteControlToggle::indicator {
            width: 14px;
            height: 14px;
            border: 1px solid transparent;
            border-radius: 5px;
            background: #e6e6e6;
        }
        #settingsDoNotDisturb::indicator:checked, #remoteControlToggle::indicator:checked {
            background: #171717;
            image: url(:/maichat/icons/settings-check.svg);
        }
        #settingsDoNotDisturb::indicator:focus, #remoteControlToggle::indicator:focus {
            border-color: #171717;
        }
        #settingsDoNotDisturb::indicator:disabled, #remoteControlToggle::indicator:disabled {
            background: #f0f0f0;
        }
        #settingsDoNotDisturb::indicator:checked:disabled, #remoteControlToggle::indicator:checked:disabled {
            background: #b3b3b3;
        }
    )");
#endif
  UiZoom::setStyle(this, style);
}

void MainWindow::bindSignals() {
  connect(&app_, &RemoteIMApplication::selfProfileChanged, this, [this] {
    if (auto *logo = findChild<QLabel *>(QStringLiteral("navLogo"))) {
      static_cast<AccountAvatarLabel *>(logo)->setProfile(app_.selfProfile());
      requestAvatarPixmap(app_.selfProfile().avatarUrl, logo);
    }
    refreshSettings();
  });
  // 整体缩放（飞书式）：Ctrl+= / Ctrl++（小键盘）放大，Ctrl+- 缩小，Ctrl+0
  // 复位。
  connect(new QShortcut(QKeySequence(Qt::CTRL + Qt::Key_Equal), this),
          &QShortcut::activated, this,
          [this] { changeUiZoom(UiZoom::step()); });
  connect(new QShortcut(QKeySequence(Qt::CTRL + Qt::Key_Plus), this),
          &QShortcut::activated, this,
          [this] { changeUiZoom(UiZoom::step()); });
  connect(new QShortcut(QKeySequence(Qt::CTRL + Qt::Key_Minus), this),
          &QShortcut::activated, this,
          [this] { changeUiZoom(-UiZoom::step()); });
  connect(new QShortcut(QKeySequence(Qt::CTRL + Qt::Key_0), this),
          &QShortcut::activated, this, [this] { resetUiZoom(); });

  connect(&app_, &RemoteIMApplication::stateChanged, this,
          [this] { refresh(); updateVisibleReadCursor(); });
  connect(&app_, &RemoteIMApplication::groupsChanged, this, [this] {
    refreshContacts();
    refreshGroupConversation();
    updateVisibleReadCursor();
  });
  connect(&app_, &RemoteIMApplication::selectionChanged, this,
          [this](const QString &) { refreshSelectedConversation(); });
  // 窗口可能在登录完成后才创建，不能只等下一次 connectionChanged 才启用冷头像。
  // 将头像准入和预取单独同步，避免初始化时重放绑定恢复等连接事件的业务副作用。
  const auto updateAvatarConnection = [this](bool connected) {
    auto *logo = findChild<QLabel *>(QStringLiteral("navLogo"));
    if (logo)
      logo->setProperty("avatarRequestsEnabled", connected);
    if (conversationList_) {
      conversationList_->setProperty("avatarRequestsEnabled", connected);
      conversationList_->viewport()->setProperty("avatarRequestsEnabled",
                                                 connected);
    }
    if (contactsList_) {
      contactsList_->setProperty("avatarRequestsEnabled", connected);
      contactsList_->viewport()->setProperty("avatarRequestsEnabled",
                                             connected);
    }
    if (connected) {
      failedAvatarUrls().clear();
      requestAvatarPixmap(app_.selfProfile().avatarUrl, logo);
      for (const RemoteIMContact &contact : app_.chatState().contacts()) {
        requestAvatarPixmap(contact.avatarUrl, conversationList_);
        requestAvatarPixmap(contact.avatarUrl, contactsList_);
      }
    }
  };
  connect(
      &app_, &RemoteIMApplication::connectionChanged, this,
      [this, updateAvatarConnection](bool connected) {
        updateAvatarConnection(connected);
        updateConnectionIndicator();
        refreshSettings();
      });
  updateAvatarConnection(app_.isConnected());
  connect(
      &app_, &RemoteIMApplication::errorMessage, this,
      [this](const QString &message) {
        if (QCoreApplication::arguments().contains(QStringLiteral("--smoke")))
          return;
        AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                               QStringLiteral("IM"), message);
      });
  connect(&app_, &RemoteIMApplication::friendRequestSent, this, [this] {
    showToast(QStringLiteral("好友申请已发送，等待对方同意"), 14, 3000);
  });
  connect(addContactButton_, &QPushButton::clicked, this, [this] {
    auto *menu = new QMenu(addContactButton_);
    menu->setObjectName(QStringLiteral("conversationAddMenu"));
  menu->setProperty("maichatPopupSurface", true);
  menu->setProperty("maichatPopupRole", QStringLiteral("message"));
    menu->setAccessibleName(QStringLiteral("添加会话或好友"));
    applyMessageContextMenuStyle(*menu);
    menu->setMinimumWidth(UiZoom::s(192));
    QAction* create = menu->addAction(
        makeLineIcon(LineIconKind::Contacts, kMenuIconColor), QStringLiteral("发起群聊"));
    create->setObjectName(QStringLiteral("createGroupAction"));
    QAction* addFriend = menu->addAction(
        makeLineIcon(LineIconKind::Add, kMenuIconColor), QStringLiteral("添加朋友"));
    addFriend->setObjectName(QStringLiteral("addFriendAction"));
    // Virtual contacts point to authenticated shared rooms. Display names
    // never become account credentials or a routing key.
    auto* codexFriends = menu->addMenu(makeLineIcon(LineIconKind::Connector, kMenuIconColor),
                                       QStringLiteral("连接 Codex 好友"));
    codexFriends->setObjectName("codexFriendsMenu");
    applyMessageContextMenuStyle(*codexFriends);
    // The Agent sidebar only contains native rooms. The contact menu uses
    // the complete live catalog, including when the connector tab is unopened.
    const auto catalog = sessionSync_ ? sessionSync_->remoteSessions() : QJsonArray{};
    for (const auto& value : catalog) {
      const auto room = value.toObject();
      const auto id = room.value("id").toString();
      if (!id.startsWith("hcx_")) continue;
      auto label = room.value("device_name").toString() + " · " + room.value("title").toString();
      if (!room.value("online").toBool()) label += QStringLiteral("（离线）");
      auto* choice = codexFriends->addAction(label.replace("&", "&&"));
      connect(choice, &QAction::triggered, this, [this, room] {
        if (accountDisconnectPending_ || !sessionSync_) return;
        for (const auto& value : sessionSync_->remoteSessions()) {
          const auto current = value.toObject();
          if (room["id"] != current["id"] || room["device_slot"] != current["device_slot"] ||
              room["device_id"] != current["device_id"] || room["login_session_id"] != current["login_session_id"]) continue;
          connectorNavButton_->click();
          if (connectorPage_) connectorPage_->openRemoteSession(current);
          return;
        }
        showToast(QStringLiteral("此会话已停止共享，请刷新列表"), 13, 2500);
      });
    }
    if (codexFriends->isEmpty()) {
      codexFriends->addAction(QStringLiteral("暂无其他设备共享的会话"))->setEnabled(false);
    }
    codexFriends->addSeparator();
    connect(codexFriends->addAction(QStringLiteral("打开本机连接器")), &QAction::triggered,
            connectorNavButton_, &QPushButton::click);
    menu->addSeparator();
    QAction* requests = menu->addAction(
        makeLineIcon(LineIconKind::Messages, kMenuIconColor), QStringLiteral("好友申请"));
    requests->setObjectName(QStringLiteral("friendRequestsAction"));
    connect(create, &QAction::triggered, this, [this] { openCreateGroupDialog(); });
    connect(addFriend, &QAction::triggered, this, [this] { openAddContactDialog(); });
    connect(requests, &QAction::triggered, this, [this] { openFriendRequestsDialog(); });
    // 使用与消息右键菜单一致的圆角卡片。先定稿菜单尺寸，再把右边缘对齐加号；
    // QMenu::popup 继续处理屏幕边缘避让，Esc 收起后回到加号而不改变当前会话。
    connect(menu, &QMenu::aboutToHide, addContactButton_, [this] {
      addContactButton_->setDown(false);
      addContactButton_->setFocus(Qt::PopupFocusReason);
    });
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->ensurePolished();
    const int menuWidth = menu->sizeHint().expandedTo(menu->minimumSize()).width();
    addContactButton_->setDown(true);
    menu->popup(addContactButton_->mapToGlobal(
        QPoint(addContactButton_->width() - menuWidth,
               addContactButton_->height() + UiZoom::s(6))));
  });
  connect(groupMessageEditor_, &QTextEdit::textChanged, this, [this] {
    groupSendButton_->setEnabled(!groupMessageEditor_->toPlainText().trimmed().isEmpty()
                                 && app_.isConnected());
  });
  groupSendButton_->setEnabled(false);
  connect(groupSendButton_, &QPushButton::clicked, this, [this] {
    const QString message = groupMessageEditor_->toPlainText().trimmed();
    if (app_.sendGroupText(activeGroupId_, message)) groupMessageEditor_->clear();
  });
  connect(new QShortcut(QKeySequence(Qt::CTRL + Qt::Key_Return), groupMessageEditor_),
          &QShortcut::activated, groupSendButton_, &QPushButton::click);
  // 搜索一次要扫所有会话的消息，绝不能挂在每次按键上跑：会话上千条时输入会发涩。
  // 与命令提示条同一套做法——停顿 150ms 才真正执行，输入法组词期间一律不跑。
  globalSearchUpdateTimer_ = new QTimer(this);
  globalSearchUpdateTimer_->setSingleShot(true);
  globalSearchUpdateTimer_->setInterval(150);
  connect(globalSearchUpdateTimer_, &QTimer::timeout, this, [this] {
    // 必须先搜索再过滤：过滤要用搜索算出的 peersWithSearchHits_，
    // 反过来的话会话列表用的是上一次的结果，看着像「少了一个会话」。
    refreshGlobalSearchResults();
    applyConversationFilter();
  });
  connect(navSearchInput_, &QLineEdit::textChanged, this, [this] {
    // 清空是个例外：立刻收起结果、恢复会话列表，不该让人等 150ms。
    if (navSearchInput_->text().trimmed().isEmpty()) {
      globalSearchUpdateTimer_->stop();
      refreshGlobalSearchResults();
      applyConversationFilter();
      return;
    }
    globalSearchUpdateTimer_->start();
  });
  connect(globalSearchResults_, &QListWidget::itemClicked, this,
          &MainWindow::openGlobalSearchResult);
  connect(globalSearchResults_, &QListWidget::itemActivated, this,
          &MainWindow::openGlobalSearchResult);
  // 回车直接打开第一条命中，不必先用方向键选中。
  connect(navSearchInput_, &QLineEdit::returnPressed, this, [this] {
    if (!globalSearchResults_ || globalSearchResults_->count() == 0)
      return;
    QListWidgetItem *first = globalSearchResults_->currentItem();
    if (!first)
      first = globalSearchResults_->item(0);
    openGlobalSearchResult(first);
  });
  // 联系人搜索不用防抖：它只扫好友表（几十条量级）并且是纯字符串比对，
  // 不像消息搜索那样要扫遍每个会话的全部消息，挂在按键上也不会发涩。
  connect(contactsSearchInput_, &QLineEdit::textChanged, this,
          [this] { applyContactFilter(); });
  auto *globalSearchEscape =
      new QShortcut(QKeySequence(Qt::Key_Escape), navSearchInput_);
  globalSearchEscape->setContext(Qt::WidgetWithChildrenShortcut);
  connect(globalSearchEscape, &QShortcut::activated, this,
          &MainWindow::closeGlobalSearchResults);
  auto *contactsSearchEscape =
      new QShortcut(QKeySequence(Qt::Key_Escape), contactsSearchInput_);
  contactsSearchEscape->setContext(Qt::WidgetWithChildrenShortcut);
  connect(contactsSearchEscape, &QShortcut::activated, this,
          [this] { contactsSearchInput_->clear(); });
  connect(messageNavButton_, &QPushButton::clicked, this,
          [this] { showMessagesPage(); });
  connect(cloudNavButton_, &QPushButton::clicked, this,
          [this] { showCloudDrivePage(); });
  connect(contactsNavButton_, &QPushButton::clicked, this,
          [this] { showContactsPage(); });
  connect(settingsNavButton_, &QPushButton::clicked, this,
          [this] { showProfilePage(); });
  connect(selfProfileButton_, &QPushButton::clicked, this,
          [this] { showProfilePage(); });
  connect(preferencesNavButton_, &QPushButton::clicked, this,
          [this] { showSettingsPage(); });
  connect(connectorNavButton_, &QPushButton::clicked, this, [this] {
    if (accountDisconnectPending_) return;
    if (!connectorPage_) {
      connectorPage_ = new HostCodexPage(maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : QString(), contentStack_);
      const auto owner = app_.chatState().ownerUserId();
      const auto account = maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : QString();
      connectorPage_->setToolService(sharedToolService(), [window=QPointer<MainWindow>(this),owner,account] {
        return window && !window->accountDisconnectPending_ && !account.isEmpty() &&
               window->maiChatAccountIdProvider_ && window->maiChatAccountIdProvider_() == account &&
               window->app_.chatState().ownerUserId() == owner;
      }, [this](const QString& id) {
        for (const auto& group : app_.groups())
          if (group.groupId == id) return group.name;
        return QString();
      });
      connectorPage_->makeRemotePanel = [this](QWidget* parent) {
        auto* panel = new RemoteAgentPanel(parent, QDir(accountAgentDirectory(app_.chatState().ownerUserId()))
            .filePath(QStringLiteral("remote-connector-outbox.json")));
        panel->setConversationHostBinder([guard = QPointer<MainWindow>(this)](
            ConversationMessageView* row, ConversationMessageView::Actions actions,
            ConversationMessageView::ForwardPreparer prepare) {
          if (guard) guard->bindConversationHostActions(row, std::move(actions), std::move(prepare));
        });
        wireRemoteAgentPanel(panel);
        return panel;
      };
      connectorPage_->setSessionSync(sessionSync_);
      contentStack_->addWidget(connectorPage_);
    }
    contentStack_->setCurrentWidget(connectorPage_);
    syncNavigationSelection();
  });
  connect(agentNavButton_, &QPushButton::clicked, this,
          [this] { showAgentPage(); });
  connect(contentStack_, &QStackedWidget::currentChanged, this,
          [this] { syncNavigationSelection(); });
  connect(sendButton_, &QPushButton::clicked, this,
          [this] { sendCurrentText(); });
  connect(messageEditor_, &QTextEdit::textChanged, this, [this] {
    if (restoringComposer_) return;
    if (studioMode_) {
      saveStudioDraft();
      updateComposerState();
      return;
    }
    RemoteDiagnostics::PerformanceSpan performance("composer-change");
    updateComposerState();
    app_.setHumanTypingActive(messageEditor_->hasFocus() &&
                              !messageEditor_->toPlainText().isEmpty());
  });
  connect(&app_, &RemoteIMApplication::activityChanged, this,
          [this](const QString &peerId) {
            if (studioMode_ || peerId != app_.chatState().selectedPeerId())
              return;
            updateActivityBubble();
          });
  conversationList_->installEventFilter(this);
  contactsList_->installEventFilter(this);
  conversationList_->setContextMenuPolicy(Qt::CustomContextMenu);
  contactsList_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(conversationList_, &QListWidget::customContextMenuRequested, this,
          [this](const QPoint &pos) { showConversationContextMenu(pos); });
  connect(contactsList_, &QListWidget::customContextMenuRequested, this,
          [this](const QPoint &pos) {
            showContactContextMenu(contactsList_, pos);
          });
  connect(conversationList_, &QListWidget::currentItemChanged, this,
          [this](QListWidgetItem *current) {
            if (!current)
              return;
            // Changing pages may refresh and reorder the list. Copy the
            // selection before closing the previous room or restoring drafts.
            const auto device = current->data(StudioDeviceRole).toString();
            const auto userId = current->data(UserIdRole).toString();
            const bool group = current->data(IsChatGroupRole).toBool();
            if (!device.isEmpty()) {
              openStudio(device, userId);
              return;
            }
            const bool wasStudio = studioMode_;
            if (wasStudio) closeStudio();
            if (group) {
              openGroupConversation(userId);
              return;
            }
            activeGroupId_.clear();
            app_.clearSelectedGroup();
            chatConversationStack_->setCurrentIndex(0);
            if (userId.isEmpty())
              return;
            if (wasStudio || userId != app_.chatState().selectedPeerId())
              app_.selectPeer(userId);
            if (wasStudio) {
              notificationTracker_.clear(userId);
              updateVisibleReadCursor();
              messageEditor_->setFocus();
            }
            // 搜索状态下，左列被过滤成「有命中的会话」。点进去只打开会话而不定位，
            // 等于筛出来了还得自己找——和右侧结果面板点进去的行为也不一致。
            const QString needle =
                navSearchInput_ ? navSearchInput_->text().trimmed() : QString();
            if (needle.isEmpty())
              return;
            const QString hitId = bestSearchHitId(userId, needle);
            if (hitId.isEmpty())
              return;
            // 切会话会整屏重建气泡，高度要等一次布局才定下来；和结果面板走同一套延后定位。
            QTimer::singleShot(0, this, [this, userId, hitId] {
              if (app_.chatState().selectedPeerId() == userId)
                highlightMessage(hitId);
            });
          });
  auto openContactProfile = [this](QListWidgetItem *item) {
    if (!item)
      return;
    if (item->data(IsGroupHeaderRole).toBool()) {
      // 点表头就是折叠/展开。整行都可点，不必去瞄那个小三角。
      toggleContactGroupCollapsed(item->data(GroupNameRole).toString());
      return;
    }
    const auto device = item->data(StudioDeviceRole).toString();
    if (!device.isEmpty()) {
      openStudio(device);
      return;
    }
    const QString userId = item->data(Qt::UserRole).toString();
    if (userId.isEmpty())
      return;
    selectedContactProfileUserId_ = userId;
    refreshContactProfile();
  };
  connect(contactsList_, &QListWidget::itemClicked, this,
          openContactProfile);
  connect(contactsList_, &QListWidget::itemActivated, this,
          openContactProfile);
}

void MainWindow::refresh() {
  refreshContacts();
  refreshContactDirectory();
  refreshSettings();
  refreshMessages();
  updateRemoteDesktopButton();
}

void MainWindow::refreshSelectedConversation() {
  if (studioMode_) return;
  activeGroupId_.clear();
  app_.clearSelectedGroup();
  chatConversationStack_->setCurrentIndex(0);
  const QString selectedPeer = app_.chatState().selectedPeerId();
  {
    QSignalBlocker blocker(conversationList_);
    for (int row = 0; row < conversationList_->count(); ++row) {
      QListWidgetItem *item = conversationList_->item(row);
      if (item->data(StudioDeviceRole).isValid() || item->data(UserIdRole).toString() != selectedPeer)
        continue;
      if (conversationList_->currentItem() != item)
        conversationList_->setCurrentItem(item);
      if (item->data(UnreadRole).toInt() != 0)
        item->setData(UnreadRole, 0);
      break;
    }
  }
  conversationList_->viewport()->update();
  refreshMessages();
  updateRemoteDesktopButton();
  if (appIsForegroundVisible())
    notificationTracker_.clear(selectedPeer);
}

void MainWindow::openGroupConversation(const QString& groupId) {
  const QString id = groupId.trimmed();
  if (id.isEmpty()) return;
  activeGroupId_ = id;
  app_.selectGroup(id);
  chatConversationStack_->setCurrentWidget(groupConversationPane_);
  showMessagesPage();
  {
    QSignalBlocker blocker(conversationList_);
    for (int row = 0; row < conversationList_->count(); ++row) {
      QListWidgetItem *item = conversationList_->item(row);
      if (!item->data(IsChatGroupRole).toBool() ||
          item->data(UserIdRole).toString() != id) continue;
      conversationList_->setCurrentItem(item);
      break;
    }
  }
  refreshGroupConversation();
  groupMessageEditor_->setFocus();
}

void MainWindow::refreshGroupConversation() {
  if (activeGroupId_.isEmpty() || !groupConversationPane_) return;
  RemoteIMGroup selected;
  bool found = false;
  for (const RemoteIMGroup& group : app_.groups()) {
    if (group.groupId != activeGroupId_) continue;
    selected = group;
    found = true;
    break;
  }
  if (!found) {
      cancelEarlierGroupMessages();
      ++groupPageGeneration_;
      if (groupHistoryTrigger_) groupHistoryTrigger_->reset();
      renderedGroupId_.clear();
      activeGroupId_.clear();
      chatConversationStack_->setCurrentIndex(0);
      return;
  }
  groupTitleLabel_->setText(selected.name);
  groupSubtitleLabel_->setText(selected.memberCount > 0
      ? QStringLiteral("%1 位成员 · 群聊").arg(selected.memberCount)
      : QStringLiteral("群聊"));
  groupSendButton_->setEnabled(app_.isConnected() &&
                                !groupMessageEditor_->toPlainText().trimmed().isEmpty());
  auto* scroll = groupMessageScroll_->verticalScrollBar();
  const bool same = renderedGroupId_ == activeGroupId_;
  GroupAnchor anchor = same ? groupViewportAnchor() : groupAnchors_.value(activeGroupId_);
  const bool tail =
      same ? (scroll->maximum() - scroll->value() <= UiZoom::s(12) && !groupEarlierIntent_) : anchor.id.isEmpty();
  if (!same) {
      if (!renderedGroupId_.isEmpty()) groupAnchors_[renderedGroupId_] = groupViewportAnchor();
      cancelEarlierGroupMessages();
      if (groupHistoryTrigger_) groupHistoryTrigger_->reset();
      ++groupPageGeneration_;
      for (auto* row : groupRows_) {
          groupMessageLayout_->removeWidget(row);
          row->hide();
          row->deleteLater();
      }
      groupRows_.clear();
      renderedGroupId_ = activeGroupId_;
  }
  if (groupEmpty_) {
      groupMessageLayout_->removeWidget(groupEmpty_);
      groupEmpty_->hide();
      groupEmpty_->deleteLater();
      groupEmpty_ = nullptr;
  }
  const auto messages = app_.groupMessages(activeGroupId_);
  QSet<QString> ids;
  int position = 0;
  for (const auto& message : messages) {
      ids.insert(message.id);
      auto* row = groupRows_.value(message.id);
      if (row && row->property("groupMedia").toString()!=message.mediaPath) {
          groupMessageLayout_->removeWidget(row);
          row->hide();
          row->deleteLater();
          row=nullptr;
      }
      if (!row) {
          row = createGroupMessageRow(message);
          groupRows_.insert(message.id, row);
      } else {
          auto* body = row->findChild<QLabel*>(QStringLiteral("groupMessageText"));
          if (body && body->text() != message.text) {
              const int start = body->selectionStart();
              const QString selected = body->selectedText();
              body->setText(message.text);
              if (start >= 0 && message.text.mid(start, selected.size()) == selected)
                  body->setSelection(start, selected.size());
          }
          if (auto* meta = row->findChild<QLabel*>(QStringLiteral("groupMessageMetadata")))
              meta->setText(
                  message.failed ? QStringLiteral("发送失败")
                  : message.pending
                      ? QStringLiteral("发送中…")
                      : QDateTime::fromMSecsSinceEpoch(message.createdAtMillis).toString(QStringLiteral("HH:mm")));
      }
      if (position >= groupMessageLayout_->count() || groupMessageLayout_->itemAt(position)->widget() != row) {
          groupMessageLayout_->removeWidget(row);
          groupMessageLayout_->insertWidget(position, row);
      }
      ++position;
  }
  for (auto it = groupRows_.begin(); it != groupRows_.end();) {
      if (ids.contains(it.key())) {
          ++it;
          continue;
      }
      auto* row = it.value();
      groupMessageLayout_->removeWidget(row);
      row->hide();
      row->deleteLater();
      it = groupRows_.erase(it);
  }
  if (messages.isEmpty()) {
      groupEmpty_ =
          new QLabel(app_.isGroupHistoryLoading(activeGroupId_) ? QStringLiteral("正在加载群消息…")
                                                                : QStringLiteral("还没有消息，发一条文字开始聊天"),
                     groupMessageContainer_);
      groupEmpty_->setObjectName(QStringLiteral("groupEmptyState"));
      groupEmpty_->setAlignment(Qt::AlignCenter);
      UiPalette::setStyleSheet(groupEmpty_, QStringLiteral("color:#a3a3a3;padding:35px;"));
      groupMessageLayout_->insertWidget(0, groupEmpty_);
  }
  const QString group = activeGroupId_;
  const quint64 page = groupPageGeneration_;
  const quint64 restore = ++groupRestoreGeneration_;
  const quint64 intent = groupHistoryTrigger_ ? groupHistoryTrigger_->userRevision() : 0;
  QObject::disconnect(groupAnchorConnection_);
  const auto restoreViewport = [this, group, page, restore, intent, anchor, tail] {
      if (activeGroupId_ != group || renderedGroupId_ != group || groupPageGeneration_ != page ||
          groupRestoreGeneration_ != restore ||
          (groupHistoryTrigger_ && groupHistoryTrigger_->userRevision() != intent)) {
          QObject::disconnect(groupAnchorConnection_);
          return;
      }
      if (groupRestoreApplying_) return;
      groupRestoreApplying_ = true;
      auto* bar = groupMessageScroll_->verticalScrollBar();
      if (tail)
          bar->setValue(bar->maximum());
      else if (auto* row = groupRows_.value(anchor.id))
          bar->setValue(bar->value() + row->mapTo(groupMessageScroll_->viewport(), QPoint()).y() - anchor.top);
      groupRestoreApplying_ = false;
      groupAnchors_[group] = groupViewportAnchor();
  };
  // Font/layout work can publish several range changes after the first queued
  // layout pass. Keep the same source anchor through them, fenced by both page
  // and newer user intent; a scalar max-delta cannot identify that source.
  groupAnchorConnection_ =
      connect(scroll, &QAbstractSlider::rangeChanged, this, [restoreViewport](int, int) { restoreViewport(); });
  QTimer::singleShot(0, this, [this, restoreViewport] {
      groupMessageLayout_->activate();
      QCoreApplication::sendPostedEvents(groupMessageContainer_, QEvent::LayoutRequest);
      restoreViewport();
  });
}

MainWindow::GroupAnchor MainWindow::groupViewportAnchor() const {
    if (!groupMessageScroll_) return {};
    const auto viewport = groupMessageScroll_->viewport();
    for (int index = 0; index < groupMessageLayout_->count(); ++index) {
        auto* row = groupMessageLayout_->itemAt(index)->widget();
        if (!row || row->property("groupMessageId").toString().isEmpty()) continue;
        const QPoint point = row->mapTo(viewport, QPoint());
        if (point.y() + row->height() > 0) return {row->property("groupMessageId").toString(), point.y()};
    }
    return {};
}
void MainWindow::cancelEarlierGroupMessages() {
    QObject::disconnect(groupAnchorConnection_);
    ++groupRequestGeneration_;
    groupEarlierIntent_ = false;
    groupEarlierPending_ = false;
    if (groupHistoryCanceled_) groupHistoryCanceled_->store(true);
    groupHistoryCanceled_.reset();
}
void MainWindow::requestEarlierGroupMessages() {
    if (activeGroupId_.isEmpty() || groupEarlierPending_) return;
    if (!app_.hasEarlierGroupMessages(activeGroupId_) && !app_.isGroupHistoryLoading(activeGroupId_)) {
        groupEarlierIntent_ = false;
        return;
    }
    groupEarlierIntent_ = true;
    groupEarlierPending_ = true;
    groupHistoryCanceled_ = std::make_shared<std::atomic_bool>(false);
    const QString group = activeGroupId_;
    const quint64 generation = ++groupRequestGeneration_;
    const quint64 page = groupPageGeneration_;
    const QPointer<MainWindow> owner(this);
    app_.loadEarlierGroupMessages(
        group,
        [owner, group, generation, page](int, const QString& error) {
            if (!owner || owner->activeGroupId_ != group || owner->groupRequestGeneration_ != generation ||
                owner->groupPageGeneration_ != page)
                return;
            owner->groupEarlierPending_ = false;
            if (error != QStringLiteral("history_busy")) owner->groupEarlierIntent_ = false;
            if (!error.isEmpty() && error != QStringLiteral("history_busy") && error != QStringLiteral("canceled") &&
                error != QStringLiteral("identity_changed"))
                owner->showToast(QStringLiteral("群历史暂未加载，继续滚动可重试"), 15, 1600);
        },
        groupHistoryCanceled_);
}

QWidget* MainWindow::createGroupMessageRow(const RemoteIMGroupMessage& message) {
    auto *row = new QWidget(groupMessageContainer_);
    row->setObjectName(QStringLiteral("groupMessageRow"));
    row->setProperty("groupMessageId", message.id);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(0);
    if (message.fromSelf) rowLayout->addStretch(1);
    auto *bubble = new QWidget(row);
    bubble->setObjectName(QStringLiteral("groupMessageBubble"));
    bubble->setMaximumWidth(UiZoom::s(560));
    UiPalette::setStyleSheet(bubble, message.fromSelf
        ? QStringLiteral("#groupMessageBubble {background:#f0f0f0;border-radius:12px;}")
        : QStringLiteral("#groupMessageBubble {background:#f5f5f5;border-radius:12px;}"));
    auto *bubbleLayout = new QVBoxLayout(bubble);
    bubbleLayout->setContentsMargins(UiZoom::s(13), UiZoom::s(9),
                                     UiZoom::s(13), UiZoom::s(9));
    bubbleLayout->setSpacing(UiZoom::s(5));
    QString sender = message.fromSelf ? QStringLiteral("我") : message.senderId;
    if (!message.fromSelf) {
      for (const RemoteIMContact& contact : app_.chatState().contacts()) {
        if (contact.userId == message.senderId && !contact.displayName.isEmpty()) {
          sender = contact.displayName;
          break;
        }
      }
    }
    auto *senderLabel = new QLabel(sender, bubble);
    senderLabel->setObjectName(QStringLiteral("groupMessageSender"));
    UiZoom::setStyle(senderLabel, QStringLiteral("color:#737373;font-size: @metadata;"));
    auto *body = new QLabel(message.text, bubble);
    body->setObjectName(QStringLiteral("groupMessageText"));
    body->setWordWrap(true);
    body->setTextFormat(Qt::PlainText);
    body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    UiZoom::setStyle(body, QStringLiteral("color:#171717;font-size: @detail;"));
    auto *meta = new QLabel(bubble);
    meta->setObjectName(QStringLiteral("groupMessageMetadata"));
    UiZoom::setStyle(meta, QStringLiteral("color:#a3a3a3;font-size: @metadata;"));
    meta->setText(message.failed ? QStringLiteral("发送失败") :
        message.pending ? QStringLiteral("发送中…") :
        QDateTime::fromMSecsSinceEpoch(message.createdAtMillis).toString(QStringLiteral("HH:mm")));
    bubbleLayout->addWidget(senderLabel);
    row->setProperty("groupMedia",message.mediaPath);
    if (!message.mediaPath.isEmpty()) {
        const bool voice=message.mediaKind=="voice";
        auto* open=new QPushButton(voice ? tr("播放语音 %1 秒").arg(message.durationSeconds) :
            message.mediaKind=="image" ? tr("查看图片") : tr("查看附件"),bubble);
        open->setObjectName("groupOpenMedia");
        bubbleLayout->addWidget(open);
        if (voice) {
            auto* audio=new DesktopAudioPlayback(open);
            audio->setSource(message.mediaPath);
            connect(open,&QPushButton::clicked,audio,[audio] {
                if (audio->state()==DesktopAudioPlayback::State::Playing) audio->pause();
                else audio->play();
            });
            connect(audio,&DesktopAudioPlayback::stateChanged,open,[open,audio,message] {
                open->setText(audio->state()==DesktopAudioPlayback::State::Playing ? tr("暂停语音") :
                              tr("播放语音 %1 秒").arg(message.durationSeconds));
            });
        } else connect(open,&QPushButton::clicked,this,[this,message,open] {
            if (message.mediaKind=="image") openImagePreview(message.mediaPath,open);
            else openFilePreview({message.mediaPath,message.mediaName,QStringLiteral("application/octet-stream"),
                                  QFileInfo(message.mediaPath).size()});
        });
    }
    if (app_.usesMaiIM() && message.fromSelf && message.id.startsWith("mi_")) {
        body->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(body,&QWidget::customContextMenuRequested,this,[this,body,message](QPoint pos) {
            ActionPopup popup(body);
            auto* copy=popup.addAction(tr("复制"));
            auto* revoke=popup.addAction(tr("撤回"));
            QPointer<MainWindow> guard(this);
            const auto chosen=popup.exec(body->mapToGlobal(pos));
            if (!guard || activeGroupId_!=message.groupId) return;
            if (chosen==copy) QApplication::clipboard()->setText(message.text);
            if (chosen==revoke) app_.recallNative(message.id,message.groupId);
        });
    }
    bubbleLayout->addWidget(body);
    bubbleLayout->addWidget(meta, 0, Qt::AlignRight);
    rowLayout->addWidget(bubble);
    if (!message.fromSelf) rowLayout->addStretch(1);
    return row;
}

void MainWindow::refreshContacts() {
  const QString selectedPeer = app_.chatState().selectedPeerId();
  QSignalBlocker blocker(conversationList_);
  auto *scroll = conversationList_->verticalScrollBar();
  const int previousValue = scroll->value();
  const auto itemKey = [](const QListWidgetItem *item) {
    const auto prefix = item->data(StudioDeviceRole).isValid() ? QStringLiteral("studio:") :
        item->data(IsChatGroupRole).toBool() ? QStringLiteral("group:") : QStringLiteral("peer:");
    return prefix + item->data(UserIdRole).toString();
  };
  const auto *anchor = conversationList_->itemAt(QPoint(5, 1));
  const QString anchorKey = anchor ? itemKey(anchor) : QString();
  const int anchorTop = anchor ? conversationList_->visualItemRect(anchor).top() : 0;
  QHash<QString, QListWidgetItem *> remaining;
  for (int row = 0; row < conversationList_->count(); ++row) {
    auto *item = conversationList_->item(row);
    remaining.insert(itemKey(item), item);
  }
  int nextRow = 0;
  QListWidgetItem *selectedItem = nullptr;
  // Ordinary metadata/state refreshes must not reset the model's range or
  // reselect an offscreen current item: both interrupt manual sidebar scrolling.
  // Reuse stable identities; only real additions/removals/reordering change rows.
  const auto ensureItem = [&](const QString &key) {
    auto *item = remaining.take(key);
    if (!item) {
      item = new QListWidgetItem();
      conversationList_->insertItem(nextRow, item);
    } else if (conversationList_->row(item) != nextRow) {
      conversationList_->takeItem(conversationList_->row(item));
      conversationList_->insertItem(nextRow, item);
    }
    ++nextRow;
    return item;
  };
  // Merge display data only. Actions, drafts, delivery and unread state
  // stay in their owning store even when two providers share a display name.
  struct Summary {
    QString key, id, title, preview, time;
    qint64 timestamp;
    int unread;
    bool group = false;
    QString avatar, device, platform;
    int number = 0;
  };
  QList<Summary> rows;
  for (const auto& contact : app_.chatState().contacts()) {
    RemoteIMMessage latest;
    const auto* last = app_.chatState().latestMessageWith(contact.userId, &latest) ? &latest : nullptr;
    rows.append({QStringLiteral("peer:") + contact.userId, contact.userId,
        contact.displayName.isEmpty() ? contact.userId : contact.displayName,
        latestMessageText(last), latestMessageTime(last), last ? last->createdAtMillis : 0,
        app_.chatState().unreadCount(contact.userId), false, contact.avatarUrl, {}, {}, 0});
  }
  const auto clockText = [](qint64 at) {
    return at > 0 ? QDateTime::fromMSecsSinceEpoch(at).toString(QStringLiteral("HH:mm")) : QString();
  };
  for (const auto& group : app_.groups()) {
    const auto messages = app_.groupMessages(group.groupId);
    const auto latest = messages.isEmpty() ? RemoteIMGroupMessage{} : messages.last();
    rows.append({QStringLiteral("group:") + group.groupId, group.groupId, group.name,
        group.pendingActivation ? QStringLiteral("群已创建，请发一条消息激活") : latest.text,
        clockText(latest.createdAtMillis), latest.createdAtMillis, app_.groupUnreadCount(group.groupId),
        true, {}, {}, {}, 0});
  }
  for (const auto& recent : studio_->recent()) {
    rows.append({QStringLiteral("studio:") + recent.key, recent.key, recent.title, recent.preview,
        clockText(recent.time), recent.time, recent.unread, false, {}, recent.device, recent.platform, recent.number});
  }
  const auto roomKey = [](const Summary& row) {
    return (row.group ? QStringLiteral("group:") : QStringLiteral("direct:")) + row.id;
  };
  std::stable_sort(rows.begin(), rows.end(), [&](const Summary& a, const Summary& b) {
    const bool left = a.device.isEmpty() && app_.pinned(roomKey(a));
    const bool right = b.device.isEmpty() && app_.pinned(roomKey(b));
    if (left != right) return left;
    if (a.timestamp != b.timestamp) return a.timestamp > b.timestamp;
    return a.key.localeAwareCompare(b.key) < 0;
  });
  for (const auto& row : rows) {
    auto* item = ensureItem(row.key);
    item->setSizeHint(QSize(0, UiZoom::s(76)));
    item->setData(UserIdRole, row.id);
    item->setData(DisplayNameRole, row.title);
    item->setData(IsChatGroupRole, row.group);
    const bool quiet = row.device.isEmpty() && app_.muted(roomKey(row));
    item->setData(PreviewRole, quiet ? tr("[免打扰] ") + row.preview : row.preview);
    item->setData(TimeRole, row.time);
    item->setData(UnreadRole, row.unread);
    item->setData(AvatarUrlRole, row.avatar);
    if (!row.device.isEmpty()) {
      item->setData(StudioDeviceRole, row.device);
      item->setData(StudioPlatformRole, row.platform);
      item->setData(StudioNumberRole, row.number);
      item->setData(Qt::AccessibleTextRole, row.title + " " + row.preview);
      if (studioMode_ && studioFromRecent_ && row.id == studio_->selected()) selectedItem = item;
    } else if (!studioMode_ && (row.group ? row.id == activeGroupId_ :
                                activeGroupId_.isEmpty() && row.id == selectedPeer)) {
      selectedItem = item;
    }
  }
  for (auto *item : remaining) delete item;
  if (conversationList_->currentItem() != selectedItem)
    conversationList_->setCurrentItem(selectedItem);
  applyConversationFilter();
  // Finish this refresh synchronously. A deferred restore could overwrite a
  // later wheel/drag action. Keep top-of-list browsing at the top; otherwise
  // retain the same visible conversation when newer rows move ahead of it.
  conversationList_->doItemsLayout();
  int restoredValue = previousValue;
  if (previousValue > 0 && !anchorKey.isEmpty()) {
    for (int row = 0; row < conversationList_->count(); ++row) {
      auto *item = conversationList_->item(row);
      if (item->isHidden() || itemKey(item) != anchorKey) continue;
      restoredValue = scroll->value() + conversationList_->visualItemRect(item).top() - anchorTop;
      break;
    }
  }
  scroll->setValue(restoredValue);
}

void MainWindow::applyConversationFilter() {
  if (!navSearchInput_)
    return;
  const QString needle = navSearchInput_->text().trimmed();
  for (int row = 0; row < conversationList_->count(); ++row) {
    QListWidgetItem *item = conversationList_->item(row);
    const QString name = item->data(DisplayNameRole).toString();
    const QString preview = item->data(PreviewRole).toString();
    // 会话里有命中的消息也要留下。否则搜一个只出现在聊天记录深处的词，
    // 左边整列会空掉——而右边的结果面板明明列着这些会话，自相矛盾。
    // 「会话里有没有命中」由上一趟搜索算好放在 peersWithSearchHits_ 里，
    // 这里直接查，不再把所有会话重新扫一遍——否则一次输入要扫两遍。
    // 名字和摘要与消息正文走同一套模糊规则。原先是严格 contains：
    // 备注名记岔一个字就整列空掉，而右边结果面板还列着这个会话，自相矛盾。
    const bool matched =
        needle.isEmpty() || MessageSearch::matches(name, needle) ||
        MessageSearch::matches(preview, needle) ||
        peersWithSearchHits_.contains(item->data(UserIdRole).toString());
    item->setHidden(!matched);
  }
}

void MainWindow::applyContactFilter() {
  if (!contactsSearchInput_ || !contactsList_)
    return;
  const QString needle = contactsSearchInput_->text().trimmed();
  const bool searching = !needle.isEmpty();

  // 表头是在联系人之前出现的，可见人数要等这一节走完才知道。
  // 因此先记住表头位置，最后回填。
  int pendingHeaderRow = -1;
  int visibleInSection = 0;

  auto closePendingSection = [&] {
    if (pendingHeaderRow < 0)
      return;
    // 搜索时把整节都没命中的分组表头一并藏掉，否则结果里全是空标题。
    // 不搜索时表头一律显示——空分组必须看得见。
    contactsList_->item(pendingHeaderRow)
        ->setHidden(searching && visibleInSection == 0);
    pendingHeaderRow = -1;
    visibleInSection = 0;
  };

  for (int row = 0; row < contactsList_->count(); ++row) {
    QListWidgetItem *item = contactsList_->item(row);
    if (item->data(IsGroupHeaderRole).toBool()) {
      closePendingSection();
      pendingHeaderRow = row;
      visibleInSection = 0;
      continue;
    }

    const QString group = item->data(GroupNameRole).toString();
    // 没有分组的联系人不属于任何一节，它们的命中不能算到上一个分组的表头上——
    // 否则一个自己没有命中的分组，会因为后面跟着的散人而留在结果里。
    if (group.isEmpty())
      closePendingSection();

    // 备注名和 userId 都参与匹配，且和消息搜索共用一套模糊规则：
    // 名字记岔一个字、只记得 ID 中间一段，都还能搜出来。
    const bool matched =
        !searching ||
        MessageSearch::matches(item->data(DisplayNameRole).toString(),
                               needle) ||
        MessageSearch::matches(item->data(UserIdRole).toString(), needle);
    // 搜索时无视折叠状态：命中的人藏在收起的分组里不显示，看上去就是"搜不到"。
    const bool collapsed =
        !searching && collapsedContactGroups_.contains(group);
    item->setHidden(!matched || collapsed);
    if (matched)
      ++visibleInSection;
  }
  closePendingSection();
}

// Ctrl+F 聚焦「当前这一页的」搜索框。两个框各搜各的，按页分流之后
// 就不存在「按了 Ctrl+F 却聚焦到看不见的那个框」这种情况。
void MainWindow::focusPageSearch() {
  if (contentStack_ && contentStack_->currentWidget() == contactsPage_) {
    if (!contactsSearchInput_)
      return;
    contactsSearchInput_->setFocus();
    contactsSearchInput_->selectAll();
    return;
  }
  focusGlobalSearch();
}

void MainWindow::focusGlobalSearch() {
  if (!navSearchInput_)
    return;
  navSearchInput_->setFocus();
  navSearchInput_->selectAll();
  refreshGlobalSearchResults();
}

void MainWindow::closeGlobalSearchResults() {
  if (globalSearchResults_)
    globalSearchResults_->hide();
}

void MainWindow::layoutGlobalSearchResults() {
  if (!globalSearchResults_ || !navSearchInput_ ||
      !globalSearchResults_->isVisible())
    return;
  // 面板挂在窗口上而不是搜索框里：它要盖住下方内容，塞进布局会把主体挤下去。
  const QPoint topLeft = navSearchInput_->mapTo(
      this, QPoint(0, navSearchInput_->height() + UiZoom::s(6)));
  const int rows = qMin(globalSearchResults_->count(), 8);
  const int height = qMax(UiZoom::s(56), rows * UiZoom::s(52) + UiZoom::s(8));
  globalSearchResults_->setGeometry(topLeft.x(), topLeft.y(),
                                    navSearchInput_->width(), height);
  globalSearchResults_->raise();
}

void MainWindow::refreshGlobalSearchResults() {
  if (!navSearchInput_ || !globalSearchResults_)
    return;
  const QString needle = navSearchInput_->text().trimmed();
  globalSearchResults_->clear();
  peersWithSearchHits_.clear();
  if (needle.isEmpty()) {
    closeGlobalSearchResults();
    return;
  }

  struct Hit {
    QString peerId;
    QString peerName;
    QString messageId;
    QString preview;
    qint64 createdAt = 0;
    int score = 0;
  };

  const ChatState &state = app_.chatState();
  QVector<Hit> hits;
  for (const RemoteIMContact &contact : state.contacts()) {
    const QString peerName =
        contact.displayName.isEmpty() ? contact.userId : contact.displayName;
    // 逐条流式判断，不调 messagesWith——那会把整个会话深拷贝一份出来，
    // 放在搜索里等于每次输入都复制上千条消息。
    state.forEachMessageWith(
        contact.userId, [&](const RemoteIMMessage &message) {
          const int score = MessageSearch::score(message.text, needle);
          if (score == MessageSearch::NoMatch)
            return;
          // 同一趟顺便记下「这个会话有命中」，会话列表过滤直接复用，不再扫第二遍。
          peersWithSearchHits_.insert(contact.userId);
          hits.append({contact.userId, peerName, message.id,
                       message.text.simplified(), message.createdAtMillis,
                       score});
        });
  }

  // 先按贴切度，再按时间新→旧。模糊命中排在原样命中后面，
  // 这样「记岔一点也能搜到」不会把真正想找的那条挤下去。
  std::sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) {
    if (a.score != b.score)
      return a.score > b.score;
    return a.createdAt > b.createdAt;
  });

  const bool truncated = hits.size() > MaxGlobalSearchResults;
  const int shown = truncated ? MaxGlobalSearchResults : hits.size();
  for (int i = 0; i < shown; ++i) {
    const Hit &hit = hits.at(i);
    auto *item = new QListWidgetItem(
        QStringLiteral("%1 · %2\n%3")
            .arg(hit.peerName,
                 QDateTime::fromMSecsSinceEpoch(hit.createdAt)
                     .toString(QStringLiteral("MM-dd HH:mm")),
                 hit.preview));
    item->setData(SearchPeerRole, hit.peerId);
    item->setData(SearchMessageRole, hit.messageId);
    item->setSizeHint(QSize(0, UiZoom::s(52)));
    globalSearchResults_->addItem(item);
  }

  if (hits.isEmpty()) {
    // 说清范围：没点过「加载更早」的历史不在内存里，也就搜不到。
    auto *empty = new QListWidgetItem(
        QStringLiteral("无结果\n只搜索各会话中已加载的消息"));
    empty->setFlags(Qt::NoItemFlags);
    empty->setSizeHint(QSize(0, UiZoom::s(52)));
    globalSearchResults_->addItem(empty);
  } else if (truncated) {
    auto *more = new QListWidgetItem(
        QStringLiteral("结果过多，仅显示最贴切的 %1 条\n再输入几个字缩小范围")
            .arg(MaxGlobalSearchResults));
    more->setFlags(Qt::NoItemFlags);
    more->setSizeHint(QSize(0, UiZoom::s(52)));
    globalSearchResults_->addItem(more);
  }

  globalSearchResults_->show();
  layoutGlobalSearchResults();
}

void MainWindow::openGlobalSearchResult(QListWidgetItem *item) {
  if (!item)
    return;
  const QString peerId = item->data(SearchPeerRole).toString();
  const QString messageId = item->data(SearchMessageRole).toString();
  if (peerId.isEmpty() || messageId.isEmpty())
    return;

  clearMessageSearchHighlight();
  if (peerId != app_.chatState().selectedPeerId()) {
    app_.selectPeer(peerId);
  }
  showMessagesPage();
  closeGlobalSearchResults();
  // 切会话会整屏重建气泡，气泡高度还要等一次布局才定下来，
  // 所以定位放到事件循环下一轮，否则滚到的位置是旧布局算出来的。
  QTimer::singleShot(0, this, [this, peerId, messageId] {
    if (app_.chatState().selectedPeerId() == peerId)
      highlightMessage(messageId);
  });
}

QString MainWindow::bestSearchHitId(const QString &peerId,
                                    const QString &needle) const {
  QString bestId;
  int bestScore = MessageSearch::NoMatch;
  qint64 bestAt = 0;
  // 逐条流式判断，不调 messagesWith——那会把整个会话深拷贝一份，
  // 而这个函数挂在「点会话」这个交互上，长会话会卡一下。
  app_.chatState().forEachMessageWith(
      peerId, [&](const RemoteIMMessage &message) {
        const int s = MessageSearch::score(message.text, needle);
        if (s == MessageSearch::NoMatch)
          return;
        if (s > bestScore ||
            (s == bestScore && message.createdAtMillis > bestAt)) {
          bestScore = s;
          bestAt = message.createdAtMillis;
          bestId = message.id;
        }
      });
  return bestId;
}

void MainWindow::highlightMessage(const QString &messageId) {
  clearMessageSearchHighlight();
  // 命中可能在渲染窗口之外（更早的消息）：先把窗口扩到覆盖它，再谈定位。
  ensureMessageRendered(messageId);
  expandImToolGroupForMessage(messageId);
  QWidget *row = messageRowById_.value(messageId);
  if (!row)
    return;
  messageSearchHighlightedId_ = messageId;
  row->setProperty("searchHit", true);
  row->style()->unpolish(row);
  row->style()->polish(row);
  if (messageScroll_)
    messageScroll_->ensureWidgetVisible(row, 0, UiZoom::s(60));
  // Opening a folded run changes its height in the next layout pass. Recheck
  // only this owner/peer's original target after the rows have become visible.
  const QString owner = app_.chatState().ownerUserId();
  const QString peer = app_.chatState().selectedPeerId();
  QTimer::singleShot(0, this, [this, owner, peer, messageId] {
    if (app_.chatState().ownerUserId() != owner ||
        app_.chatState().selectedPeerId() != peer ||
        messageSearchHighlightedId_ != messageId)
      return;
    if (QWidget *target = messageRowById_.value(messageId))
      messageScroll_->ensureWidgetVisible(target, 0, UiZoom::s(60));
  });
}

void MainWindow::clearMessageSearchHighlight() {
  if (messageSearchHighlightedId_.isEmpty())
    return;
  if (QWidget *row = messageRowById_.value(messageSearchHighlightedId_)) {
    row->setProperty("searchHit", false);
    row->style()->unpolish(row);
    row->style()->polish(row);
  }
  messageSearchHighlightedId_.clear();
}

void MainWindow::refreshContactDirectory() {
  contactsList_->blockSignals(true);
  contactsList_->clear();
  const QList<RemoteIMContact> contacts = acceptedContacts();
  const QStringList groups = app_.chatState().contactGroups();

  // The roster grants a device its own friend row, not an extra generic
  // MaiStudio entry. A mirrored Tencent contact must not appear a second time.
  QSet<QString> managed;
  const auto nickname = maiChatNicknameProvider_ ? maiChatNicknameProvider_() : QString();
  for (const auto& friendRow : studio_->friends(nickname)) {
    auto* item = makeContactItem(RemoteIMContact{friendRow.im, friendRow.name});
    item->setData(StudioDeviceRole, friendRow.device);
    item->setData(StudioPlatformRole, friendRow.platform);
    item->setData(StudioNumberRole, friendRow.avatarNumber);
    item->setData(UnreadRole, friendRow.unread);
    item->setData(Qt::AccessibleTextRole, friendRow.name);
    contactsList_->addItem(item);
    managed.insert(friendRow.im);
  }
  // 先按分组归拢。联系人本身已按 userId 排好，桶内顺序自然继承。
  QHash<QString, QList<RemoteIMContact>> byGroup;
  for (const RemoteIMContact &contact : contacts) {
    if (!managed.contains(contact.userId)) byGroup[contact.groupName].append(contact);
  }
  for (const QString &group : groups) {
    appendContactGroupSection(group, byGroup.value(group));
  }
  // 没有分组的联系人不套标题，直接列在分组的同一层、排在分组之后。
  // 给它们加一个「未分组」标题只是在给"没有分组"这件事起名字，界面上凭空多一层，
  // 而那一层不对应任何用户能操作的东西。
  //
  // 一个分组都没建过时，上面的循环什么都不产生，这里就退化成原来的平铺列表——
  // 不需要为"没有分组"单独写一条分支。
  for (const RemoteIMContact &contact : byGroup.value(QString())) {
    contactsList_->addItem(makeContactItem(contact));
  }

  contactsList_->blockSignals(false);
  // 列表被重建过，隐藏状态跟着没了；搜索词还在框里，这里补回过滤，
  // 否则来一条消息触发刷新，搜索结果就会突然变回全部联系人。
  applyContactFilter();
  refreshContactProfile();
}

void MainWindow::refreshContactProfile() {
  if (!contactProfileStack_) return;
  const auto contacts = acceptedContacts();
  const auto match = std::find_if(contacts.cbegin(), contacts.cend(),
      [this](const RemoteIMContact &contact) {
        return contact.userId == selectedContactProfileUserId_;
      });
  if (selectedContactProfileUserId_.isEmpty() || match == contacts.cend()) {
    selectedContactProfileUserId_.clear();
    contactProfileStack_->setCurrentIndex(0);
    return;
  }
  const QString name = match->displayName.isEmpty() ? match->userId : match->displayName;
  contactProfileName_->setText(name);
  static_cast<AccountAvatarLabel *>(contactProfileAvatar_)->setProfile(*match);
  const QString accountId = app_.maiChatAccountForImId(match->userId);
  contactProfileId_->setText(accountId.isEmpty() ? QStringLiteral("正在读取账号") : accountId);
  contactProfileId_->setEnabled(!accountId.isEmpty());
  if (auto *copy = contactProfileStack_->findChild<QPushButton *>(
          QStringLiteral("contactProfileCopyButton")))
    copy->setEnabled(!accountId.isEmpty());
  contactProfileStack_->setCurrentIndex(1);
}

QList<RemoteIMContact> MainWindow::acceptedContacts() const {
  QList<RemoteIMContact> contacts;
  for (const RemoteIMContact &contact : app_.chatState().contacts()) {
    if (app_.isAcceptedFriend(contact.userId)) contacts.append(contact);
  }
  return contacts;
}

QListWidgetItem *MainWindow::makeContactItem(const RemoteIMContact &contact) {
  auto *item = new QListWidgetItem();
  item->setSizeHint(QSize(0, UiZoom::s(54)));
  item->setData(UserIdRole, contact.userId);
  item->setData(DisplayNameRole, contact.displayName.isEmpty()
                                     ? contact.userId
                                     : contact.displayName);
  item->setData(AvatarUrlRole, contact.avatarUrl);
  item->setData(GroupNameRole, contact.groupName);
  item->setData(IsGroupHeaderRole, false);
  return item;
}

void MainWindow::appendContactGroupSection(
    const QString &groupName, const QList<RemoteIMContact> &members) {
  const bool collapsed = collapsedContactGroups_.contains(groupName);
  auto *header = new QListWidgetItem();
  header->setSizeHint(QSize(0, UiZoom::s(kContactGroupHeaderHeight)));
  header->setData(IsGroupHeaderRole, true);
  header->setData(GroupNameRole, groupName);
  header->setData(DisplayNameRole, groupName);
  header->setData(GroupCollapsedRole, collapsed);
  header->setData(GroupCountRole, members.size());
  // 表头不可选中：选中态在这个列表里代表「当前联系人」，让表头也能被选中
  // 会把方向键操作变成在人和标题之间跳。
  header->setFlags(Qt::ItemIsEnabled);
  contactsList_->addItem(header);

  for (const RemoteIMContact &contact : members) {
    contactsList_->addItem(makeContactItem(contact));
  }
}

void MainWindow::toggleContactGroupCollapsed(const QString &groupName) {
  if (collapsedContactGroups_.contains(groupName)) {
    collapsedContactGroups_.remove(groupName);
  } else {
    collapsedContactGroups_.insert(groupName);
  }
  refreshContactDirectory();
}

void MainWindow::refreshSettings() {
  if (settingsDoNotDisturb_) {
    const QSignalBlocker blocker(settingsDoNotDisturb_);
    settingsDoNotDisturb_->setChecked(MessageNotification::doNotDisturbEnabled());
  }
  const QString accountId = maiChatAccountIdProvider_ ?
      maiChatAccountIdProvider_() : app_.chatState().ownerUserId();
  const QString nickname = maiChatNicknameProvider_ ? maiChatNicknameProvider_().trimmed() :
      QString();
  const QString profileName = nickname.isEmpty() ? app_.selfProfile().displayName : nickname;
  settingsProfileName_->setText(profileName.isEmpty() ? accountId : profileName);
  settingsProfileId_->setText(QStringLiteral("MaiChat 账号  ") + accountId);
  static_cast<AccountAvatarLabel *>(settingsProfileAvatar_)->setProfile(app_.selfProfile());
}

void MainWindow::setAccountModelKeys(QHash<QString, QString> keys,
                                  const QString& error) {
  // The legacy callback cannot distinguish revocation from a network outage.
  // Production uses the typed result below; an unspecified failure preserves
  // known usable account keys rather than inventing a revocation.
  setAccountModelKeysResult({error.isEmpty() ? DesktopAuthClient::AccountModelKeysStatus::Success
                                           : DesktopAuthClient::AccountModelKeysStatus::Transient,
                            std::move(keys), error, {}});
}

void MainWindow::setAccountModelKeysResult(const DesktopAuthClient::AccountModelKeysResult& result) {
  using Status = DesktopAuthClient::AccountModelKeysStatus;
  if (result.status == Status::Success) modelApiKeys_ = result.keys;
  else if (result.status == Status::Denied || result.status == Status::SessionInvalid) modelApiKeys_.clear();
  {
    QMutexLocker lock(&modelKeyState_->mutex);
    modelKeyState_->keys = modelApiKeys_;
  }
  refreshSettings();
}

DesktopAuthClient::AccountModelKeyProvider MainWindow::accountModelKeyProvider() const {
  // This provider may be captured by the acquirer stored INSIDE keyState.
  // A weak reference avoids retaining that cache and its keys in a self-cycle.
  const std::weak_ptr<ModelKeyState> weak = modelKeyState_;
  return [weak](const QString& provider) {
    const auto state = weak.lock();
    if (!state) return QString();
    QMutexLocker lock(&state->mutex);
    return state->keys.value(provider);
  };
}

void MainWindow::setAccountModelCredentialAcquirer(DesktopAuthClient::AccountModelCredentialAcquirer acquirer,
    DesktopAuthClient::AccountModelCredentialAcquirer refresh) {
  {
    QMutexLocker lock(&modelKeyState_->mutex);
    modelKeyState_->credentialBinding = std::make_shared<const int>(0);
    modelKeyState_->acquire = std::move(acquirer);
    modelKeyState_->refresh = std::move(refresh);
  }
}

std::shared_ptr<MaiCodexCredentialBridge> MainWindow::createCodexCredentialBridge(const QString& provider,
                                                                                  quint64 generation) const {
    if (provider.isEmpty() || generation == 0) return {};
    DesktopAuthClient::AccountModelCredentialAcquirer cached, force;
    std::shared_ptr<const int> binding;
    {
        QMutexLocker lock(&modelKeyState_->mutex);
        binding = modelKeyState_->credentialBinding;
        cached = modelKeyState_->acquire;
        force = modelKeyState_->refresh;
    }
    if (!cached || !binding) return {};
    // Capture the installed login lifetime, not its mutable slot. Replacing the
    // host acquirer must never retag an old engine into a new account/login.
    // Key reads still use the same weak host cache, with original lifetime checks
    // before and after each read inside MaiCodexCredentialBridge.
    const std::weak_ptr<ModelKeyState> weak = modelKeyState_;
    return std::make_shared<MaiCodexCredentialBridge>(
        generation,
        [weak, provider, binding] {
            const auto state = weak.lock();
            if (!state) return std::string();
            QMutexLocker lock(&state->mutex);
            if (state->credentialBinding != binding) return std::string();
            return state->keys.value(provider).toUtf8().toStdString();
        },
        [weak, binding, provider, cached = std::move(cached), force = std::move(force)](
            bool refresh, const std::atomic<bool>& cancel) {
            const auto state = weak.lock();
            if (!state) return false;
            {
                QMutexLocker lock(&state->mutex);
                if (state->credentialBinding != binding) return false;
            }
            const auto& acquire = refresh ? force : cached;
            return acquire && acquire(provider, cancel);
        });
}

void MainWindow::setMediaServiceAccessProvider(
    std::function<QPair<QString, QString>()> provider) {
  mediaServiceAccessProvider_ = std::move(provider);
  rebuildAgentPage();
}

void MainWindow::setVideoCircleAccessProvider(
    std::function<DesktopVideoCircleAccess()> provider) {
  videoCircleAccessProvider_ = std::move(provider);
  probeVideoCircleAvailability();
  probeCloudDriveAvailability();
  // The Agent registrar captures the access provider. Login wiring installs it
  // after the initial Agent page, so refresh that registrar once here.
  rebuildAgentPage();
}

void MainWindow::probeCloudDriveAvailability() {
  const unsigned generation = ++cloudDriveProbeGeneration_;
  cloudDriveAvailable_ = false;
  if (!videoCircleAccessProvider_ || !maiChatAccountIdProvider_) return;
  const DesktopVideoCircleAccess access = videoCircleAccessProvider_();
  const QString account = maiChatAccountIdProvider_();
  if (!access.isValid() || account.isEmpty() || access.accountId != account) return;
  auto* watcher = new QFutureWatcher<int>(this);
  connect(watcher, &QFutureWatcher<int>::finished, this,
          [this, watcher, generation, account] {
    const int available = watcher->result();
    watcher->deleteLater();
    if (generation != cloudDriveProbeGeneration_ || accountDisconnectPending_ ||
        !maiChatAccountIdProvider_ || maiChatAccountIdProvider_() != account ||
        !videoCircleAccessProvider_ || videoCircleAccessProvider_().accountId != account)
      return;
    cloudDriveAvailable_ = available == 1;
    if (cloudNavButton_) cloudNavButton_->setToolTip(
        available == 1 ? QStringLiteral("云盘") :
        QStringLiteral("云盘暂不可用，点击重试"));
  });
  watcher->setFuture(QtConcurrent::run([access] {
    return CloudDriveDialog::availability(access);
  }));
}

void MainWindow::probeVideoCircleAvailability() {
  const unsigned generation = ++videoCircleProbeGeneration_;
  videoCircleAvailable_ = false;
  if (!videoCircleAccessProvider_ || !maiChatAccountIdProvider_) return;
  const DesktopVideoCircleAccess access = videoCircleAccessProvider_();
  const QString account = maiChatAccountIdProvider_();
  if (!access.isValid() || account.isEmpty() || access.accountId != account) return;
  auto* watcher = new QFutureWatcher<bool>(this);
  connect(watcher, &QFutureWatcher<bool>::finished, this,
          [this, watcher, generation, account] {
    const bool available = watcher->result();
    watcher->deleteLater();
    if (generation != videoCircleProbeGeneration_ || accountDisconnectPending_ ||
        !maiChatAccountIdProvider_ || maiChatAccountIdProvider_() != account ||
        !videoCircleAccessProvider_ || !videoCircleAccessProvider_().isValid() ||
        videoCircleAccessProvider_().accountId != account) return;
    videoCircleAvailable_ = available;
  });
  watcher->setFuture(QtConcurrent::run([access] { return VideoCircleDialog::isAvailable(access); }));
}

void MainWindow::openVideoCircle(const QString& completedCardJson, const QString& sourcePath) {
  if (!videoCircleAvailable_ || !videoCircleAccessProvider_ || !maiChatAccountIdProvider_) return;
  if (!videoCircleDialog_) {
    videoCircleDialog_ = new VideoCircleDialog(videoCircleAccessProvider_, maiChatAccountIdProvider_,
        [this](const QString& path) {
          if (!openVideoWindow(path)) {
            QFile::remove(path);
            showToast(QStringLiteral("视频无法播放"), 13, 3000);
            return;
          }
          // The shared downloader owns the temporary file until the independent
          // ffplay dialog is fully destroyed; deleting it earlier can break
          // playback, especially on Windows.
#if defined(MAICHAT_HAS_FFPLAY)
          if (auto player = MaiFfplayVideoDialog::activeDialog())
            connect(player.data(), &QObject::destroyed, this,
                    [path] { QFile::remove(path); });
#endif
        }, this);
  }
  if (completedCardJson.isEmpty()) videoCircleDialog_->openBrowse();
  else videoCircleDialog_->openPublish(completedCardJson, sourcePath);
}

void MainWindow::openCloudDrive(const QString& suggestedVideo) {
  if (accountDisconnectPending_ || !cloudDriveDialog_) return;
  contentStack_->setCurrentWidget(cloudDrivePage_);
  syncNavigationSelection();
  cloudDriveDialog_->openDrive(suggestedVideo);
}

void MainWindow::setFriendQrProvider(std::function<void(FriendQrCompletion)> provider) {
  friendQrProvider_ = std::move(provider);
}

void MainWindow::setMaiChatAccountIdProvider(std::function<QString()> provider) {
  if (passwordChangeRequests_) passwordChangeRequests_->cancelForAccountChange();
  maiChatAccountIdProvider_ = std::move(provider);
  refreshSettings();
}

void MainWindow::setMaiChatNicknameProvider(std::function<QString()> provider) {
  maiChatNicknameProvider_ = std::move(provider);
  refreshSettings();
  updateStudio();
}

void MainWindow::setMaiChatNicknameUpdater(
    std::function<void(const QString&, RemoteIMCompletion)> updater) {
  maiChatNicknameUpdater_ = std::move(updater);
  if (settingsNicknameButton_) settingsNicknameButton_->setEnabled(bool(maiChatNicknameUpdater_));
}

void MainWindow::setMaiChatPasswordSetter(
    std::function<void(const QString&, std::function<void(const QString&)>)> setter,
    std::function<QString()> sessionIdentity) {
  const bool available = bool(setter) && bool(sessionIdentity);
  passwordChangeRequests_->setHandlers(
      [this] { return maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : QString(); },
      std::move(sessionIdentity), std::move(setter));
  if (settingsPasswordButton_) settingsPasswordButton_->setEnabled(available);
}

void MainWindow::prepareDesktopSessionSync() {
  if (!sessionSync_ || accountDisconnectPending_) return;
  // A remote visit may start the owner, never change the local selection.
  const bool starting = !codexBackend_;
  ensureCodexBackend(false);
  if (starting && contentStack_->currentWidget() != agentPage_) codexRestorePending_ = false;
  if (codexBackend_) sessionSync_->setCodexBackend(codexBackend_);
}

void MainWindow::setSessionSyncCoordinator(DesktopSessionSyncCoordinator* coordinator) {
  if (sessionSync_ != coordinator) lastNotifiedSession_ = {};
  sessionSync_ = coordinator;
  if (connectorPage_) connectorPage_->setSessionSync(coordinator);
  if (!sessionSync_) return;
  const auto owner = app_.chatState().ownerUserId();
  // Bind the authenticated cloud account before any room can be shared.
  // The IM identity still addresses friends and the existing local store.
  const auto account = maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : QString();
  sessionSync_->setConversationOwner({account, owner}, [window = QPointer<MainWindow>(this), account] {
    return window && !window->accountDisconnectPending_ && !account.isEmpty() &&
        window->maiChatAccountIdProvider_ && window->maiChatAccountIdProvider_() == account;
  });
  const QString accountRoot = accountAgentDirectory(owner);
  sessionSync_->setDefaultWorkspaceDirectory(
      accountRoot.isEmpty() ? QString() :
          QDir(accountRoot).filePath(QStringLiteral("Workspace")));
  QPointer<MainWindow> guard(this);
  sessionSync_->setAttachmentAccessProvider([guard] {
    return guard && guard->videoCircleAccessProvider_ ?
        guard->videoCircleAccessProvider_() : DesktopVideoCircleAccess{};
  });
  sessionSync_->setCatalogHandler([guard](const QJsonArray& sessions) {
    if (!guard) return;
    // Desktop has a dedicated connector tab. Keep the sync catalog intact
    // for lazy tab creation, but never count connector rows as Agent sessions.
    if (guard->connectorPage_) guard->connectorPage_->setRemoteSessions(sessions);
    QJsonArray agents;
    for (const auto& row : sessions)
      if (!row.toObject()["id"].toString().startsWith("hcx_")) agents.append(row);
    guard->remoteAgentSessions_ = agents;
    if (guard->agentSessions_) guard->agentSessions_->setRemoteSessions(agents);
    if (!guard->agentRemotePanel_ || !guard->agentPanelStack_ ||
        guard->agentPanelStack_->currentWidget() != guard->agentRemotePanel_) return;
    QJsonObject current = guard->agentRemotePanel_->session();
    for (const QJsonValue& value : agents) {
      const QJsonObject session = value.toObject();
      if (session.value(QStringLiteral("device_slot")) == current.value(QStringLiteral("device_slot")) &&
          session.value(QStringLiteral("login_session_id")) == current.value(QStringLiteral("login_session_id")) &&
          session.value(QStringLiteral("id")) == current.value(QStringLiteral("id"))) {
        guard->agentRemotePanel_->updateSession(session);
        return;
      }
    }
    current.insert(QStringLiteral("online"), false);
    guard->agentRemotePanel_->updateSession(current);
  });
  sessionSync_->setDeviceHandler([guard](const QJsonArray& devices) {
    if (!guard) return;
    guard->remoteAgentDevices_ = devices;
    if (guard->agentSessions_) guard->agentSessions_->setRemoteDevices(devices);
    if (guard->connectorPage_) guard->connectorPage_->setRemoteDevices(devices);
  });
  sessionSync_->setPayloadHandler([guard](const QJsonObject& session, const QString& kind,
                                          const QJsonObject& payload) {
    if (guard && kind == "unread") {
      if (!guard->trayIcon_ || guard->appIsForegroundVisible() || MessageNotification::doNotDisturbEnabled()) return;
      guard->lastNotifiedPeerId_.clear();
      guard->lastNotifiedSession_ = session;
      guard->trayIcon_->showMessage(DesktopBrand::displayName() + tr(" 远端会话"), tr("收到新回复，当前会话有 %1 条未读消息")
          .arg(session["unread_count"].toInt()), QSystemTrayIcon::Information, 5000);
      return;
    }
    if (guard && guard->agentRemotePanel_) guard->agentRemotePanel_->receivePayload(session, kind, payload);
    if (guard && guard->connectorPage_ && session["id"].toString().startsWith("hcx_")) {
      guard->connectorPage_->receiveCommandResult(session, payload);
      if (auto* panel = guard->connectorPage_->remotePanel()) panel->receivePayload(session, kind, payload);
    }
  });
  wireRemoteAgentPanel();
}

void MainWindow::openRemoteConversation(const QJsonObject& session) {
  if (!sessionSync_) {
    showToast(QStringLiteral("设备同步服务尚未连接"), 13, 2500);
    return;
  }
  codexRestorePending_ = false;
  codexFirstInput_.clear();
  codexRequestedModel_.clear();
  codexCreatePending_ = false;
  codexOpenPending_ = false;
  if (codexPanel_) codexPanel_->detachSource();
  agentPanelStack_->setCurrentWidget(agentRemotePanel_);
  agentRemotePanel_->openSession(session);
}

void MainWindow::wireRemoteAgentPanel(RemoteAgentPanel* target) {
  if (!target) {
    if (connectorPage_ && connectorPage_->remotePanel()) wireRemoteAgentPanel(connectorPage_->remotePanel());
    target = agentRemotePanel_;
  }
  if (!target || !sessionSync_) return;
  // Bind read-only tool pages to this account/controller lifetime as well as
  // the remote slot/login/session, so replaced callbacks cannot fill new pages.
  target->setToolDetailScope(app_.chatState().ownerUserId(), agentControllerGeneration_);
  QPointer<RemoteAgentPanel> panel(target);
  target->setWatchHandler([sync = QPointer<DesktopSessionSyncCoordinator>(sessionSync_)](
                              const QJsonObject& session, bool visible) {
    if (sync) sync->setWatchVisible(session, visible);
  });
  target->setHistoryHandler([this, panel](const QJsonObject& session, const QString& before, int limit,
                                                      RemoteAgentPanel::Completion completion) {
    sessionSync_->requestRemoteHistory(session, before, limit,
                                       [panel, completion = std::move(completion)](const QJsonObject&,
                                                                                    const QString& error) {
      if (panel) completion(error);
    });
  });
  target->setCommandHandler([this, panel](const QJsonObject& session, const QJsonObject& payload,
                                                      RemoteAgentPanel::Completion completion) {
    QJsonObject wire = payload;
    const QJsonArray localFiles = wire.take(QStringLiteral("local_files")).toArray();
    if (localFiles.isEmpty()) {
      sessionSync_->sendRemoteCommand(session, wire,
                                      [panel, completion = std::move(completion)](const QJsonObject&,
                                                                                   const QString& error) {
        if (panel) completion(error);
      });
      return;
    }
    const DesktopVideoCircleAccess access = videoCircleAccessProvider_ ?
        videoCircleAccessProvider_() : DesktopVideoCircleAccess{};
    const DesktopSessionRoom room{session.value(QStringLiteral("device_slot")).toString(),
        session.value(QStringLiteral("login_session_id")).toString(),
        session.value(QStringLiteral("id")).toString()};
    auto* watcher = new QFutureWatcher<QPair<QJsonObject, QString>>(this);
    QPointer<DesktopSessionSyncCoordinator> sync(sessionSync_);
    connect(watcher, &QFutureWatcher<QPair<QJsonObject, QString>>::finished, this,
            [this, panel, sync, watcher, session, access, completion = std::move(completion)]() mutable {
      const auto response = watcher->result();
      watcher->deleteLater();
      if (!panel) return;
      if (!response.second.isEmpty() || !sync || !videoCircleAccessProvider_ ||
          videoCircleAccessProvider_().accountId != access.accountId) {
        completion(response.second.isEmpty() ? QStringLiteral("账号已切换") : response.second);
        return;
      }
      panel->rememberPreparedPrompt(response.first.value(QStringLiteral("requestId")).toString(), response.first);
      sync->sendRemoteCommand(session, response.first,
                              [panel, completion = std::move(completion)](const QJsonObject&,
                                                                           const QString& error) {
        if (panel) completion(error);
      });
    });
    watcher->setFuture(QtConcurrent::run([access, room, localFiles, wire]() mutable {
      QJsonArray references;
      for (const QJsonValue& value : localFiles) {
        const auto uploaded = DesktopSessionAttachments::upload(access, room, value.toString());
        if (!uploaded.ok()) return QPair<QJsonObject, QString>{QJsonObject{}, uploaded.error};
        references.append(QJsonObject{{QStringLiteral("attachment_id"),
            uploaded.metadata.value(QStringLiteral("attachment_id"))}});
      }
      wire.insert(QStringLiteral("attachments"), references);
      return QPair<QJsonObject, QString>{wire, {}};
    }));
  });
  // Resolve current account access when an image is requested, including after
  // the existing provider is replaced during authentication refresh.
  target->setImageAccessProvider([this] {
    return videoCircleAccessProvider_ ? videoCircleAccessProvider_() : DesktopVideoCircleAccess{};
  });
  target->setDownloadHandler([this, panel](const QJsonObject& session,
      const QString& id, RemoteAgentPanel::DownloadCompletion completion) {
    const DesktopVideoCircleAccess access = videoCircleAccessProvider_ ?
        videoCircleAccessProvider_() : DesktopVideoCircleAccess{};
    const DesktopSessionRoom room{session.value(QStringLiteral("device_slot")).toString(),
        session.value(QStringLiteral("login_session_id")).toString(),
        session.value(QStringLiteral("id")).toString()};
    auto* watcher = new QFutureWatcher<DesktopSessionAttachmentResult>(this);
    connect(watcher, &QFutureWatcher<DesktopSessionAttachmentResult>::finished, this,
            [this, panel, watcher, access, completion = std::move(completion)] {
      const auto result = watcher->result();
      watcher->deleteLater();
      if (!panel) return;
      if (!videoCircleAccessProvider_ ||
          videoCircleAccessProvider_().accountId != access.accountId) {
        completion({}, QStringLiteral("账号已切换"));
        return;
      }
      completion(result.path, result.error);
    });
    watcher->setFuture(QtConcurrent::run([access, room, id] {
      return DesktopSessionAttachments::download(access, room, id);
    }));
  });
}

void MainWindow::rebuildAgentPage() {
  if (agentPage_ == nullptr)
    return;
  auto *agentSplitter = agentPage_->findChild<QSplitter *>(
      QStringLiteral("agentContentSplitter"), Qt::FindDirectChildrenOnly);
  if (agentSplitter == nullptr)
    return;

  ++agentControllerGeneration_;
  const QJsonObject remoteToRestore =
      agentPanelStack_ && agentRemotePanel_ && agentPanelStack_->currentWidget() == agentRemotePanel_
          ? agentRemotePanel_->session() : QJsonObject();
  const QList<int> sizesToRestore = agentSplitter->sizes();

  const auto codexIdentity = codexPanel_ ? codexPanel_->identity() : MaiConversationIdentity{};
  const auto currentOwner = app_.chatState().ownerUserId();
  const bool preserveCodex = codexPanel_ &&
      (codexIdentity.accountId.empty() || codexIdentity.accountId == currentOwner.toStdString()) &&
      (!codexBackend_ || codexBackend_->account() == currentOwner);
  const bool restoreCodex = preserveCodex && agentPanelStack_ &&
      agentPanelStack_->currentWidget() == codexPanel_;
  if (preserveCodex) {
    // A same-account service refresh keeps the source, pending prompts and drafts.
    codexPanel_->setParent(agentPage_);
    codexPanel_->hide();
  } else {
    if (codexPanel_) codexPanel_->detachSource();
    delete codexPanel_;
    codexPanel_ = nullptr;
    codexDraftDirectory_.clear();
    codexFirstInput_.clear();
    delete codexBackend_;
    codexBackend_ = nullptr;
    codexRestorePending_ = false;
    codexCreatePending_ = false;
    codexOpenPending_ = false;
  }
  if (agentPanelStack_) delete agentPanelStack_;
  agentPanelStack_ = nullptr;
  agentRemotePanel_ = nullptr;
  delete agentSessions_;
  agentSessions_ = nullptr;

  // Only the native Codex catalog is local. Remote sessions stay owned by
  // their originating device, even when they use a different engine.
  agentSessions_ = new AgentSessionList(agentSplitter);
  agentPanelStack_ = new QStackedWidget(agentSplitter);
  // 远端待发内容与本地 Agent 使用同一账号私有目录，避免账号切换共享出站记录。
  agentRemotePanel_ = new RemoteAgentPanel(agentPanelStack_,
      QDir(accountAgentDirectory(app_.chatState().ownerUserId()))
          .filePath(QStringLiteral("remote-agent-outbox.json")));

  const QPointer<MainWindow> messageHost(this);
  const auto bindMessageHost = [messageHost](
      ConversationMessageView* row, ConversationMessageView::Actions actions,
      ConversationMessageView::ForwardPreparer prepare) {
    if (messageHost)
      messageHost->bindConversationHostActions(row, std::move(actions), std::move(prepare));
  };
  agentRemotePanel_->setConversationHostBinder(bindMessageHost);
  agentPanelStack_->addWidget(agentRemotePanel_);
  if (!codexPanel_) codexPanel_ = new ConversationSourceView(agentPanelStack_);
  codexPanel_->setObjectName(QStringLiteral("codexConversationPanel"));
  codexPanel_->setAgentCommands([this](const QString& command, const QString& argument, auto reply) {
    if (!codexBackend_ || accountDisconnectPending_ || codexBackend_->account() != app_.chatState().ownerUserId())
      return reply(QJsonObject{{"error",tr("会话已变化")}});
    codexBackend_->runSessionCommand(QString::fromStdString(codexPanel_->identity().conversationId),
                                    command, argument, std::move(reply));
  });
  // Resolve the current draft or thread for both file selection and drops.
  const auto creatorWorkspace = [this] {
    const auto workspace = codexPanel_->isDraft() ? codexDraftDirectory_
        : codexBackend_ ? codexBackend_->workspaceFor(QString::fromStdString(codexPanel_->identity().conversationId))
                        : QString();
    if (!workspace.isEmpty()) return workspace;
    const auto owner = app_.chatState().ownerUserId();
    return owner.isEmpty() ? QString() : QDir(accountAgentDirectory(owner)).filePath("Workspace");
  };
  codexPanel_->enableFileReferences([](const QString& model) {
    const auto info = maiCloudModelInfo(model.toStdString());
    return !info || info->supportsImages;
  }, creatorWorkspace);
  codexPanel_->setLocalCatalog(desktopCreatorModels().choices);
  connect(codexPanel_, &ConversationSourceView::newProviderRequested, agentPanelStack_,
          [this](const QString& model) {
    if (!codexBackend_ || codexOpenPending_ || accountDisconnectPending_ ||
        codexBackend_->account() != app_.chatState().ownerUserId() ||
        agentPanelStack_->currentWidget() != codexPanel_ || codexPanel_->isDraft() ||
        !DesktopAccountModelClient::supportedModels().contains(model)) return;
    // Cross-provider choices are labeled as new conversations. Keep the
    // current draft and all previous messages scoped to the original thread.
    codexFirstInput_.clear();
    codexDraftDirectory_.clear();
    ensureCodexBackend(true, model);
  });
  connect(codexPanel_, &ConversationSourceView::clearRequested, agentPanelStack_, [this] {
    const QPointer<MainWindow> guard(this);
    const QPointer<DesktopCodexBackend> backend(codexBackend_);
    const QPointer<ConversationSourceView> panel(codexPanel_);
    if (!backend || !panel || !panel->canClearHistory() || codexOpenPending_) return;
    const auto thread = panel->identity().conversationId;
    if (!AppMessageDialog::confirm(this, tr("清空当前对话"),
            tr("清空本机当前对话的所有消息？本机时光胶囊保留文字，工作目录、会话设置和定时任务将保留。其他设备可能仍有历史副本。"), tr("清空消息"), true)) return;
    if (!guard || !backend || !panel || backend != codexBackend_ || panel != codexPanel_ ||
        accountDisconnectPending_ || codexOpenPending_ || agentPanelStack_->currentWidget() != panel ||
        backend->account() != app_.chatState().ownerUserId() || panel->identity().conversationId != thread ||
        !panel->canClearHistory()) return;
    if (backend->manageSession(QString::fromStdString(thread), "clear"))
      panel->setClearingThread(QString::fromStdString(thread));
    else
      showToast(tr("对话暂不可清空，请稍后重试"), 13, 2500);
  });
  connect(codexPanel_, &ConversationSourceView::draftRequested, agentPanelStack_,
          [this](const QString& model, const QString& input) {
    if (accountDisconnectPending_ || codexOpenPending_ || !codexPanel_->isDraft() ||
        agentPanelStack_->currentWidget() != codexPanel_ ||
        codexPanel_->identity().accountId != app_.chatState().ownerUserId().toStdString() ||
        !DesktopAccountModelClient::supportedModels().contains(model)) return;
    codexFirstInput_ = input;
    ensureCodexBackend(true, model);
    if (!codexOpenPending_) {
      codexRequestedModel_.clear();
      codexFirstInput_.clear();
    }
  });
  connect(codexPanel_, &ConversationSourceView::attachRequested, agentPanelStack_, [this, creatorWorkspace] {
    const auto owner = app_.chatState().ownerUserId();
    const auto generation = agentControllerGeneration_;
    const QPointer<ConversationSourceView> panel(codexPanel_);
    const QPointer<MainWindow> guard(this);
    const auto source = panel->identity();
    if (owner.isEmpty() || source.accountId != owner.toStdString()) return;
    const auto paths = QFileDialog::getOpenFileNames(this, tr("选择图片或引用本地文件"), creatorWorkspace());
    if (!guard || !panel || paths.isEmpty() || accountDisconnectPending_ || generation != agentControllerGeneration_ ||
        app_.chatState().ownerUserId() != owner || panel->identity().conversationId != source.conversationId ||
        agentPanelStack_->currentWidget() != panel.data()) return;
    panel->appendFiles(paths);
  });
  codexPanel_->setConversationHostBinder(bindMessageHost);
  agentPanelStack_->addWidget(codexPanel_);
  connect(agentSessions_, &AgentSessionList::moreCodexSessionsRequested, this,
          [this] { if (codexBackend_) codexBackend_->loadMoreSessions(); });
  connect(agentSessions_, &AgentSessionList::codexSessionAction, this,
          [this](const QString& thread, const QString& title, const QString& action) {
    const QPointer<MainWindow> guard(this);
    const QPointer<DesktopCodexBackend> backend(codexBackend_);
    if (!backend || accountDisconnectPending_) return;
    QString name;
    if (action == "rename") {
      AppTextInputDialog::Options options;
      options.title = tr("重命名对话");
      options.placeholder = tr("对话名称");
      options.initialText = title;
      bool accepted = false;
      name = AppTextInputDialog::getText(this, options, &accepted).trimmed();
      if (!accepted || name.isEmpty() || name == title) return;
    } else if (action != "delete" || !AppMessageDialog::confirm(this, tr("删除对话"),
                   tr("删除“%1”及其中的聊天记录？此操作无法恢复。").arg(title), tr("删除"), true)) return;
    if (!guard || !backend || backend != codexBackend_ || accountDisconnectPending_ ||
        backend->account() != app_.chatState().ownerUserId()) return;
    if (!backend->manageSession(thread, action, name)) showToast(tr("对话暂不可修改，请稍后重试"), 13, 2500);
  });
  connect(agentSessions_, &AgentSessionList::codexSelected, this, [this](const QString& thread) {
    if (codexCreatePending_ || codexOpenPending_) {
      showToast(QStringLiteral("正在打开 Codex 对话，请稍后重试"), 13, 2500);
      return;
    }
    codexFirstInput_.clear();
    codexRequestedModel_.clear();
    codexOpenPending_ = true;
    if (!codexBackend_ || !codexBackend_->resumeSession(thread)) {
      codexOpenPending_ = false;
      showToast(QStringLiteral("Codex 对话暂不可用，请重试"), 13, 2500);
    }
  });
  agentSessions_->setRemoteSessions(remoteAgentSessions_);
  agentSessions_->setRemoteDevices(remoteAgentDevices_);
  wireRemoteAgentPanel();
  const QString accountRoot = accountAgentDirectory(app_.chatState().ownerUserId());
  const QString defaultWorkspace = accountRoot.isEmpty() ? QString() :
      QDir(accountRoot).filePath(QStringLiteral("Workspace"));
  if (sessionSync_) sessionSync_->setDefaultWorkspaceDirectory(defaultWorkspace);
  probeVideoCircleAvailability();
  agentSplitter->addWidget(agentSessions_);
  agentSplitter->addWidget(agentPanelStack_);
  agentSplitter->setStretchFactor(0, 0);
  agentSplitter->setStretchFactor(1, 1);
  if (sizesToRestore.size() == 2 && sizesToRestore.at(0) > 0 &&
      sizesToRestore.at(1) > 0) {
    agentSplitter->setSizes(sizesToRestore);
  } else {
    agentSplitter->setSizes(QList<int>() << UiZoom::s(300) << UiZoom::s(980));
  }

  connect(agentSessions_, &AgentSessionList::remoteSelected, this, &MainWindow::openRemoteConversation);
  connect(agentSessions_, &AgentSessionList::newSessionRequested, this, &MainWindow::chooseCodexDirectory);
  connect(agentSessions_, &AgentSessionList::remoteCreateRequested, this,
          [this](const QJsonObject& device) {
            if (!sessionSync_) {
              showToast(QStringLiteral("设备同步服务尚未连接"), 13, 3000);
              return;
            }
            QPointer<MainWindow> guard(this);
            sessionSync_->sendRemoteLifecycle(
                device, {{QStringLiteral("action"), QStringLiteral("session_create")}},
                [guard, device](const QJsonObject& result, const QString& error) {
                  if (!guard) return;
                  if (guard->agentSessions_ && error.isEmpty() && result["ok"].toBool())
                    guard->agentSessions_->revealRemoteGroup(device);
                  guard->showToast(error.isEmpty() && result.value(QStringLiteral("ok")).toBool()
                                       ? QStringLiteral("对话已在所属设备创建")
                                       : error.isEmpty() ? QStringLiteral("新建对话失败") : error,
                                   13, 3500);
                });
          });
  connect(agentSessions_, &AgentSessionList::remoteEditRequested, this,
          [this](const QJsonObject& session, bool workspace) {
            AppTextInputDialog::Options options;
            options.title = workspace ? tr("更换工作目录") : tr("重命名对话");
            options.placeholder = workspace ? tr("所属电脑上的现有绝对路径") : tr("对话名称");
            if (!workspace) options.initialText = session.value("title").toString();
            bool accepted = false;
            const auto value = AppTextInputDialog::getText(this, options, &accepted).trimmed();
            if (!accepted || value.isEmpty() || !sessionSync_) return;
            const QPointer<MainWindow> owner(this);
            const auto report = [owner](const QJsonObject&, const QString& error) {
              if (owner && !error.isEmpty()) owner->showToast(error, 13, 3500);
            };
            // Routing revalidates the captured device login after the editor closes.
            if (workspace)
              sessionSync_->sendRemoteLifecycle(session, {{"action", "session_set_workspace"},
                  {"target_session_id", session.value("id")}, {"workspace_path", value}}, report);
            else
              sessionSync_->sendRemoteCommand(session, {{"action", "rename"}, {"title", value}}, report);
          });
  connect(agentSessions_, &AgentSessionList::remoteDeleteRequested, this,
          [this](const QJsonObject& session) {
            if (!sessionSync_) {
              showToast(QStringLiteral("设备同步服务尚未连接"), 13, 3000);
              return;
            }
            QString title = session.value(QStringLiteral("title")).toString();
            if (title.isEmpty() || title == QStringLiteral("New session"))
              title = QStringLiteral("新对话");
            if (!AppMessageDialog::confirm(
                    this, QStringLiteral("删除其他设备的对话"),
                    QStringLiteral("删除“%1”及其中的聊天记录？\n此操作会在所属设备上执行，删除后无法恢复。")
                        .arg(title),
                    QStringLiteral("删除"), /*destructive=*/true))
              return;
            const QJsonObject device{{QStringLiteral("device_slot"),
                                       session.value(QStringLiteral("device_slot"))},
                                      {QStringLiteral("device_id"),
                                       session.value(QStringLiteral("device_id"))},
                                      {QStringLiteral("login_session_id"),
                                       session.value(QStringLiteral("login_session_id"))}};
            QPointer<MainWindow> guard(this);
            sessionSync_->sendRemoteLifecycle(
                device,
                {{QStringLiteral("action"), QStringLiteral("session_delete")},
                 {QStringLiteral("target_session_id"), session.value(QStringLiteral("id"))}},
                [guard, session](const QJsonObject& result, const QString& error) {
                  if (!guard) return;
                  if (!error.isEmpty() || !result.value(QStringLiteral("ok")).toBool()) {
                    guard->showToast(error.isEmpty() ? QStringLiteral("删除对话失败") : error, 13, 3500);
                    return;
                  }
                  guard->showToast(QStringLiteral("对话已删除"), 13, 2500);
                  if (guard->agentRemotePanel_ && guard->agentPanelStack_ &&
                      guard->agentPanelStack_->currentWidget() == guard->agentRemotePanel_ &&
                      guard->agentRemotePanel_->session().value(QStringLiteral("id")) ==
                          session.value(QStringLiteral("id"))) {
                    guard->showCodexDraft();
                    guard->agentSessions_->setCurrent({});
                  }
                });
          });
  agentSessions_->refresh();
  agentPanelStack_->setCurrentWidget(codexPanel_);
  if (!remoteToRestore.isEmpty()) {
    agentPanelStack_->setCurrentWidget(agentRemotePanel_);
    agentRemotePanel_->openSession(remoteToRestore);
    agentSessions_->setCurrentRemote(remoteToRestore);
  }
  if (codexBackend_)
    agentSessions_->setCodexSessions(codexBackend_->sessions(), codexBackend_->hasMoreSessions());
  if (restoreCodex) {
    agentPanelStack_->setCurrentWidget(codexPanel_);
    agentSessions_->setCurrentCodex(QString::fromStdString(codexIdentity.conversationId));
  } else if (remoteToRestore.isEmpty() && contentStack_->currentWidget() == agentPage_) {
    showCodexDraft();
  }
}

// Codex uses the same account model service and common transcript host. The
// engine is lazy and account-owned; merely opening Creator reads its catalog
// without creating an empty native session or touching another source's state.
void MainWindow::installCodexWelcome() {
  const auto service = sharedToolService();
  if (!service) return;
  std::vector<MaiToolSpec> tools;
  for (const auto& spec : service->codexSpecs()) tools.push_back(spec.tool);
  const QPointer<ConversationSourceView> panel(codexPanel_);
  panel->setWelcome(createCreatorWelcome(panel, tools, [panel](const QString& example) {
    if (panel) panel->appendDraft(example);
  }));
}

void MainWindow::showCodexDraft() {
  const auto owner = app_.chatState().ownerUserId();
  if (!codexPanel_ || owner.isEmpty() || accountDisconnectPending_) return;
  agentPanelStack_->setCurrentWidget(codexPanel_);
  agentSessions_->setCurrent({});
  if (codexPanel_->isDraft()) return;
  installCodexWelcome();
  auto models = desktopCreatorModels();
  codexPanel_->setTitle(QStringLiteral("新对话"));
  codexPanel_->beginDraft({"codex", owner.toStdString(), {}}, models);
}

void MainWindow::chooseCodexDirectory() {
  if (!codexPanel_ || accountDisconnectPending_ || codexOpenPending_) return;
  const auto owner = app_.chatState().ownerUserId();
  const auto generation = agentControllerGeneration_;
  const QPointer<MainWindow> guard(this);
  const auto initial = codexBackend_ && !codexPanel_->isDraft()
      ? codexBackend_->workspaceFor(QString::fromStdString(codexPanel_->identity().conversationId))
      : codexDraftDirectory_;
  QFileDialog dialog(this, tr("选择新对话的工作目录"), initial.isEmpty()
      ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : initial);
  dialog.setFileMode(QFileDialog::Directory);
  dialog.setOption(QFileDialog::ShowDirsOnly);
  if (dialog.exec() != QDialog::Accepted || !guard || dialog.selectedFiles().isEmpty() ||
      accountDisconnectPending_ || owner != app_.chatState().ownerUserId() ||
      generation != agentControllerGeneration_ || codexOpenPending_) return;
  const auto directory = QFileInfo(dialog.selectedFiles().first()).canonicalFilePath();
  if (directory.isEmpty() || !QFileInfo(directory).isDir() || QDir(directory).isRoot()) {
    showToast(tr("请选择有效的工作目录"), 13, 2500);
    return;
  }
  codexRestorePending_ = false;
  codexDraftDirectory_ = directory;
  showCodexDraft();
}

std::shared_ptr<MaiSharedToolService> MainWindow::sharedToolService() {
    const auto owner = app_.chatState().ownerUserId();
    if (owner.isEmpty()) return {};
    if (sharedTools_ && sharedToolsOwner_ == owner && sharedTools_->isActive()) return sharedTools_;
    if (sharedTools_) sharedTools_->revoke();
    // This context has one owner: the shared service. A QObject parent would
    // destroy it while an admitted worker still retains the service.
    auto host = std::shared_ptr<QObject>(new QObject, [](QObject* object) {
        if (object->thread() == QThread::currentThread())
            delete object;
        else
            object->deleteLater();
    });
    auto registry = std::make_unique<MaiToolRegistry>();
    registerMaiChatHostTools(*registry, app_);
    QPointer<MainWindow> cloudPresenter(this);
    const auto cloudOwner = maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : QString();
    registerDesktopCloudDriveTools(
        *registry,
        [cloudPresenter, cloudOwner, provider = videoCircleAccessProvider_] {
            if (!cloudPresenter || !provider) return DesktopVideoCircleAccess{};
            const auto access = provider();
            return !cloudOwner.isEmpty() && access.accountId != cloudOwner ? DesktopVideoCircleAccess{} : access;
        },
        host.get(),
        [cloudPresenter](const QString& path, bool isImage, std::shared_ptr<MaiCloudVod> cloudSource) {
            if (cloudPresenter.isNull()) return false;
            if (isImage) {
                if (cloudPresenter->imagePreviewDialog_) return false;
                MaiImageReadOptions options{};
                options.max_output_width = options.max_output_height = 4096;
                const QImage decoded = desktopReadRasterFile(path, options).image;
                if (decoded.isNull()) return false;
                const QPixmap image = QPixmap::fromImage(decoded);
                cloudPresenter->openImagePreview(path, nullptr, &image);
                if (!cloudPresenter->imagePreviewDialog_) return false;
                QObject::connect(cloudPresenter->imagePreviewDialog_, &QObject::destroyed, cloudPresenter.data(),
                                 [path] { QFile::remove(path); });
                return true;
            }
            if (!cloudPresenter->openCloudVideo(path, std::move(cloudSource))) return false;
            return true;
        },
        [cloudPresenter](const QString& session) {
            return cloudPresenter && cloudPresenter->sessionSync_ ? cloudPresenter->sessionSync_->localRoom(session)
                                                                  : DesktopSessionRoom{};
        });
    sharedTools_ = std::make_shared<MaiSharedToolService>(std::move(registry), std::move(host));
    sharedToolsOwner_ = owner;
    return sharedTools_;
}

void MainWindow::ensureCodexBackend(bool createSession, const QString& requestedModel) {
  if (!agentSessions_ || !codexPanel_ || accountDisconnectPending_) return;
  if (createSession) {
    if (codexCreatePending_ || codexOpenPending_) {
      showToast(QStringLiteral("正在打开 Codex 对话，请稍后重试"), 13, 2500);
      return;
    }
    codexRestorePending_ = false;
    codexCreatePending_ = true;
    codexOpenPending_ = true;
    codexRequestedModel_ = requestedModel;
  }
  if (createSession && codexBackend_ && codexBackend_->hasFailed()) {
    if (!codexBackend_->canRetryStart()) {
      codexCreatePending_ = false;
      codexOpenPending_ = false;
      showToast(QStringLiteral("Codex 暂不可用，当前任务未被自动停止"), 13, 3500);
      return;
    }
    if (!codexPanel_->isDraft()) codexPanel_->detachSource();
    delete codexBackend_;
    codexBackend_ = nullptr;
  }
  if (codexBackend_) {
    if (codexCreatePending_ && codexBackend_->isReady()) {
      codexCreatePending_ = false;
      if (!codexBackend_->createSession(codexRequestedModel_, codexDraftDirectory_)) {
        codexOpenPending_ = false;
        showToast(QStringLiteral("Codex 正在处理上一次操作，请稍后重试"), 13, 2500);
      }
    }
    return;
  }
  const auto owner = app_.chatState().ownerUserId();
  const auto info = maiCloudModelInfo("deepseek-flash");
  const auto accountRoot = accountAgentDirectory(owner);
  if (owner.isEmpty() || accountRoot.isEmpty() || !info || info->wire != MaiWireApi::Responses) {
    codexCreatePending_ = codexOpenPending_ = false;
    showToast(QStringLiteral("无法打开当前账号的创作中心"), 13, 2500);
    return;
  }
  const auto effortPreference = QSettings().value(QStringLiteral("agent/reasoningEffort"), QStringLiteral("high")).toString();
  const auto endpoints = desktopModelEndpoints();
  const auto modelValue = [&](const MaiCloudModelInfo& selected) {
    QJsonArray efforts;
    if (selected.supportsReasoningEffort)
      for (const auto& effort : maiReasoningEffortsForModel(selected.model)) efforts.append(QString::fromStdString(effort));
    const auto selectedEffort = maiNormalizeReasoningEffortForModel(selected.model, effortPreference.toStdString());
    return QJsonObject{{"id", QString::fromStdString(selected.model)},
      {"base_url", DesktopAccountModelClient::baseUrlForProvider(endpoints, QString::fromStdString(selected.provider))},
      {"wire_api", "responses"}, {"reasoning_effort", selected.supportsReasoningEffort ? QJsonValue(QString::fromStdString(selectedEffort)) : QJsonValue(QJsonValue::Null)},
      {"context_window", qint64(selected.contextLimits.contextWindowTokens)},
      {"reasoning_efforts", efforts}, {"supports_images", selected.supportsImages}};
  };
  DesktopCodexBackend::Configuration config;
  config.account = owner;
  config.cloudAccountId = maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : QString();
  config.sharedTools = sharedToolService();
  const QPointer<MainWindow> toolOwner(this);
  config.hostToolsOwnerValid = [toolOwner, owner] {
    return toolOwner && !toolOwner->accountDisconnectPending_ &&
        toolOwner->app_.chatState().ownerUserId() == owner;
  };
#ifdef Q_OS_MACOS
  config.libraryPath = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
      QStringLiteral("../Frameworks/libcodex_maichat_agent.dylib"));
#elif defined(Q_OS_WIN)
  config.libraryPath = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
      QStringLiteral("codex_maichat_agent.dll"));
#else
  config.libraryPath = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
      QStringLiteral("libcodex_maichat_agent.so"));
#endif
#ifdef Q_OS_MACOS
  const QString helper = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
      QStringLiteral("../Helpers/maichat-codex-helper"));
#elif defined(Q_OS_WIN)
  const QString helper = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
      QStringLiteral("maichat-codex-helper.exe"));
#else
  const QString helper = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(
      QStringLiteral("maichat-codex-helper"));
#endif
  QJsonArray additional;
  for (const auto& id : DesktopAccountModelClient::supportedModels()) {
    const auto selected = maiCloudModelInfo(id.toStdString());
    if (!selected || selected->wire != MaiWireApi::Responses) continue;
    if (!config.credentialRoutes.count(selected->provider)) {
      auto bridge = createCodexCredentialBridge(QString::fromStdString(selected->provider), agentControllerGeneration_);
      if (!bridge) continue;
      config.credentialRoutes.emplace(selected->provider, std::move(bridge));
    }
    if (selected->model != info->model)
      additional.append(QJsonObject{{"credential_binding", QString::fromStdString(selected->provider)}, {"model", modelValue(*selected)}});
  }
  if (!config.credentialRoutes.count(info->provider)) {
    if (createSession) showToast(QStringLiteral("账号模型尚未就绪，请稍后重试"), 13, 2500);
    codexCreatePending_ = false; codexOpenPending_ = false; return;
  }
  config.options = {{"storage_directory", QDir(accountRoot).absoluteFilePath(QStringLiteral("Codex"))},
                    {"workspace", QDir(accountRoot).absoluteFilePath(QStringLiteral("Workspace"))},
                    {"helper_executable", helper}, {"account_generation", qint64(agentControllerGeneration_)},
                    {"credential_binding", QString::fromStdString(info->provider)},
                    {"model", modelValue(*info)}, {"model_routes", additional}};
  codexRestorePending_ = !createSession && agentPanelStack_->currentWidget() == codexPanel_ && codexPanel_->isDraft() &&
      codexDraftDirectory_.isEmpty() && !codexPanel_->hasDraftText();
  // 同账号设备操作只走 Session Sync。普通好友消息不再进入创作会话。
  config.createConnector = [toolOwner, owner](const QString& directory, std::function<void(QString, QString)> done) {
    if (!toolOwner || toolOwner->accountDisconnectPending_ || !toolOwner->sessionSync_ ||
        toolOwner->app_.chatState().ownerUserId() != owner || !toolOwner->app_.connectionReady())
      return done({}, tr("当前账号的设备同步未连接"));
    toolOwner->sessionSync_->createLocalConnector(directory, std::move(done));
  };
  config.sessionTools = std::make_shared<MaiToolRegistry>();
  const auto tools = config.sessionTools;
  codexBackend_ = new DesktopCodexBackend(std::move(config), this);
  const QPointer<DesktopCodexBackend> engine(codexBackend_);
  registerDesktopRemoteSessionTools(*tools, codexBackend_, [toolOwner, owner, engine]() -> DesktopSessionSyncCoordinator* {
    if (!toolOwner || !engine || !engine->isReady() || toolOwner->codexBackend_ != engine ||
        toolOwner->accountDisconnectPending_ || !toolOwner->app_.connectionReady() ||
        toolOwner->app_.chatState().ownerUserId() != owner)
      return nullptr;
    const auto account = toolOwner->app_.client().currentAccount();
    return account.isValid() && account.ownerUserId == owner ? toolOwner->sessionSync_ : nullptr;
  });
  connect(codexBackend_, &DesktopCodexBackend::readyChanged, this, [this](bool ready) {
    if (ready && codexCreatePending_ && !accountDisconnectPending_ &&
        codexBackend_->account() == app_.chatState().ownerUserId()) {
      codexCreatePending_ = false;
      if (!codexBackend_->createSession(codexRequestedModel_, codexDraftDirectory_)) {
        codexOpenPending_ = false;
        showToast(QStringLiteral("Codex 对话创建失败，请重试"), 13, 2500);
      }
    }
  });
  connect(codexBackend_, &DesktopCodexBackend::sessionsChanged, this, [this, owner] {
    if (accountDisconnectPending_ || owner != app_.chatState().ownerUserId()) return;
    const auto& sessions = codexBackend_->sessions();
    agentSessions_->setCodexSessions(sessions, codexBackend_->hasMoreSessions());
    // Only the initial catalog may restore the latest thread. A later catalog
    // refresh must never steal focus from a remote selection or a new thread.
    if (!std::exchange(codexRestorePending_, false) || sessions.empty() ||
        agentPanelStack_->currentWidget() != codexPanel_ || !codexPanel_->isDraft() ||
        codexPanel_->hasDraftText() || codexOpenPending_) return;
    codexRequestedModel_.clear();
    codexFirstInput_.clear();
    codexOpenPending_ = codexBackend_->resumeSession(QString::fromStdString(sessions.front().id));
    if (!codexOpenPending_) showToast(QStringLiteral("最近对话暂不可用，请重试"), 13, 2500);
  });
  connect(codexBackend_, &DesktopCodexBackend::sessionActionFailed, this, [this](const QString& code) {
    if (codexPanel_) codexPanel_->setClearingThread({});
    showToast(code == "thread_busy" ? tr("请先停止当前任务") : tr("对话修改失败，请重新打开后重试"), 13, 3000);
  });
  connect(codexBackend_, &DesktopCodexBackend::sessionCleared, this, [this, owner](const QString& thread) {
    if (!codexPanel_ || accountDisconnectPending_ || app_.chatState().ownerUserId() != owner) return;
    codexPanel_->historyCleared(thread);
  });
  connect(codexBackend_, &DesktopCodexBackend::sessionDeleted, this, [this](const QString& thread) {
    if (!codexPanel_ || codexPanel_->identity().conversationId != thread.toStdString()) return;
    codexPanel_->detachSource();
    agentSessions_->setCurrentCodex({});
    if (agentPanelStack_->currentWidget() == codexPanel_) showCodexDraft();
  });
  connect(codexBackend_, &DesktopCodexBackend::sessionReady, this, [this, owner](const QString& thread) {
    if (!codexOpenPending_ || app_.chatState().ownerUserId() != owner) return;
    codexOpenPending_ = false;
    // The source's original settings observation owns the model picker.
    codexPanel_->setTitle(QStringLiteral("Codex"));
    const bool creating = !codexRequestedModel_.isEmpty() && codexPanel_->isDraft();
    const auto requested = std::exchange(codexRequestedModel_, {});
    const auto input = std::exchange(codexFirstInput_, {});
    const MaiConversationIdentity identity{"codex", owner.toStdString(), thread.toStdString()};
    if (creating) {
      codexPanel_->acceptDraft(codexBackend_->source(thread), identity, requested, input);
      codexDraftDirectory_.clear();
    } else {
      installCodexWelcome();
      codexPanel_->setSource(codexBackend_->source(thread), identity);
    }
    agentSessions_->setCurrentCodex(thread);
    agentPanelStack_->setCurrentWidget(codexPanel_);
  });
  connect(codexBackend_, &DesktopCodexBackend::failed, this, [this](const QString&) {
    if (codexPanel_ && codexBackend_->hasFailed()) codexPanel_->setClearingThread({});
    // A catalog refresh can fail while a separate open is still in flight.
    if (codexBackend_->openingSession() && !codexBackend_->hasFailed()) return;
    if (codexRestorePending_ || codexCreatePending_ || codexOpenPending_)
      showToast(QStringLiteral("Codex 暂不可用，已保留当前对话"), 13, 3500);
    codexCreatePending_ = false;
    codexOpenPending_ = false;
    codexRequestedModel_.clear();
    codexFirstInput_.clear();
    codexRestorePending_ = false;
  });
  if (sessionSync_) sessionSync_->setCodexBackend(codexBackend_);
  codexBackend_->start();
}

void MainWindow::setUpMessageNotifications() {
  // 系统托盘不可用时（某些精简桌面环境）直接不做通知，而不是崩掉或静默假装成功。
  if (!QSystemTrayIcon::isSystemTrayAvailable()) {
    qInfo("[notify] system tray unavailable; message notifications disabled");
    return;
  }
  // 必须给一个真图标：QSystemTrayIcon 拿到空图标时不会真正显示出来，
  // 而 showMessage 对一个没显示的托盘图标是静默失效的——代码照跑、日志照打，
  // 屏幕上什么都不出现。这个坑我踩过一次，是靠真机截图才发现的。
  QIcon trayImage = windowIcon();
  if (trayImage.isNull())
    trayImage = QIcon(QStringLiteral(":/maichat/app-icon.png"));
  // 图标仍然为空就别装通知能用了——托盘不显示时 showMessage 是静默失效的。
  if (trayImage.isNull()) {
    qWarning("[notify] app icon missing; message notifications disabled");
    return;
  }
  trayIcon_ = new QSystemTrayIcon(trayImage, this);
  trayIcon_->setToolTip(DesktopBrand::displayName());
  trayIcon_->show();

  connect(trayIcon_, &QSystemTrayIcon::messageClicked, this,
          [this] {
            if (lastNotifiedSession_.isEmpty()) return openConversationFromNotification(lastNotifiedPeerId_);
            const auto target = std::exchange(lastNotifiedSession_, {});
            if (!sessionSync_ || accountDisconnectPending_) return;
            const auto room = sessionSync_->notificationRoom(target);
            if (room.isEmpty()) return;
            if (isMinimized()) setWindowState(windowState() & ~Qt::WindowMinimized);
            show();
            raise();
            activateWindow();
            if (room["id"].toString().startsWith("hcx_")) {
              connectorNavButton_->click();
              if (connectorPage_) connectorPage_->openRemoteSession(room);
            } else {
              showAgentPage();
              openRemoteConversation(room);
            }
          });
  connect(&app_, &RemoteIMApplication::incomingMessageArrived, this,
          [this](const QString &peerId, const RemoteIMMessage &message) {
            handleIncomingMessageForNotification(peerId, message);
          });
}

bool MainWindow::appIsForegroundVisible() const {
  // 用整个应用的激活态，而不是只看主窗口：自绘对话框获得焦点时主窗口的
  // isActiveWindow() 会是 false，但 MaiChat
  // 显然仍在用户眼前，也不该弹系统通知。
  const bool applicationActive =
      QGuiApplication::applicationState() == Qt::ApplicationActive;
  return MessageNotification::shouldSuppressForForegroundWindow(
      applicationActive, isMinimized());
}

void MainWindow::handleIncomingMessageForNotification(
    const QString &peerId, const RemoteIMMessage &message) {
  if (app_.muted("direct:" + peerId)) return;
  // App reception, SQLite persistence and unread updates have already committed.
  // Consult the latest local preference before occupying any notification gate.
  if (MessageNotification::doNotDisturbEnabled()) {
    notificationTracker_.clearAll();
    lastNotifiedPeerId_.clear();
    lastNotifiedSession_ = {};
    return;
  }
  if (!trayIcon_ || peerId.isEmpty())
    return;

  if (appIsForegroundVisible()) {
    // 应用就在用户眼前时，消息页红点和列表更新已经足够；无论当前打开哪一页，
    // 再弹一层 Windows 通知都是纯打扰。
    qInfo("[notify] suppressed peer=%s reason=app-foreground",
          qUtf8Printable(peerId));
    notificationTracker_.clear(peerId);
    return;
  }

  const MessageNotification::DeliveryDecision decision =
      notificationTracker_.record(peerId, message.createdAtMillis);
  if (decision.disposition ==
      MessageNotification::DeliveryDisposition::StartupBacklog) {
    qInfo("[notify] suppressed peer=%s reason=startup-backlog",
          qUtf8Printable(peerId));
    return;
  }
  if (decision.disposition ==
      MessageNotification::DeliveryDisposition::AlreadyPending) {
    qInfo("[notify] suppressed peer=%s reason=already-pending pending=%d",
          qUtf8Printable(peerId), decision.pendingCount);
    return;
  }

  lastNotifiedSession_ = {};
  lastNotifiedPeerId_ = peerId;

  const QString title = MessageNotification::title(contactName(peerId), peerId);
  // Windows 的 QSystemTrayIcon 没有可复用的通知 ID，不能原位更新成“69 条”；
  // 再 show 一次只会新增气泡。未查看前只展示首条，数量交给会话未读红点。
  const QString body = MessageNotification::preview(message);
  // 正文不入日志：通知内容会进系统通知中心已经够了，日志里再存一份没有必要。
  qInfo("[notify] requested peer=%s pending=%d", qUtf8Printable(peerId),
        decision.pendingCount);
  trayIcon_->showMessage(title, body, QSystemTrayIcon::Information, 5000);
}

void MainWindow::updateDoNotDisturbPreference(bool enabled) {
  if (!MessageNotification::setDoNotDisturbEnabled(enabled)) {
    const QSignalBlocker blocker(settingsDoNotDisturb_);
    settingsDoNotDisturb_->setChecked(MessageNotification::doNotDisturbEnabled());
    showToast(QStringLiteral("免打扰设置保存失败，请重试"), 13, 2500);
    return;
  }
  // Turning it off only affects future arrivals; never replay silent history.
  if (!enabled) return;
  notificationTracker_.clearAll();
  lastNotifiedPeerId_.clear();
  lastNotifiedSession_ = {};
#ifdef Q_OS_WIN
  // Installed Qt's Windows backend maps BOTH empty strings to NIM_MODIFY/NIF_INFO
  // with empty szInfo: withdraw the current balloon without hiding the tray.
  // This does not promise deletion of Notification Center history or OS queues.
  // Other platforms must not receive an empty notification as a cancellation API.
  if (trayIcon_ && trayIcon_->isVisible())
    trayIcon_->showMessage(QString(), QString(), QSystemTrayIcon::NoIcon, 1);
#endif
}

void MainWindow::openConversationFromNotification(const QString &peerId) {
  if (peerId.isEmpty())
    return;
  qInfo("[notify] clicked peer=%s", qUtf8Printable(peerId));

  // 只解除最小化；showNormal 会同时清掉最大化/全屏状态。
  if (isMinimized())
    setWindowState(windowState() & ~Qt::WindowMinimized);
  show();
  raise();
  activateWindow();
  app_.selectPeer(peerId);
  showMessagesPage();
  notificationTracker_.clear(peerId);
}

void MainWindow::updateVisibleReadCursor() {
  if (studioMode_ || !messagesPage_ || !messagesPage_->isVisible() || !appIsForegroundVisible()) return;
  app_.markVisibleConversationRead(activeGroupId_.isEmpty() ? app_.chatState().selectedPeerId() : QString{},
                                   activeGroupId_);
}

void MainWindow::showMessagesPage() {
  closeStudio();
  const auto peer = app_.chatState().selectedPeerId();
  if (activeGroupId_.isEmpty() && app_.chatState().unreadCount(peer) > 0) app_.selectPeer(peer);
  // 用户看到消息了，堆积计数归零；不清的话下一条通知会显示成「第 5 条」，
  // 而他其实前 4 条都读过了。
  notificationTracker_.clear(app_.chatState().selectedPeerId());
  contentStack_->setCurrentWidget(messagesPage_);
  syncNavigationSelection();
  messageEditor_->setFocus();
  updateVisibleReadCursor();
}

void MainWindow::showContactsPage() {
  app_.refreshFriendList();
  refreshContactDirectory();
  contentStack_->setCurrentWidget(contactsPage_);
  if (studioLoader_ && app_.connectionReady()) studio_->refresh();
  syncNavigationSelection();
}

void MainWindow::showProfilePage() {
  refreshSettings();
  contentStack_->setCurrentWidget(profilePage_);
  syncNavigationSelection();
}

void MainWindow::showSettingsPage() {
  refreshSettings();
  contentStack_->setCurrentWidget(settingsPage_);
  syncNavigationSelection();
}

void MainWindow::showCloudDrivePage() {
  openCloudDrive();
}

void MainWindow::showAgentPage() {
  if (agentPanelStack_ && agentPanelStack_->currentWidget() == codexPanel_ &&
      codexPanel_->identity().conversationId.empty() && !codexPanel_->isDraft()) showCodexDraft();
  const bool backgroundOwner = codexBackend_ && !codexOpenPending_ && agentPanelStack_ &&
      agentPanelStack_->currentWidget() == codexPanel_ && codexPanel_->isDraft() &&
      codexDraftDirectory_.isEmpty() && !codexPanel_->hasDraftText();
  ensureCodexBackend(false);
  if (backgroundOwner) {
    codexRestorePending_ = codexBackend_->sessions().empty();
    if (!codexRestorePending_) {
      codexRequestedModel_.clear();
      codexFirstInput_.clear();
      codexOpenPending_ = codexBackend_->resumeSession(QString::fromStdString(codexBackend_->sessions().front().id));
    }
  }
  contentStack_->setCurrentWidget(agentPage_);
  syncNavigationSelection();
}

void MainWindow::syncNavigationSelection() {
  if (connectorPage_ && contentStack_->currentWidget() == connectorPage_) {
    updateNavigationSelection(connectorNavButton_);
    return;
  }
  if (contentStack_->currentWidget() == cloudDrivePage_) {
    updateNavigationSelection(cloudNavButton_);
    return;
  }
  if (contentStack_->currentWidget() == agentPage_) {
    updateNavigationSelection(agentNavButton_);
    return;
  }
  if (contentStack_->currentWidget() == contactsPage_) {
    updateNavigationSelection(contactsNavButton_);
    return;
  }
  if (contentStack_->currentWidget() == profilePage_) {
    updateNavigationSelection(settingsNavButton_);
    return;
  }
  if (contentStack_->currentWidget() == settingsPage_) {
    updateNavigationSelection(preferencesNavButton_);
    return;
  }
  updateNavigationSelection(messageNavButton_);
}

void MainWindow::updateNavigationSelection(QPushButton *selectedButton) {
  const QList<QPushButton *> buttons = {messageNavButton_, cloudNavButton_,
                                        agentNavButton_, connectorNavButton_, contactsNavButton_,
                                        settingsNavButton_, preferencesNavButton_};
  for (QPushButton *button : buttons) {
    if (!button)
      continue;
    const bool isSelected = button == selectedButton;
    button->setProperty("selected", isSelected);
    applyNavButtonIcon(button, isSelected);
    button->style()->unpolish(button);
    button->style()->polish(button);
    button->update();
  }
}

void MainWindow::updateConnectionIndicator() {
  if (!statusLabel_ || !settingsConnectionText_)
    return;
  const bool connected = app_.isConnected();
  statusLabel_->setText(QString());
  statusLabel_->setPixmap(statusDotPixmap(connected, UiZoom::s(9), UiZoom::s(2),
                                          statusLabel_->devicePixelRatioF()));
  statusLabel_->setProperty("connected", connected);
  statusLabel_->setToolTip(connected ? QStringLiteral("IM 已连接")
                                     : QStringLiteral("IM 未连接"));
  statusLabel_->setAccessibleDescription(connected ? QStringLiteral("已连接")
                                                   : QStringLiteral("未连接"));
  statusLabel_->update();
  settingsConnectionText_->setText(connected ? QStringLiteral("消息已连接")
                                             : QStringLiteral("消息未连接"));
  settingsConnectionText_->setProperty("connected", connected);
  settingsConnectionText_->setToolTip(statusLabel_->toolTip());
  settingsConnectionText_->setAccessibleDescription(statusLabel_->accessibleDescription());
  settingsConnectionText_->style()->unpolish(settingsConnectionText_);
  settingsConnectionText_->style()->polish(settingsConnectionText_);
}

void MainWindow::syncComposerPeer(const QString &peerId) {
  if (!messageEditor_ || composerPeerId_ == peerId)
    return;
  // Opening a different conversation invalidates a previously shown menu.
  commandMenu_->hide();
  commandMenu_->setProperty("peerId", QString());
  QScopedValueRollback<bool> switching(restoringComposer_, true);
  if (!composerPeerId_.isEmpty() && !composerPeerId_.startsWith("studio/")) {
    ComposerDraft draft;
    if (!messageEditor_->document()->isEmpty())
      draft.content = QTextDocumentFragment(messageEditor_->document());
    draft.quote = pendingQuote_;
    draft.hasQuote = hasPendingQuote_;
    if (!draft.content.isEmpty() || draft.hasQuote)
      composerDrafts_.insert(composerPeerId_, std::move(draft));
    else
      composerDrafts_.remove(composerPeerId_);
  }

  composerPeerId_ = peerId;
  messageEditor_->clear();
  cancelPendingReply();
  if (studioMode_) {
    const auto saved = studio_->draft();
    messageEditor_->setPlainText(saved["text"].toString());
    const auto path = saved["path"].toString();
    if (!path.isEmpty() && QFileInfo(path).isFile()) {
      auto cursor = messageEditor_->textCursor();
      cursor.setPosition(qBound(0,saved["position"].toInt(),messageEditor_->document()->characterCount()-1));
      messageEditor_->setTextCursor(cursor);
      if (saved["image"].toBool()) insertComposerImageFile(path); else insertComposerFile(path);
    }
    messageEditor_->moveCursor(QTextCursor::End);
  } else if (composerDrafts_.contains(peerId)) {
    const ComposerDraft draft = composerDrafts_.take(peerId);
    if (!draft.content.isEmpty()) {
      QTextCursor cursor = messageEditor_->textCursor();
      cursor.insertFragment(draft.content);
      cursor.movePosition(QTextCursor::End);
      messageEditor_->setTextCursor(cursor);
    }
    pendingQuote_ = draft.quote;
    hasPendingQuote_ = draft.hasQuote;
    refreshPendingReplyBar();
  }
  updateComposerState();
}

void MainWindow::refreshMessages() {
  RemoteDiagnostics::PerformanceSpan performance("message-refresh");
  const QString selectedPeer = displayedPeer();
  syncComposerPeer(selectedPeer);
  titleLabel_->setText(selectedPeer.isEmpty() ? QStringLiteral("请选择会话")
                                              : studioMode_ ? studio_->title() : contactName(selectedPeer));
  updateConnectionIndicator();
  updateComposerState();

  const QList<RemoteIMMessage> messages =
      displayedMessages(selectedPeer);
  sentApprovalTokens_.clear();
  resolvedApprovalTokens_.clear();
  autoDeclinedApprovalTokens_.clear();
  for (const RemoteIMMessage &message : messages) {
    if (!message.hasApprovalDecision || !message.approvalDecision.isValid())
      continue;
    const QString &token = message.approvalDecision.token;
    if (message.approvalDecision.action ==
        RemoteIMApprovalAction::AutoDeclined) {
      autoDeclinedApprovalTokens_.insert(token);
    } else if (message.approvalDecision.action ==
               RemoteIMApprovalAction::Resolved) {
      resolvedApprovalTokens_.insert(token);
    } else if (message.direction == RemoteIMMessageDirection::Outgoing &&
               message.status == RemoteIMMessageStatus::Sent) {
      sentApprovalTokens_.insert(token);
    }
  }
  bool needFullRebuild = selectedPeer != renderedPeerId_ ||
                         renderedEmptyView_ != messages.isEmpty() ||
                         messageLayout_->count() == 0;
  if (!needFullRebuild) {
    // 渲染窗口只覆盖尾部一批，重排检测同样只对着窗口做：窗口内的尾部块与
    // 已渲染的集合相同但顺序变化时才完整重建；增删交给增量路径。
    const int renderedCount = renderedMessageIds_.size();
    if (renderedCount > 0 && messages.size() >= renderedCount) {
      QStringList tailIds;
      tailIds.reserve(renderedCount);
      for (int i = messages.size() - renderedCount; i < messages.size(); ++i) {
        tailIds.append(messages.at(i).id);
      }
      if (tailIds != renderedMessageIds_) {
        QSet<QString> renderedIds;
        QSet<QString> tailIdSet;
        for (const QString &id : renderedMessageIds_)
          renderedIds.insert(id);
        for (const QString &id : tailIds)
          tailIdSet.insert(id);
        needFullRebuild = renderedIds == tailIdSet;
      }
    }
  }
// 好友资料回调可能晚于历史消息。仅在已绘制发送者的名称或头像 URL 变化时重建，
// 让旧气泡采用真实头像，同时避免常规消息更新触发整页重绘。
  if (!needFullRebuild) {
    const QList<QLabel *> avatars = messageContainer_->findChildren<QLabel *>();
    for (const QLabel *avatar : avatars) {
      const QString userId = avatar->property("avatarUserId").toString();
      if (userId.isEmpty())
        continue;
      QString avatarUrl;
      for (const RemoteIMContact &contact : app_.chatState().contacts()) {
        if (contact.userId == userId) {
          avatarUrl = contact.avatarUrl.trimmed();
          break;
        }
      }
      if (avatar->property("avatarDisplayName").toString() !=
              contactName(userId) ||
          avatar->property("avatarUrl").toString() != avatarUrl) {
        needFullRebuild = true;
        break;
      }
    }
  }
  if (needFullRebuild) {
    rebuildMessageList(selectedPeer, messages);
    return;
  }
  applyIncrementalMessageUpdate(messages);
}

MainWindow::ApprovalDisplayState
MainWindow::approvalDisplayState(const RemoteIMMessage &message) const {
  if (!message.hasApprovalRequest || !message.approvalRequest.isValid()) {
    return ApprovalDisplayState::Available;
  }
  const QString &token = message.approvalRequest.token;
  if (autoDeclinedApprovalTokens_.contains(token))
    return ApprovalDisplayState::AutoDeclined;
  if (resolvedApprovalTokens_.contains(token))
    return ApprovalDisplayState::Resolved;
  if (sentApprovalTokens_.contains(token))
    return ApprovalDisplayState::Sent;
  if (submittingApprovalTokens_.contains(token))
    return ApprovalDisplayState::Sending;
  return ApprovalDisplayState::Available;
}

// 针对切换会话等全量场景重建当前消息行和索引。
// 此路径会移除旧控件再创建新行；不能用于普通单条消息更新或流式内容刷新。
void MainWindow::rebuildMessageList(const QString &peerId,
                                    const QList<RemoteIMMessage> &messages) {
  const quint64 renderGeneration = ++messageRenderGeneration_;
  messageWindowFillScheduled_ = false;
  if (historyTrigger_) historyTrigger_->reset();
  messageScroll_->setUpdatesEnabled(false);
  const auto reveal = qScopeGuard([this] {
    updateMessageBubbleWidths();
    settleMessageLayout();
    scrollMessagesToBottom();
    messageScroll_->setUpdatesEnabled(true);
  });
  QObject::disconnect(messageScrollToBottomConn_);
  followingMessageBottom_ = false;
  if (earlierMessagesCanceled_) earlierMessagesCanceled_->store(true);
  ++earlierMessagesGeneration_;
  ++earlierAnchorGeneration_;
  QObject::disconnect(earlierAnchorConnection_);
  earlierMessagesPending_ = false;
  while (QLayoutItem *item = messageLayout_->takeAt(0)) {
    if (QWidget *widget = item->widget())
      delete widget;
    delete item;
  }
  renderedPeerId_ = peerId;
  textWindowTop_ = -1;
  textWindowHeight_ = 0;
  // A different peer or zoom generation never inherits old text state.
  for (auto* child : textPool_->findChildren<MarkdownLabel*>(QString(), Qt::FindDirectChildrenOnly))
    delete child;
  renderedMessageIds_.clear();
  messageRowById_.clear();
  renderedStatusById_.clear();
  renderedApprovalStateById_.clear();
  activityBubble_ = nullptr;
  const RemoteIMActivitySignal activity = app_.activityForPeer(peerId);
  renderedEmptyView_ = messages.isEmpty() && activity.activityId.isEmpty();
  // A short conversation still ends at the composer. Keep spare viewport
  // above its rows; the neutral empty-page illustration retains its own layout.
  messageLayout_->setAlignment(renderedEmptyView_ ? Qt::Alignment{} : Qt::AlignBottom);

  if (renderedEmptyView_) {
    auto *emptyView = new QWidget(messageContainer_);
    emptyView->setObjectName(QStringLiteral("emptyMessagesView"));
    auto *emptyLayout = new QVBoxLayout(emptyView);
    emptyLayout->setContentsMargins(0, 52, 0, 0);
    emptyLayout->setSpacing(10);

    auto *iconLabel = new QLabel(QStringLiteral("◇"), emptyView);
    iconLabel->setObjectName(QStringLiteral("emptyMessageIcon"));
    iconLabel->setAlignment(Qt::AlignCenter);
    auto *title = new QLabel(QStringLiteral("暂无消息"), emptyView);
    title->setObjectName(QStringLiteral("emptyMessageTitle"));
    title->setAlignment(Qt::AlignCenter);
    // Ordinary IM has no mandatory remote-task workflow; keep the neutral empty title only.
    emptyLayout->addWidget(iconLabel);
    emptyLayout->addWidget(title);
    emptyLayout->addStretch(1);
    UiZoom::setStyle(emptyView, QStringLiteral(R"(
            #emptyMessageIcon {
                color: #a3a3a3;
                font-size: @display;
                background: transparent;
            }
            #emptyMessageTitle {
                color: #171717;
                font-size: @body;
                font-weight: 700;
                background: transparent;
            }
        )"));
    messageLayout_->addWidget(emptyView);
    return;
  }

  // History is fetched by scroll intent; no load-button row occupies the timeline.
  // 渲染窗口：只画尾部这批。深度取「默认窗口」和「本会话此前翻过的深度」的较大者，
  // 用户往下翻过的历史在切走再切回时不丢。全量排版的首切成本见
  // kMessageRenderWindow。
  const int total = messages.size();
  const int remembered = renderedWindowByPeer_.value(peerId, 0);
  const int window = qBound(0, qMax(kMessageRenderWindow, remembered), total);
  // 首屏同步渲染的行数：AI 回答类的行一条就几百像素高，6 条足以铺满视口；
  // 同步多排一行就多一拍点击延迟（富格式段落实测 7ms/块、列表 32ms/块，
  // 长回答一条几十块）。窗口剩余部分在下方按小块分批补上。
  constexpr int kMessageRenderSyncRows = 6;
  const int syncRows = qMin(kMessageRenderSyncRows, window);
  const int firstRendered = total - syncRows;
  renderedWindowByPeer_.insert(peerId, window);
  QStringList renderedApprovalIds;
  for (int i = firstRendered; i < total; ++i) {
    const RemoteIMMessage &message = messages.at(i);
    QWidget *row = createMessageBubble(message);
    setMessageRowDivider(row, i > 0);
    messageLayout_->addWidget(row);
    // Deliver the first real-width resize before committing the viewport geometry.
    row->show();
    renderedMessageIds_.append(message.id);
    messageRowById_.insert(message.id, row);
    renderedStatusById_.insert(message.id, message.status);
    renderedApprovalStateById_.insert(message.id,
                                      approvalDisplayState(message));
    if (message.hasApprovalRequest && message.approvalRequest.isValid()) {
      renderedApprovalIds.append(message.id);
    }
  }
  // Keep the zero-height tail slot used by incremental insertion/activity.
  // A stretching tail would defeat bottom alignment for sparse conversations.
  messageLayout_->addSpacing(0);
  reconcileImToolGroups(messages);
  updateActivityBubble();

  QTimer::singleShot(0, this, [this, peerId, renderGeneration, renderedApprovalIds] {
    if (messageRenderGeneration_ != renderGeneration || renderedPeerId_ != peerId ||
        displayedPeer() != peerId)
      return;
    QTimer::singleShot(0, this, [this, peerId, renderGeneration, renderedApprovalIds] {
      if (messageRenderGeneration_ != renderGeneration || renderedPeerId_ != peerId ||
          displayedPeer() != peerId)
        return;
      QWidget *viewport = messageScroll_ ? messageScroll_->viewport() : nullptr;
      for (const QString &messageId : renderedApprovalIds) {
        QWidget *row = messageRowById_.value(messageId);
        if (!row || !viewport)
          continue;
        const QRect rowRect(row->mapTo(viewport, QPoint(0, 0)), row->size());
        const bool intersectsViewport = viewport->rect().intersects(rowRect);
        qInfo().noquote()
            << QStringLiteral("[approval-ui] card-rendered id=%1 peer=%2 "
                              "path=full-rebuild visible=%3 scroll=%4/%5")
                   .arg(messageId, peerId,
                        intersectsViewport ? QStringLiteral("true")
                                           : QStringLiteral("false"))
                   .arg(messageScroll_->verticalScrollBar()->value())
                   .arg(messageScroll_->verticalScrollBar()->maximum());
      }
    });
  });

  // The first SQL page may arrive after a small tool-only preview. Always
  // arrange an entry fill; a later publication also re-enters this same path.
  scheduleMessageWindowFill(30);
}

void MainWindow::scheduleMessageWindowFill(int delayMs) {
  if (messageWindowFillScheduled_ || !messageScroll_ || renderedPeerId_.isEmpty()) return;
  const QString peer = renderedPeerId_;
  const quint64 generation = messageRenderGeneration_;
  const quint64 userRevision = historyTrigger_ ? historyTrigger_->userRevision() : 0;
  messageWindowFillScheduled_ = true;
  QTimer::singleShot(delayMs, this, [this, peer, generation, userRevision] {
    // An old A callback must neither render into B/A nor clear its pending flag.
    if (generation != messageRenderGeneration_ || peer != renderedPeerId_ ||
        peer != displayedPeer()) return;
    messageWindowFillScheduled_ = false;
    scheduleTextWindow();
    if ((historyTrigger_ && historyTrigger_->userRevision() != userRevision) || earlierMessagesPending_) return;
    const auto messages = displayedMessages(peer);
    const int head = imWindowHead(messages);
    if (head <= 0 || head == messages.size()) return;
    const int target = imPageStart(messages, int(messages.size()),
                                   qMax(kMessageRenderWindow, renderedWindowByPeer_.value(peer)));
    const bool initialWindowPending = head > target;
    updateMessageBubbleWidths();
    settleMessageLayout();
    const int contentHeight = messageLayout_->totalHeightForWidth(messageScroll_->viewport()->width());
    const bool viewportUnderfilled = followingMessageBottom_ &&
        contentHeight < messageScroll_->viewport()->height();
    if (!initialWindowPending && !viewportUnderfilled) return;
    // Six visible slots, independent of the number of hidden tool records.
    const int start = imPageStart(messages, head, 6);
    prependRenderWindow(messages, initialWindowPending ? qMax(target, start) : start, true);
    scheduleMessageWindowFill(16);
  });
}


// Stored IDs still own their receipts and actions. A folded header covers its
// entire run, including members that have never needed a QWidget.
int MainWindow::imWindowHead(const QList<RemoteIMMessage>& messages) const {
  for (int index = 0; index < messages.size(); ++index) {
    const auto& id = messages.at(index).id;
    if (messageRowById_.contains(id)) return index;
    const auto group = imToolGroups_.constFind(imToolGroupByMessageId_.value(id));
    if (group != imToolGroups_.cend() && !group->renderedMembers.isEmpty()) return index;
  }
  return int(messages.size());
}

int MainWindow::imPageStart(const QList<RemoteIMMessage>& messages, int end, int budget) const {
  MaiTimelinePage<QString> page(budget);
  while (end > 0) {
    const auto key = imToolGroupByMessageId_.constFind(messages.at(end - 1).id);
    if (!page.include(key == imToolGroupByMessageId_.cend() ? std::nullopt : std::optional<QString>(*key))) break;
    --end;
  }
  return end;
}

bool MainWindow::deferredToolMember(const QString& id) const {
  const auto group = imToolGroups_.constFind(imToolGroupByMessageId_.value(id));
  if (group == imToolGroups_.cend() || imToolGroupDisclosureByKey_.value(group->key).expanded) return false;
  return !group->renderedMembers.isEmpty() || group->members.first() != id;
}

// 把渲染窗口向上扩：给 [newHeadIndex, 当前窗口头) 的消息补建气泡行。
// keepViewport=true 时锚定当前可视位置（头顶补内容视口不跳），跳转定位时传
// false。
void MainWindow::prependRenderWindow(const QList<RemoteIMMessage> &messages,
                                     int newHeadIndex, bool keepViewport) {
  int currentHead = messages.size();
  for (int i = 0; i < messages.size(); ++i) {
    if (messageRowById_.contains(messages.at(i).id)) {
      currentHead = i;
      break;
    }
  }
  if (newHeadIndex >= currentHead || newHeadIndex < 0)
    return;

  QScrollBar *bar = messageScroll_->verticalScrollBar();
  const int oldMax = bar->maximum();
  const bool wasUpdating = messageScroll_->updatesEnabled();
  messageScroll_->setUpdatesEnabled(false);
  const auto reveal = qScopeGuard([this, wasUpdating] { messageScroll_->setUpdatesEnabled(wasUpdating); });
  const int oldValue = bar->value();
  const bool followBottom = followingMessageBottom_;
  const quint64 anchorGeneration = ++earlierAnchorGeneration_;
  const quint64 userRevision = historyTrigger_ ? historyTrigger_->userRevision() : 0;
  QObject::disconnect(earlierAnchorConnection_);
  QPointer<QWidget> anchor;
  int anchorY = 0;
  if (keepViewport) {
    for (const QString& id : renderedMessageIds_) {
      QWidget* row = messageRowById_.value(id);
      if (!row || !row->isVisible()) continue;
      const QRect rect(row->mapTo(messageScroll_->viewport(), QPoint()), row->size());
      if (rect.bottom() < 0 || rect.top() > messageScroll_->viewport()->height()) continue;
      anchor = row;
      // 折叠组摘要会搬到更早的首行，锚定摘要本身而不是即将隐藏的原父行。
      for (auto* button : row->findChildren<QPushButton*>()) {
        if (button->isVisible() && button->property("toolGroupCount").isValid()) { anchor = button; break; }
      }
      anchorY = anchor->mapTo(messageScroll_->viewport(), QPoint()).y();
      break;
    }
  }
  constexpr int kLayoutBase = 0;
  QStringList newIds;
  for (int i = newHeadIndex; i < currentHead; ++i) {
    const RemoteIMMessage &message = messages.at(i);
    if (message.hasToolCard && deferredToolMember(message.id)) continue;
    QWidget *row = createMessageBubble(message);
    setMessageRowDivider(row, i > 0);
    messageLayout_->insertWidget(kLayoutBase + newIds.size(), row);
    row->show();
    newIds.append(message.id);
    messageRowById_.insert(message.id, row);
    renderedStatusById_.insert(message.id, message.status);
    renderedApprovalStateById_.insert(message.id,
                                      approvalDisplayState(message));
  }
  renderedMessageIds_ = newIds + renderedMessageIds_;
  // Remember logical depth; disclosure and deferred physical rows cannot change it.
  const auto peer = displayedPeer();
  QSet<QString> groups;
  int visible = 0;
  for (const auto& id : renderedMessageIds_) {
    const auto key = imToolGroupByMessageId_.constFind(id);
    if (key == imToolGroupByMessageId_.cend()) ++visible;
    else groups.insert(*key);
  }
  renderedWindowByPeer_[peer] = qMax(renderedWindowByPeer_.value(peer), visible + int(groups.size()));
  reconcileImToolGroups(messages);

  settleMessageLayout();
  if (followBottom) {
    // QScrollArea can clamp the old value while nested children resize. This
    // remains a layout change, not a request to stop following the new tail.
    followingMessageBottom_ = true;
    adjustingMessageBottom_ = true;
    bar->setValue(bar->maximum());
    adjustingMessageBottom_ = false;
    return;
  }
  if (!keepViewport) return;
  // 锚定实际可见部件；滚动条最大值会先后经历多个布局值，不能只补偿首次范围变化。
  const QString peerId = displayedPeer();
  const auto restore = [this, peerId, bar, oldMax, oldValue, anchor, anchorY, anchorGeneration, userRevision] {
    // 一次补页可能触发多次布局。用户已经继续滚动时，旧锚点不能抵消新的位移。
    if ((historyTrigger_ && historyTrigger_->userRevision() != userRevision) ||
        anchorGeneration != earlierAnchorGeneration_ || renderedPeerId_ != peerId ||
        displayedPeer() != peerId) return;
    if (anchor && anchor->isVisible()) {
      const int moved = anchor->mapTo(messageScroll_->viewport(), QPoint()).y() - anchorY;
      if (moved) bar->setValue(bar->value() + moved);
    } else {
      bar->setValue(oldValue + bar->maximum() - oldMax);
    }
  };
  QObject::disconnect(messageScrollToBottomConn_);
  earlierAnchorConnection_ = connect(bar, &QAbstractSlider::rangeChanged, this,
      [this, restore](int, int) { QTimer::singleShot(0, this, restore); });
  restore();
  QTimer::singleShot(0, this, restore);
  QTimer::singleShot(8, this, restore);
  QTimer::singleShot(32, this, [this, anchorGeneration] {
    if (earlierAnchorGeneration_ == anchorGeneration) QObject::disconnect(earlierAnchorConnection_);
  });
}

// 目标消息在渲染窗口之外（更早的）时，把窗口扩到覆盖它。引用跳转/搜索定位用：
// 定位的前提是那一行真的存在。
bool MainWindow::ensureMessageRendered(const QString &messageId) {
  if (auto* existing = messageRowById_.value(messageId)) {
    if (auto* row = dynamic_cast<ConversationMessageView*>(existing)) row->restoreTextBody(textPool_);
    return true;
  }
  const QString peer = displayedPeer();
  if (peer.isEmpty())
    return false;
  const QList<RemoteIMMessage> messages = displayedMessages(peer);
  for (int i = 0; i < messages.size(); ++i) {
    if (messages.at(i).id == messageId) {
      prependRenderWindow(messages, i, false);
      return messageRowById_.contains(messageId);
    }
  }
  return false;
}

QJsonObject MainWindow::cachedImToolCardData(const RemoteIMMessage &message) {
  const QString owner = app_.chatState().ownerUserId();
  const QString peer = displayedPeer();
  if (imToolCardPresentationOwner_ != owner || imToolCardPresentationPeer_ != peer) {
    imToolCardPresentationById_.clear();
    imToolCardPresentationOwner_ = owner;
    imToolCardPresentationPeer_ = peer;
  }
  auto found = imToolCardPresentationById_.find(message.id);
  if (found != imToolCardPresentationById_.end() && found->prepared == message.toolCardPresentation)
    return found->card;

  ImToolCardPresentation presentation;
  presentation.prepared = message.toolCardPresentation;
  presentation.card = message.toolCardPresentation ? message.toolCardPresentation->card : QJsonObject{};
  // The studio/ prefix belongs to the navigation stack only. Validate the
  // card against the authenticated room used by the workstation projection.
  presentation.identity = imTimelineGroup(message, studioMode_ ? studio_->selected() : peer, owner).value_or(QString());
  imToolCardPresentationById_.insert(message.id, presentation);
  return presentation.card;
}

void MainWindow::reconcileImToolGroups(const QList<RemoteIMMessage> &messages) {
  const QString owner = app_.chatState().ownerUserId();
  const QString peer = displayedPeer();
  if (renderedPeerId_ != peer) return;
  if (imToolCardPresentationOwner_ != owner || imToolCardPresentationPeer_ != peer) {
    imToolCardPresentationById_.clear();
    imToolCardPresentationOwner_ = owner;
    imToolCardPresentationPeer_ = peer;
  }
  struct Run {
    QString identity;
    QStringList members;
    QStringList states;
    QStringList tools;
    bool deliveryFailed = false;
  };
  QList<Run> runs;
  Run run;
  const auto finishRun = [&] {
    if (!run.members.isEmpty()) runs.append(run);
    run = {};
  };
  QSet<QString> presentCards;
  for (const RemoteIMMessage &message : messages) {
    if (message.hasToolCard) presentCards.insert(message.id);
    if (!message.hasToolCard) {
      finishRun();
      continue;
    }
    const QJsonObject card = cachedImToolCardData(message);
    const auto found = imToolCardPresentationById_.constFind(message.id);
    if (found == imToolCardPresentationById_.cend() || found->identity.isEmpty()) {
      finishRun();
      continue;
    }
    if (!run.members.isEmpty() && run.identity != found->identity) finishRun();
    if (run.members.isEmpty()) run.identity = found->identity;
    run.members.append(message.id);
    run.deliveryFailed |= message.direction == RemoteIMMessageDirection::Outgoing &&
                          message.status == RemoteIMMessageStatus::Failed;
    QString phase = card.value(QStringLiteral("phase")).toString();
    run.states.append(phase == QStringLiteral("failed") ? QStringLiteral("error") : phase);
    const QString type = card.value(QStringLiteral("toolType")).toString();
    QString tool = type == QStringLiteral("commandExecution")
        ? QStringLiteral("exec_command")
        : card.value(QStringLiteral("item")).toObject().value(QStringLiteral("tool")).toString();
    run.tools.append(tool.isEmpty() ? type : tool);
  }
  finishRun();
  for (auto it = imToolCardPresentationById_.begin(); it != imToolCardPresentationById_.end();) {
    if (!presentCards.contains(it.key())) it = imToolCardPresentationById_.erase(it);
    else ++it;
  }

  const auto previousGroups = imToolGroups_;
  const auto previousMembership = imToolGroupByMessageId_;
  imToolGroups_.clear();
  imToolGroupByMessageId_.clear();
  QSet<AgentToolGroupWidget *> retainedHeaders;
  QSet<QString> activeMemoryMembers;
  for (const Run &value : runs) {
    ImToolGroup group;
    group.key = QString::fromUtf8(QJsonDocument(QJsonArray{
        owner, peer, value.identity, value.members.first()})
        .toJson(QJsonDocument::Compact));
    group.members = value.members;
    ImToolGroupDisclosure disclosure = imToolGroupDisclosureByKey_.value(group.key);
    for (const QString &id : group.members) {
      const QString member = imToolGroupMemberKey(owner, peer, id);
      activeMemoryMembers.insert(member);
      const QString priorKey = imToolGroupKeyByMember_.value(member);
      const auto prior = imToolGroupDisclosureByKey_.constFind(priorKey);
      if (prior != imToolGroupDisclosureByKey_.cend() && prior->revision > disclosure.revision)
        disclosure = prior.value();
      if (messageRowById_.contains(id)) group.renderedMembers.append(id);
    }
    imToolGroupDisclosureByKey_.insert(group.key, disclosure);
    for (const QString &id : group.members) {
      imToolGroupByMessageId_.insert(id, group.key);
      imToolGroupKeyByMember_.insert(imToolGroupMemberKey(owner, peer, id), group.key);
    }
    if (!group.renderedMembers.isEmpty()) {
      auto previous = previousGroups.constFind(group.key);
      if (previous != previousGroups.cend()) group.header = previous->header;
      // A prepended page may move the logical anchor and the first rendered
      // member. Reparent the existing header; never reparent or rebuild cards.
      if (!group.header) {
        for (const QString &id : group.members) {
          previous = previousGroups.constFind(previousMembership.value(id));
          if (previous != previousGroups.cend() && previous->header &&
              !retainedHeaders.contains(previous->header.data())) {
            group.header = previous->header;
            break;
          }
        }
      }
      QWidget *row = messageRowById_.value(group.renderedMembers.first());
      if (!group.header) {
        group.header = new AgentToolGroupWidget(group.key, row);
        group.header->setObjectName(QStringLiteral("remoteImToolGroup"));
        group.header->disclosureButton()->setObjectName(QStringLiteral("remoteImToolGroupSummary"));
        const QPointer<AgentToolGroupWidget> header = group.header;
        connect(group.header->disclosureButton(), &QPushButton::clicked, this,
                [this, owner, peer, header] {
          if (!header || app_.chatState().ownerUserId() != owner ||
              displayedPeer() != peer || renderedPeerId_ != peer)
            return;
          setImToolGroupExpanded(header->property("toolGroupKey").toString(), header->isExpanded());
        });
      }
      retainedHeaders.insert(group.header.data());
      group.header->setProperty("toolGroupKey", group.key);
      QString title = agentToolGroupTitle(value.states, value.tools, AgentToolOrigin::External);
      // Execution completion is distinct from message delivery. Keep an outer
      // send failure visible even while its original receipt row is folded.
      if (value.deliveryFailed) title += QStringLiteral(" · 发送失败");
      group.header->setTitle(title);
    }
    imToolGroups_.insert(group.key, group);
  }
  for (const ImToolGroup &previous : previousGroups) {
    if (!previous.header || retainedHeaders.contains(previous.header.data())) continue;
    if (QWidget *parent = previous.header->parentWidget())
      if (parent->layout()) parent->layout()->removeWidget(previous.header);
    previous.header->hide();
    previous.header->deleteLater();
  }
  // Match the existing per-card preference bound. Active groups/members are
  // retained first; background disclosure preferences may age out of memory.
  while (imToolGroupDisclosureByKey_.size() > 4096) {
    auto it = imToolGroupDisclosureByKey_.begin();
    while (it != imToolGroupDisclosureByKey_.end() && imToolGroups_.contains(it.key())) ++it;
    if (it == imToolGroupDisclosureByKey_.end()) break;
    imToolGroupDisclosureByKey_.erase(it);
  }
  while (imToolGroupKeyByMember_.size() > 8192) {
    auto it = imToolGroupKeyByMember_.begin();
    while (it != imToolGroupKeyByMember_.end() && activeMemoryMembers.contains(it.key())) ++it;
    if (it == imToolGroupKeyByMember_.end()) break;
    imToolGroupKeyByMember_.erase(it);
  }
  applyImToolGroupVisibility();
}

void MainWindow::applyImToolGroupVisibility() {
  for (const QString &id : renderedMessageIds_) {
    auto *row = dynamic_cast<ConversationMessageView *>(messageRowById_.value(id));
    if (!row || !row->findChild<RemoteIMToolCardWidget *>()) continue;
    const auto group = imToolGroups_.constFind(imToolGroupByMessageId_.value(id));
    const bool grouped = group != imToolGroups_.cend();
    const bool expanded = grouped && imToolGroupDisclosureByKey_.value(group->key).expanded;
    const bool first = grouped && !group->renderedMembers.isEmpty() && group->renderedMembers.first() == id;
    row->setVisible(row->presentToolGroup(first ? group->header.data() : nullptr,
                                         grouped ? group->members.size() : 0, expanded));
  }
}

void MainWindow::setImToolGroupExpanded(const QString &key, bool expanded) {
  auto found = imToolGroups_.constFind(key);
  if (found == imToolGroups_.cend()) return;
  const QString owner = app_.chatState().ownerUserId();
  const QString peer = displayedPeer();
  if (peer != renderedPeerId_) return;
  const QStringList members = found->members;
  const QPointer<AgentToolGroupWidget> header = found->header;
  QWidget *viewport = messageScroll_ ? messageScroll_->viewport() : nullptr;
  const int headerY = header && viewport ? header->mapTo(viewport, QPoint()).y() : 0;
  imToolGroupDisclosureByKey_[key] = {expanded, ++imToolGroupDisclosureRevision_};
  // Expansion uses original in-memory IDs without advancing the history cursor.
  if (expanded && !members.isEmpty() && found->renderedMembers.size() != members.size()) {
    ensureMessageRendered(members.first());
    // A group in the middle of the window can have holes as well. Populate
    // those IDs through the normal ordered insert so existing rows survive.
    applyIncrementalMessageUpdate(displayedMessages(peer));
  }
  applyImToolGroupVisibility();
  updateMessageBubbleWidths();
  if (header && viewport) QTimer::singleShot(0, this, [this, owner, peer, header, headerY] {
    if (!header || app_.chatState().ownerUserId() != owner ||
        displayedPeer() != peer || renderedPeerId_ != peer)
      return;
    QScrollBar *bar = messageScroll_->verticalScrollBar();
    const int currentY = header->mapTo(messageScroll_->viewport(), QPoint()).y();
    bar->setValue(bar->value() + currentY - headerY);
  });
}

void MainWindow::expandImToolGroupForMessage(const QString &messageId) {
  const QString key = imToolGroupByMessageId_.value(messageId);
  if (!key.isEmpty() && !imToolGroupDisclosureByKey_.value(key).expanded)
    setImToolGroupExpanded(key, true);
}

// 以消息稳定标识比较新旧集合，仅替换发生变化的消息行。
// 正在阅读的滚动位置由原容器保留，不走全量重建路径。
void MainWindow::applyIncrementalMessageUpdate(
    const QList<RemoteIMMessage> &messages) {
  RemoteDiagnostics::PerformanceSpan performance("message-layout");
  const QString peerId = displayedPeer();
  QSet<QString> newIds;
  newIds.reserve(messages.size());
  for (const RemoteIMMessage &message : messages)
    newIds.insert(message.id);

  // 移除已消失的消息（如临时 UUID 被 SDK 稳定 id 采纳后旧行退场）。
  for (const QString &id : renderedMessageIds_) {
    if (newIds.contains(id))
      continue;
    if (QWidget *row = messageRowById_.take(id)) {
      messageLayout_->removeWidget(row);
      row->deleteLater();
    }
    renderedStatusById_.remove(id);
    renderedApprovalStateById_.remove(id);
  }

  // 首个仍在的旧消息在新列表中的位置：其前方的新增视为「向上翻页」，
  // 其后方的新增视为实时追加。
  int firstKeptIndex = messages.size();
  for (int i = 0; i < messages.size(); ++i) {
    if (messageRowById_.contains(messages.at(i).id)) {
      firstKeptIndex = i;
      break;
    }
  }

  QScrollBar *bar = messageScroll_->verticalScrollBar();
  const int oldMax = bar->maximum();
  const int oldValue = bar->value();
  const bool wasNearBottom = !earlierMessagesPending_ && oldValue >= oldMax - 60;

  bool prepended = false;
  bool appended = false;
  QStringList appendedApprovalIds;
  constexpr int kLayoutBase = 0;
  QStringList resultIds;
  resultIds.reserve(messages.size());
  QString activeRun;
  bool expandedRun = false;
  int mounted = 0;
  for (int i = 0; i < messages.size(); ++i) {
    const RemoteIMMessage &message = messages.at(i);
    QString identity;
    if (message.hasToolCard) {
      cachedImToolCardData(message);
      identity = imToolCardPresentationById_.value(message.id).identity;
    }
    if (identity != activeRun) {
      activeRun = identity;
      mounted = 0;
      expandedRun = false;
    }
    if (!identity.isEmpty()) {
      const auto previous = imToolGroupByMessageId_.value(message.id);
      expandedRun |= imToolGroupDisclosureByKey_.value(previous).expanded;
    }
    if (QWidget *existing = messageRowById_.value(message.id)) {
      if (!identity.isEmpty()) ++mounted;
      resultIds.append(message.id);
      setMessageRowDivider(existing, i > 0);
      // 工具增量只更新原卡片；保留展开状态、选择和滚动，不重建消息行。
      if (message.hasToolCard) {
        if (auto *card = existing->findChild<RemoteIMToolCardWidget *>()) {
          // A timer refresh must not replace a private response with the public summary.
          if (!card->property("studioRead").isValid()) card->setPreparedCard(message.toolCardPresentation);
          continue;
        }
      }
      const ApprovalDisplayState approvalState = approvalDisplayState(message);
      if ((studioMode_ && studioRenderedText_.value(message.id) != message.text) ||
          renderedStatusById_.value(message.id) != message.status ||
          renderedApprovalStateById_.value(message.id) != approvalState) {
        // 状态徽标在气泡内部：原位替换单个气泡，代价 O(1)。
        const int layoutIndex = messageLayout_->indexOf(existing);
        QWidget *fresh = createMessageBubble(message);
        setMessageRowDivider(fresh, i > 0);
        messageLayout_->removeWidget(existing);
        existing->deleteLater();
        messageLayout_->insertWidget(layoutIndex, fresh);
        messageRowById_.insert(message.id, fresh);
        renderedStatusById_.insert(message.id, message.status);
        renderedApprovalStateById_.insert(message.id, approvalState);
      }
      continue;
    }
    // 渲染窗口之外的更早消息（DB 翻页进来的整页都落在窗口上方）：不由增量
    // 路径建行——那是「加载更早」按钮和 ensureMessageRendered 的职责。
    // 注意只在「确有已渲染行」时才跳过：一条行都没有（比如临时 id 被 SDK id
    // 采纳、旧行刚退场）时 firstKeptIndex == size，这时必须走下面的建行，
    // 否则消息列表会被清空。
    if (firstKeptIndex < messages.size() && i < firstKeptIndex)
      continue;
    if (!identity.isEmpty()) {
      // A streaming run reuses its mounted header. Keep the same six-card
      // warm budget as initial entry and retain already opened detail widgets.
      if (!expandedRun && mounted && (mounted >= 6 || deferredToolMember(message.id))) continue;
      ++mounted;
    }
    // i 是完整历史中的下标，不能直接当布局下标。长会话只渲染尾部窗口，
    // 此时 i 可能远大于当前布局数量，QBoxLayout 会把控件追加到末尾弹簧后面。
    // 使用已经确认保留/新增的渲染行数，始终把新消息插在活动状态与弹簧之前。
    const int layoutIndex = kLayoutBase + resultIds.size();
    resultIds.append(message.id);
    QWidget *row = createMessageBubble(message);
    setMessageRowDivider(row, i > 0);
    messageLayout_->insertWidget(layoutIndex, row);
    messageRowById_.insert(message.id, row);
    renderedStatusById_.insert(message.id, message.status);
    renderedApprovalStateById_.insert(message.id,
                                      approvalDisplayState(message));
    if (message.hasApprovalRequest && message.approvalRequest.isValid()) {
      appendedApprovalIds.append(message.id);
      qInfo().noquote() << QStringLiteral(
                               "[approval-ui] card-inserted id=%1 peer=%2 "
                               "path=incremental near_bottom=%3 scroll=%4/%5")
                               .arg(message.id,
                                    displayedPeer(),
                                    wasNearBottom ? QStringLiteral("true")
                                                  : QStringLiteral("false"))
                               .arg(oldValue)
                               .arg(oldMax);
    }
    if (i < firstKeptIndex)
      prepended = true;
    else
      appended = true;
  }
  renderedMessageIds_ = resultIds;
  reconcileImToolGroups(messages);
  // 活动状态不是历史消息，它永远属于当前这一轮。实时追加消息时按消息索引插入，
  // 会把既有状态行挤到新消息前面；增量更新结束后把它重新锚定到末尾弹簧之前。
  if (activityBubble_) {
    messageLayout_->removeWidget(activityBubble_);
    messageLayout_->insertWidget(qMax(0, messageLayout_->count() - 1),
                                 activityBubble_);
  }

  QTimer::singleShot(
      0, this,
      [this, peerId, prepended, appended, wasNearBottom, oldMax, oldValue,
       appendedApprovalIds] {
        if (renderedPeerId_ != peerId ||
            displayedPeer() != peerId)
          return;
        updateMessageBubbleWidths();
        // A local history callback can prepend data to ChatState without
        // adding rows below firstKeptIndex. Resume entry presentation even if
        // that callback did not append a live row or change the scroll range.
        scheduleMessageWindowFill();
        QScrollBar *bar = messageScroll_->verticalScrollBar();
        QObject::disconnect(messageScrollToBottomConn_);
        if (prepended) {
          // 向上翻页：锚定原可视位置（新内容顶入的高度差补偿到滚动值）。
          messageScrollToBottomConn_ =
              connect(bar, &QAbstractSlider::rangeChanged, this,
                      [this, peerId, bar, oldMax, oldValue](int, int max) {
                        if (renderedPeerId_ != peerId ||
                            displayedPeer() != peerId) {
                          QObject::disconnect(messageScrollToBottomConn_);
                          return;
                        }
                        bar->setValue(oldValue + (max - oldMax));
                        QObject::disconnect(messageScrollToBottomConn_);
                      });
          bar->setValue(oldValue + (bar->maximum() - oldMax));
          return;
        }
        if (appended && wasNearBottom) {
          scrollMessagesToBottom();
        }
        QTimer::singleShot(0, this, [this, peerId, appendedApprovalIds] {
          if (renderedPeerId_ != peerId ||
              displayedPeer() != peerId)
            return;
          QWidget *viewport =
              messageScroll_ ? messageScroll_->viewport() : nullptr;
          for (const QString &messageId : appendedApprovalIds) {
            QWidget *row = messageRowById_.value(messageId);
            if (!row || !viewport)
              continue;
            const QRect rowRect(row->mapTo(viewport, QPoint(0, 0)),
                                row->size());
            const bool intersectsViewport =
                viewport->rect().intersects(rowRect);
            qInfo().noquote()
                << QStringLiteral("[approval-ui] card-visibility id=%1 peer=%2 "
                                  "visible=%3 scroll=%4/%5")
                       .arg(messageId, displayedPeer(),
                            intersectsViewport ? QStringLiteral("true")
                                               : QStringLiteral("false"))
                       .arg(messageScroll_->verticalScrollBar()->value())
                       .arg(messageScroll_->verticalScrollBar()->maximum());
          }
        });
      });
}

// 接近已加载历史顶部时主动补齐阅读缓冲；不增加首屏同步创建的6条消息。
// 自动预取每个手势最多3批，逐次从权威状态取ID，单轮最多创建6行并留出布局时间。
void MainWindow::cancelEarlierMessages() {
    if (earlierMessagesCanceled_) earlierMessagesCanceled_->store(true);
    earlierMessagesCanceled_.reset();
    ++earlierMessagesGeneration_;
    ++earlierAnchorGeneration_;
    QObject::disconnect(earlierAnchorConnection_);
    earlierAnchorConnection_ = {};
    earlierMessagesPending_ = false;
}

void MainWindow::requestEarlierMessages() {
    if (!messageScroll_ || earlierMessagesPending_ || renderedPeerId_.isEmpty() ||
        renderedPeerId_ != displayedPeer())
        return;
    const auto* bar = messageScroll_->verticalScrollBar();
    if (bar->isSliderDown() || bar->value() > qMax(UiZoom::s(160), bar->pageStep())) return;
    const bool hasMemory = imWindowHead(displayedMessages(renderedPeerId_)) > 0;
    if (!hasMemory && !app_.hasEarlierMessages(renderedPeerId_)) return;
    earlierMessagesPending_ = true;
    earlierMessagesCanceled_ = std::make_shared<std::atomic_bool>(false);
    const QString peer = renderedPeerId_;
    const quint64 generation = ++earlierMessagesGeneration_;
    QTimer::singleShot(0, this, [this, peer, generation] { continueEarlierMessages(peer, generation, 0, {}); });
}

void MainWindow::continueEarlierMessages(const QString& peer, quint64 generation, int pages, const QString& targetId) {
    if (generation != earlierMessagesGeneration_ || peer != renderedPeerId_ ||
        peer != displayedPeer())
        return;
    const auto finish = [this] { earlierMessagesPending_ = false; };
    auto messages = displayedMessages(peer);
    const int head = imWindowHead(messages);
    QString target = targetId;
    if (target.isEmpty()) {
        if (pages >= 3) {
            finish();
            return;
        }
        if (head == 0 && !studioMode_ && app_.hasEarlierMessages(peer)) {
            const QPointer<MainWindow> self(this);
            app_.loadEarlierMessages(
                peer,
                [self, peer, generation, pages](int loaded, const QString& error) {
                    if (!self || self->earlierMessagesGeneration_ != generation || self->renderedPeerId_ != peer)
                        return;
                    if (loaded <= 0 || !error.isEmpty()) {
                        self->earlierMessagesPending_ = false;
                        if (!error.isEmpty() && error != "canceled" && error != "history_busy")
                            self->showToast(QStringLiteral("历史消息暂未加载，继续滚动可重试"), 15, 1600);
                        return;
                    }
                    self->continueEarlierMessages(peer, generation, pages, {});
                },
                earlierMessagesCanceled_);
            return;
        }
        if (head <= 0 || messages.isEmpty()) {
            finish();
            return;
        }
        target = messages.at(imPageStart(messages, head, kMessageRenderWindow)).id;
        ++pages;
    }
    int wanted = -1;
    for (int i = 0; i < messages.size(); ++i)
        if (messages.at(i).id == target) {
            wanted = i;
            break;
        }
    if (wanted < 0) {
        finish();
        return;
    }  // 历史已清空/移除，不回灌旧快照。
    if (head > wanted) {
        prependRenderWindow(messages, qMax(wanted, imPageStart(messages, head, 6)), true);
        QTimer::singleShot(16, this, [this, peer, generation, pages, target] {
            continueEarlierMessages(peer, generation, pages, target);
        });
        return;
    }
    const auto* bar = messageScroll_->verticalScrollBar();
    if (bar->value() > qMax(UiZoom::s(160), bar->pageStep())) {
        finish();
        return;
    }
    QTimer::singleShot(16, this,
                       [this, peer, generation, pages] { continueEarlierMessages(peer, generation, pages, {}); });
}

void MainWindow::updateActivityBubble() {
  const QString peerId = displayedPeer();
  const RemoteIMActivitySignal activity = app_.activityForPeer(peerId);
  const bool hasActivity = !activity.activityId.isEmpty();
  if (renderedEmptyView_) {
    if (hasActivity)
      rebuildMessageList(peerId, displayedMessages(peerId));
    return;
  }
  if (activityBubble_) {
    messageLayout_->removeWidget(activityBubble_);
    activityBubble_->deleteLater();
    activityBubble_ = nullptr;
  }
  if (!hasActivity) {
    if (displayedMessages(peerId).isEmpty()) {
      rebuildMessageList(peerId, {});
    }
    return;
  }

  const bool wasNearBottom = !earlierMessagesPending_ && messageScroll_->verticalScrollBar()->maximum() -
                                 messageScroll_->verticalScrollBar()->value() <=
                             UiZoom::s(40);
  auto *row = new QWidget(messageContainer_);
  row->setObjectName(QStringLiteral("remoteImActivityRow"));
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  if (activity.kind == RemoteIMActivityKind::HumanTyping) {
    layout->addWidget(new RemoteIMTypingBubble(row));
  } else {
    QString title;
    switch (activity.kind) {
    case RemoteIMActivityKind::MachineThinking:
      title = QStringLiteral("思考中");
      break;
    case RemoteIMActivityKind::MachineTool:
      title = QStringLiteral("正在使用工具");
      break;
    case RemoteIMActivityKind::MachineWaiting:
      title = QStringLiteral("等待确认");
      break;
    case RemoteIMActivityKind::MachineWorking:
      title = QStringLiteral("正在执行");
      break;
    case RemoteIMActivityKind::HumanTyping:
      break;
    }
    auto *line = new ConversationActivityLine(activity.startedAtMs, activity.taskStartedAtMs, title, row);
    line->setObjectName(QStringLiteral("remoteImActivityBubble"));
    line->setFixedSize(UiZoom::s(300), UiZoom::s(38));
    layout->addWidget(line);
  }
  layout->addStretch(1);
  activityBubble_ = row;
  const int insertion = qMax(0, messageLayout_->count() - 1);
  messageLayout_->insertWidget(insertion, row);
  if (wasNearBottom)
    scrollMessagesToBottom();
}

void MainWindow::scrollMessagesToBottom() {
  cancelEarlierMessages(); // 新发送/主动回到底部优先，不由旧历史锚点拉回。
  // 宽度、正文换行和六行批次会连续改变范围，第一次变化并不代表布局结束。
  // 跟随到底部直到用户定位离开，避免后续批次把尾部消息逐帧推下视口。
  QScrollBar* bar = messageScroll_->verticalScrollBar();
  followingMessageBottom_ = true;
  QObject::disconnect(messageScrollToBottomConn_);
  messageScrollToBottomConn_ = connect(bar, &QAbstractSlider::rangeChanged, this, [this, bar](int, int max) {
    if (!followingMessageBottom_) return;
    adjustingMessageBottom_ = true;
    bar->setValue(max);
    adjustingMessageBottom_ = false;
  });
  adjustingMessageBottom_ = true;
  bar->setValue(bar->maximum());
  adjustingMessageBottom_ = false;
}

void MainWindow::openCreateGroupDialog() {
  for (const RemoteIMGroup& group : app_.groups()) {
    if (!group.pendingActivation) continue;
    const bool open = AppMessageDialog::confirm(
        this, QStringLiteral("继续已创建的群聊"),
        QStringLiteral("群“%1”已经创建，但激活消息未送达。请先打开它发送一条文字，不要重复建群。")
            .arg(group.name),
        QStringLiteral("打开群聊"), false);
    if (open) openGroupConversation(group.groupId);
    return;
  }
  const QList<RemoteIMContact> friends = acceptedContacts();
  QDialog dialog(this);
  dialog.setObjectName(QStringLiteral("createGroupDialog"));
  dialog.setProperty("maichatPopupSurface", true);
  dialog.setProperty("maichatPopupRole", QStringLiteral("dialog"));
  UiZoom::setStyle(&dialog, QString());
  dialog.setWindowTitle(QStringLiteral("发起群聊"));
  dialog.resize(UiZoom::s(410), UiZoom::s(500));
  auto *layout = new QVBoxLayout(&dialog);
  layout->setContentsMargins(UiZoom::s(22), UiZoom::s(20),
                             UiZoom::s(22), UiZoom::s(20));
  layout->setSpacing(UiZoom::s(11));
  auto *heading = new QLabel(QStringLiteral("群聊名称"), &dialog);
  layout->addWidget(heading);
  auto *name = new QLineEdit(&dialog);
  name->setObjectName(QStringLiteral("groupNameInput"));
  name->setPlaceholderText(QStringLiteral("给群聊起个名字"));
  name->setMaxLength(30);
  layout->addWidget(name);
  layout->addWidget(new QLabel(QStringLiteral("选择好友（最多 19 位）"), &dialog));
  auto *members = new QListWidget(&dialog);
  members->setObjectName(QStringLiteral("groupMemberPicker"));
  members->setSelectionMode(QAbstractItemView::NoSelection);
  for (const RemoteIMContact& friendContact : friends) {
    auto *item = new QListWidgetItem(
        friendContact.displayName.isEmpty() ? friendContact.userId : friendContact.displayName,
        members);
    item->setData(Qt::UserRole, friendContact.userId);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Unchecked);
  }
  layout->addWidget(members, 1);
  if (friends.isEmpty()) {
    auto *empty = new QLabel(QStringLiteral("还没有可邀请的好友，请先添加朋友。"), &dialog);
    UiPalette::setStyleSheet(empty, QStringLiteral("color:#737373;"));
    layout->addWidget(empty);
  }
  auto *status = new QLabel(&dialog);
  status->setObjectName(QStringLiteral("groupCreateStatus"));
  status->setWordWrap(true);
  UiPalette::setStyleSheet(status, QStringLiteral("color:#c62828;"));
  status->hide();
  layout->addWidget(status);
  auto *buttons = new QHBoxLayout();
  auto *cancel = new QPushButton(QStringLiteral("取消"), &dialog);
  auto *create = new QPushButton(QStringLiteral("创建群聊"), &dialog);
  create->setObjectName(QStringLiteral("groupCreateButton"));
  create->setEnabled(false);
  buttons->addStretch(1);
  buttons->addWidget(cancel);
  buttons->addWidget(create);
  layout->addLayout(buttons);
  connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  auto updateCreate = [name, members, create] {
    int selected = 0;
    for (int row = 0; row < members->count(); ++row)
      if (members->item(row)->checkState() == Qt::Checked) ++selected;
    create->setEnabled(!name->text().trimmed().isEmpty() &&
                       name->text().trimmed().toUtf8().size() <= 100 &&
                       selected >= 1 && selected <= 19);
  };
  connect(name, &QLineEdit::textChanged, &dialog, updateCreate);
  connect(members, &QListWidget::itemChanged, &dialog, updateCreate);
  QString createdGroupId;
  connect(create, &QPushButton::clicked, &dialog,
          [this, &dialog, name, members, create, status, &createdGroupId] {
    QStringList ids;
    for (int row = 0; row < members->count(); ++row) {
      const auto *item = members->item(row);
      if (item->checkState() == Qt::Checked) ids.append(item->data(Qt::UserRole).toString());
    }
    if (ids.isEmpty()) return;
    create->setEnabled(false);
    create->setText(QStringLiteral("创建中…"));
    status->hide();
    QPointer<QDialog> guard(&dialog);
    app_.createGroup(name->text(), ids,
        [guard, create, status, &createdGroupId](bool ok, const QString& error,
                                                 const RemoteIMGroup& group) {
      if (!guard) return;
      if (ok) {
        createdGroupId = group.groupId;
        guard->accept();
        return;
      }
      create->setText(QStringLiteral("创建群聊"));
      status->setText(error.isEmpty() ? QStringLiteral("创建失败，请稍后再试") : error);
      status->show();
      if (!group.groupId.isEmpty()) {
        createdGroupId = group.groupId;
        create->setEnabled(false);
      } else {
        create->setEnabled(true);
      }
    });
  });
  if (dialog.exec() == QDialog::Accepted && !createdGroupId.isEmpty())
    openGroupConversation(createdGroupId);
}

void MainWindow::openAddContactDialog() {
  AddContactDialog dialog(this);
  QPointer<AddContactDialog> target(&dialog);
  if (friendQrProvider_) {
    friendQrProvider_([target](const QString& userId, const QByteArray& png,
                               const QString& error) {
      if (target) target->setOwnQr(userId, png, error);
    });
  }
  if (dialog.exec() != QDialog::Accepted)
    return;
  const QString userId = dialog.userId();
  if (userId.isEmpty())
    return;
  app_.requestFriend(userId, userId);
}

void MainWindow::openFriendRequestsDialog() {
  auto* dialog = new QDialog(this);
  dialog->setObjectName(QStringLiteral("friendRequestsDialog"));
  dialog->setProperty("maichatPopupSurface", true);
  dialog->setProperty("maichatPopupRole", QStringLiteral("dialog"));
  UiZoom::setStyle(dialog, QString());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(QStringLiteral("好友申请"));
  dialog->resize(UiZoom::s(500), UiZoom::s(420));
  auto* layout = new QVBoxLayout(dialog);
  auto* status = new QLabel(QStringLiteral("正在获取好友申请…"), dialog);
  layout->addWidget(status);
  auto* scroll = new QScrollArea(dialog);
  scroll->setWidgetResizable(true);
  auto* content = new QWidget(scroll);
  auto* rows = new QVBoxLayout(content);
  rows->setAlignment(Qt::AlignTop);
  scroll->setWidget(content);
  layout->addWidget(scroll);
  QPointer<QDialog> target(dialog);
  QPointer<MainWindow> self(this);
  app_.friendRequests([self, target, rows, status](bool ok, const QString& error,
                                                   const QList<RemoteIMFriendRequest>& requests) {
    if (!self || !target) return;
    if (!ok || requests.isEmpty()) {
      status->setText(ok ? QStringLiteral("暂无待处理的好友申请") :
                           (error.isEmpty() ? QStringLiteral("获取好友申请失败") : error));
      return;
    }
    status->setWordWrap(true);
    status->setText(QStringLiteral("成为好友后可以互发消息。创作中心和连接器会话仅限本人访问。"));
    for (const RemoteIMFriendRequest& request : requests) {
      auto* row = new QFrame(target);
      auto* rowLayout = new QHBoxLayout(row);
      auto* description = new QLabel(
          QStringLiteral("%1\n%2").arg(request.displayName,
                                       request.message.isEmpty() ?
                                           QStringLiteral("请求添加你为好友") : request.message), row);
      description->setWordWrap(true);
      rowLayout->addWidget(description, 1);
      auto* refuse = new QPushButton(QStringLiteral("拒绝"), row);
      auto* accept = new QPushButton(QStringLiteral("同意"), row);
      rowLayout->addWidget(refuse);
      rowLayout->addWidget(accept);
      auto decide = [self, target, row, request](bool allow) {
        if (!self || !target) return;
        self->app_.decideFriendRequest(request.userId, allow,
                                       [self, target, row](bool success, const QString& error) {
          if (!self || !target) return;
          if (success) row->hide();
          else AppMessageDialog::show(self.data(), AppMessageDialog::Kind::Warning,
                                      QStringLiteral("好友申请"), error);
        });
      };
      connect(refuse, &QPushButton::clicked, row, [decide] { decide(false); });
      connect(accept, &QPushButton::clicked, row, [decide] { decide(true); });
      rows->addWidget(row);
    }
  });
  dialog->show();
}

bool MainWindow::handleComposerPaste() {
  return insertComposerMimeData(QApplication::clipboard()->mimeData());
}

bool MainWindow::insertComposerMimeData(const QMimeData *mime) {
  if (displayedPeer().isEmpty())
    return false;
  if (!mime)
    return false;

  // 1) 本地文件（资源管理器复制或直接拖进来的）：内联插入到输入框。
  if (mime->hasUrls()) {
    QStringList files;
    for (const QUrl &url : mime->urls()) {
      if (!url.isLocalFile())
        continue;
      const QString path = url.toLocalFile();
      if (QFileInfo(path).isFile())
        files << path;
    }
    if (!files.isEmpty()) {
      for (const QString &path : files) {
        // 视频仍优先；普通图片识别按内容、尺寸和预算检查，实际显示再由
        // 同一核心完整解码。其余附件保留为文件卡，不以首帧可解码代替图片类型。
        if (isSupportedVideoFile(path)) {
          insertComposerVideo(path);
        } else if (desktopInspectRasterFile(path).error_code == 0) {
          insertComposerImageFile(path);
        } else {
          insertComposerFile(path);
        }
      }
      return true;
    }
  }

  // 2) 图像数据（截图工具、复制的图片，没有对应磁盘文件）：内联插入到输入框。
  if (mime->hasImage()) {
    const QImage image = qvariant_cast<QImage>(mime->imageData());
    if (!image.isNull()) {
      insertComposerImage(image);
      return true;
    }
  }
  return false; // 交给 QTextEdit 默认处理（插入文本）
}

void MainWindow::insertComposerImage(const QImage &image) {
  // 原图存临时 PNG（发送用原图）；内联显示时按最大宽度缩放，资源名即文件路径，
  // Composer 资源加载器从磁盘解码，发送时仍从此路径取原图。
  const QString dir =
      QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
          .filePath(QStringLiteral("maichat-paste"));
  QDir().mkpath(dir);
  const QString path = QDir(dir).filePath(
      QStringLiteral("paste-%1.png").arg(QDateTime::currentMSecsSinceEpoch()));
  if (!image.save(path, "PNG"))
    return;

  QTextImageFormat fmt;
  fmt.setName(path);
  int w = image.width();
  int h = image.height();
  constexpr int kMaxWidth = 240;
  if (w > kMaxWidth && w > 0) {
    h = h * kMaxWidth / w;
    w = kMaxWidth;
  }
  fmt.setWidth(w);
  fmt.setHeight(h);
  QTextCursor cursor = messageEditor_->textCursor();
  cursor.insertImage(fmt);
  messageEditor_->setTextCursor(cursor);
  messageEditor_->setFocus();
  updateComposerState();
}

void MainWindow::insertComposerImageFile(const QString &localPath) {
  // 原路径保持附件身份；ComposerTextEdit 的资源加载器统一解出 RGBA，
  // 草稿恢复同样经过该入口，不让 QTextDocument 按路径再次隐式调用 Qt 解码。
  const MaiImageInfo info = desktopInspectRasterFile(localPath);
  const QSize size(info.display_width, info.display_height);
  if (info.error_code != 0 || size.isEmpty()) {
    insertComposerFile(localPath);
    return;
  }

  QTextImageFormat fmt;
  fmt.setName(localPath);
  int w = size.width();
  int h = size.height();
  constexpr int kMaxWidth = 240;
  if (w > kMaxWidth && w > 0) {
    h = h * kMaxWidth / w;
    w = kMaxWidth;
  }
  fmt.setWidth(w);
  fmt.setHeight(h);
  QTextCursor cursor = messageEditor_->textCursor();
  cursor.insertImage(fmt);
  messageEditor_->setTextCursor(cursor);
  messageEditor_->setFocus();
  updateComposerState();
}

void MainWindow::insertComposerFile(const QString &localPath) {
  // 文件在输入框里用一枚「文件卡」缩略图表示（📄 文件名），资源名带
  // pending-file:// 前缀， 发送时据此识别为文件（区别于图片路径）。
  insertComposerChip(localPath, QStringLiteral("📄"), kComposerFilePrefix);
}

void MainWindow::insertComposerVideo(const QString &localPath) {
  // 视频同理，只是前缀换成 pending-video://，发送时走 IM
  // 的视频消息而不是文件消息。
  insertComposerChip(localPath, QStringLiteral("🎬"), kComposerVideoPrefix);
}

void MainWindow::insertComposerChip(const QString &localPath,
                                    const QString &icon,
                                    const QString &resourcePrefix) {
  QString shown = QFileInfo(localPath).fileName();
  if (shown.size() > 22)
    shown = shown.left(19) + QStringLiteral("…");
  const QString label = icon + QStringLiteral(" ") + shown;

  const QFontMetrics fm(messageEditor_->font());
  const int chipW = fm.horizontalAdvance(label) + 22;
  const int chipH = 28;
  const qreal chipDpr = messageEditor_->devicePixelRatioF();
  QPixmap chip((QSizeF(chipW, chipH) * chipDpr).toSize());
  chip.setDevicePixelRatio(chipDpr);
  chip.fill(Qt::transparent);
  {
    QPainter p(&chip);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(messageEditor_->font());
    p.setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#dedede")))));
    p.setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f5f5f5"))));
    p.drawRoundedRect(QRectF(0.5, 0.5, chipW - 1.0, chipH - 1.0), 6, 6);
    p.setPen(UiPalette::resolveColor(QColor(QStringLiteral("#171717"))));
    p.drawText(QRectF(11, 0, chipW - 14.0, chipH),
               Qt::AlignVCenter | Qt::AlignLeft, label);
  }

  const QString resourceName = resourcePrefix + localPath;
  messageEditor_->document()->addResource(QTextDocument::ImageResource,
                                          QUrl(resourceName), chip);
  QTextImageFormat fmt;
  fmt.setName(resourceName);
  fmt.setWidth(chipW);
  fmt.setHeight(chipH);
  QTextCursor cursor = messageEditor_->textCursor();
  cursor.insertImage(fmt);
  messageEditor_->setTextCursor(cursor);
  messageEditor_->setFocus();
  updateComposerState();
}

bool MainWindow::composerHasAttachments() const {
  // 内联的图片/文件在纯文本里表现为对象替换符（U+FFFC）。
  return messageEditor_ &&
         messageEditor_->toPlainText().contains(QChar(0xFFFC));
}

QList<MainWindow::ComposerAttachment>
MainWindow::collectComposerAttachments() const {
  QList<ComposerAttachment> attachments;
  if (!messageEditor_)
    return attachments;
  const QTextDocument *doc = messageEditor_->document();
  // 按文档顺序取出所有内联对象（图片/文件）。
  for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
      const QTextFragment frag = it.fragment();
      // Qt can keep the preceding chip's format after clearing the document.
      // Only an actual inline object represents a pending attachment.
      if (!frag.isValid() || !frag.charFormat().isImageFormat() || !frag.text().contains(QChar(0xfffc)))
        continue;
      const QString name = frag.charFormat().toImageFormat().name();
      const int position = frag.position();
      if (name.startsWith(kComposerFilePrefix)) {
        attachments.append(
            ComposerAttachment{ComposerAttachment::Kind::File,
                               name.mid(kComposerFilePrefix.size()), position});
      } else if (name.startsWith(kComposerVideoPrefix)) {
        attachments.append(ComposerAttachment{
            ComposerAttachment::Kind::Video,
            name.mid(kComposerVideoPrefix.size()), position});
      } else {
        attachments.append(ComposerAttachment{ComposerAttachment::Kind::Image,
                                              name, position});
      }
    }
  }
  return attachments;
}

bool MainWindow::composerTextPrecedesFirstAttachment(
    int firstAttachmentPosition) const {
  if (!messageEditor_ || firstAttachmentPosition <= 0)
    return false;
  QString before =
      messageEditor_->document()->toPlainText().left(firstAttachmentPosition);
  // 内联附件本身在纯文本里是一个对象替换符，不能算作「文字」。
  before.remove(QChar(0xFFFC));
  return !before.trimmed().isEmpty();
}

bool MainWindow::openVideoWindow(const QString& path, const QStringList& playlist,
                                 int64_t startPositionUs) {
#if defined(MAICHAT_HAS_FFPLAY)
  if (!QFileInfo(path).isFile()) return false;
  if (auto active = MaiFfplayVideoDialog::activeDialog()) active->close();
  // 本地视频所有入口保留父对象的生命周期管理；Window 类型保留非模态独立窗口，
  // 标题栏和窗口操作由播放器统一绘制，不再叠加系统标题栏。
  // 不登记停靠状态，主窗口导航、缩放和播放器全屏都不重新分配会话区域。
  auto* dialog = new MaiFfplayVideoDialog(path, this, startPositionUs);
  dialog->setObjectName(QStringLiteral("agentVideoPlayerWindow"));
  dialog->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
  dialog->setPlaylist(playlist);
  dialog->setForwardAction([this](const QString& currentPath) {
    forwardLocalVideo(currentPath);
  });
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  const QString owner = app_.chatState().ownerUserId();
  auto* ownerGuard = new QTimer(dialog);
  ownerGuard->setInterval(500);
  connect(ownerGuard, &QTimer::timeout, dialog, [this, dialog, owner] {
    if (app_.chatState().ownerUserId() != owner) dialog->close();
  });
  ownerGuard->start();
  if (dialog->prepareAndShow()) return true;
  dialog->close();
  return false;
#else
  Q_UNUSED(path);
  Q_UNUSED(playlist);
  Q_UNUSED(startPositionUs);
  return false;
#endif
}

QDialog* MainWindow::openCloudVideo(const QString& name, std::shared_ptr<MaiCloudVod> source) {
#if defined(MAICHAT_HAS_FFPLAY)
  if (!source || !maiChatAccountIdProvider_ || maiChatAccountIdProvider_().isEmpty()) return nullptr;
  if (auto active = MaiFfplayVideoDialog::activeDialog()) active->close();
  // 播放器绘制统一标题栏，Window 类型保留非模态独立窗口；不登记到
  // videoDialog_ 或 dock，播放、拖动和全屏不改变云盘列表的布局与滚动位置。
  auto* dialog = new MaiFfplayVideoDialog(name, std::move(source), this);
  dialog->setObjectName(QStringLiteral("cloudVideoPlayer"));
  dialog->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  const QString owner = maiChatAccountIdProvider_();
  auto* guard = new QTimer(dialog);
  guard->setInterval(500);
  connect(guard, &QTimer::timeout, dialog, [this, dialog, owner] {
    if (!maiChatAccountIdProvider_ || maiChatAccountIdProvider_() != owner) dialog->close();
  });
  guard->start();
  if (dialog->prepareAndShow()) return dialog;
  dialog->close();
  return nullptr;
#else
  Q_UNUSED(name);
  Q_UNUSED(source);
  return nullptr;
#endif
}

void MainWindow::syncVideoDock() {
  if (!videoDockSlot_ || !videoDockPane_ || !videoContentSplitter_) return;
  if (!videoDialog_ || !videoDialog_->isVisible() || videoDialog_->isFullScreen()) {
    videoDockSlot_->hide();
    videoDockPane_->hide();
    return;
  }
  QWidget *area = videoContentSplitter_->parentWidget();
  if (!area) return;
  const bool vertical = area->width() < UiZoom::s(1100);
  const Qt::Orientation orientation = vertical ? Qt::Vertical : Qt::Horizontal;
  const bool orientationChanged = videoContentSplitter_->orientation() != orientation;
  const bool wasHidden = videoDockPane_->isHidden();
  if (orientationChanged) videoContentSplitter_->setOrientation(orientation);
  if (wasHidden) videoDockPane_->show();
  if (orientationChanged || wasHidden) {
    const int extent = vertical ? area->height() : area->width();
    const int maximum = vertical ? qMax(0, extent - UiZoom::s(300))
                                 : qMax(0, extent - UiZoom::s(640));
    const int initial = vertical
        ? qMin(extent / 2, qMax(0, extent - UiZoom::s(300)))
        : qMin(extent * 52 / 100, qMax(0, extent - UiZoom::s(640)));
    const int previous = vertical ? videoDockVerticalExtent_ : videoDockHorizontalExtent_;
    const int requested = previous > 0 ? qMin(previous, maximum) : initial;
    videoContentSplitter_->setSizes({requested, qMax(0, extent - requested)});
  }
  const int width = videoDockPane_->width();
#if defined(Q_OS_MAC)
  const int chromeHeight = 0;
#else
  const int chromeHeight = UiZoom::s(105);
#endif
  const int height = qMin(width * 9 / 16 + chromeHeight,
                          qMax(0, videoDockPane_->height() - UiZoom::s(8)));
  videoDockSlot_->setMinimumWidth(0);
  videoDockSlot_->setMaximumWidth(QWIDGETSIZE_MAX);
  videoDockSlot_->setFixedHeight(height);
  videoDockSlot_->show();
  if (videoDockSlot_->width() > 0 && videoDockSlot_->height() > 0)
    videoDialog_->setGeometry(QRect(videoDockSlot_->mapToGlobal(QPoint(0, 0)),
                                    videoDockSlot_->size()));
}

void MainWindow::openVideoPreview(const ConversationMessageView::VideoPlayback& playback) {
  const QString path = playback.attachment.localPath.trimmed();
  if (path.isEmpty() || !QFile::exists(path)) {
    AppMessageDialog::show(
        this, AppMessageDialog::Kind::Warning, QStringLiteral("无法播放"),
        QStringLiteral("视频尚未下载完成或本地缓存已被清理。"));
    return;
  }
#if defined(MAICHAT_HAS_FFPLAY)
  if (!openVideoWindow(path, playback.playlist, playback.startPositionUs))
    AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                           QStringLiteral("无法播放"),
                           QStringLiteral("FFplay 渲染后端或视频文件不可用。"));
#else
  // 构建未提供正式媒体后端时明确说明，不启动另一套 Qt 播放器。
  AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                        QStringLiteral("无法播放"),
                        QStringLiteral("当前构建未包含 FFplay 媒体后端。"));
#endif
}

void MainWindow::forwardLocalVideo(const QString &path) {
  if (!QFileInfo(path).isFile()) {
    AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                           QStringLiteral("无法转发"),
                           QStringLiteral("视频文件已丢失。"));
    return;
  }
  const QList<RemoteIMContact> contacts = acceptedContacts();
  if (contacts.isEmpty())
    return;
  BroadcastDialog dialog(contacts, {}, QString(),
                         BroadcastDialog::Mode::Forward, this);
  if (dialog.exec() != QDialog::Accepted ||
      dialog.selectedPeerIds().size() != 1)
    return;
  app_.selectPeer(dialog.selectedPeerIds().first());
  app_.sendVideo(path);
}

void MainWindow::openImagePreview(const QString &imagePath, QWidget *source,
                                  const QPixmap *decodedImage) {
  if (imagePreviewDialog_) {
    if (imagePreviewDialog_->isVisible()) {
      imagePreviewDialog_->raise();
      imagePreviewDialog_->activateWindow();
    }
    return;
  }

  auto *dialog = decodedImage ? new ImagePreviewDialog(*decodedImage, this)
                              : new ImagePreviewDialog(imagePath, this);
  imagePreviewDialog_ = dialog;
  dialog->setObjectName(QStringLiteral("imagePreviewDialog"));
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowModality(Qt::ApplicationModal);
  connect(dialog, &QObject::destroyed, this, [this, dialog] {
      if (imagePreviewDialog_ == dialog) imagePreviewDialog_ = nullptr;
  });
  QPointer<QWidget> origin(source);
  const auto sourceGeometry = [this, origin]() -> QRect {
      if (!origin || !origin->isVisible() || origin->size().isEmpty()) return {};
      QRect local(QPoint(), origin->size());
      if (const auto* label = qobject_cast<QLabel*>(origin.data()); label && !label->pixmap().isNull()) {
          // QLabel按实际pixmap尺寸和alignment绘制；预览动画复用同一可见图像矩形，
          // 小图不反向放大到占位大小，也不再假定接收缩略图始终居中。
          const QSize size = label->hasScaledContents()
              ? label->contentsRect().size()
              : (QSizeF(label->pixmap().size()) / label->pixmap().devicePixelRatioF()).toSize();
          local = QStyle::alignedRect(label->layoutDirection(), label->alignment(), size, label->contentsRect());
      }
      // 源图被滚动裁切时直接开/关，不让独立窗口越过原视口补画原本不可见的部分。
      QRect visible(QPoint(), origin->size());
      for (QWidget* ancestor = origin->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
          visible &= QRect(origin->mapFrom(ancestor, QPoint()), ancestor->size());
          if (ancestor == this) break;
      }
      // 只测祖先视口的裁切，不把当前预览本身对缩略图的遮挡当成来源失效。
      if (!visible.contains(local)) return {};
      const QRect global(origin->mapToGlobal(local.topLeft()), local.size());
      return QRect(mapToGlobal(QPoint()), size()).intersects(global) ? global : QRect{};
  };
  const QRect finalGeometry(mapToGlobal(rect().center() - QPoint(dialog->width() / 2, dialog->height() / 2)),
                            dialog->size());
  const QRect start = sourceGeometry();
  auto opening = std::make_shared<QPointer<QPropertyAnimation>>();
  auto closing = std::make_shared<bool>(false);
  if (!start.isEmpty() && !dialog->sourceImage().isNull()) {
      dialog->setCloseHandler([dialog, sourceGeometry, opening, closing] {
          if (*closing) return true;
          const QRect destination = sourceGeometry();
          if (destination.isEmpty()) return false;
          *closing = true;
          if (*opening) (*opening)->stop();
          // 始终移动当前同一窗口；原缩略图留在原位置，终点不会露出等待重绘的空洞。
          auto* shrink = dialog->createCloseAnimation();
          shrink->setDuration(220);
          shrink->setEasingCurve(QEasingCurve::OutCubic);
          shrink->setStartValue(dialog->geometry());
          shrink->setEndValue(destination);
          const QPointer<ImagePreviewDialog> preview(dialog);
          connect(shrink, &QPropertyAnimation::finished, dialog, [preview] {
              if (!preview) return;
              preview->setCloseHandler({});
              preview->accept();
          });
          shrink->start(QAbstractAnimation::DeleteWhenStopped);
          return true;
      });
      // 真实预览从第一帧起就是这一个窗口；不在动画末尾切换 native window 或定时删快照。
      dialog->setGeometry(start);
      dialog->show();
      dialog->raise();
      dialog->activateWindow();
      auto* expand = new QPropertyAnimation(dialog, "geometry", dialog);
      *opening = expand;
      expand->setDuration(220);
      expand->setEasingCurve(QEasingCurve::OutCubic);
      expand->setStartValue(start);
      expand->setEndValue(finalGeometry);
      expand->start(QAbstractAnimation::DeleteWhenStopped);
      return;
  }
  dialog->setGeometry(finalGeometry);
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
}

void MainWindow::openFilePreview(const RemoteIMFileAttachment &attachment) {
  // 非文档类型没有内嵌预览，转「另存为」。
  if (!isPreviewableDocument(attachment)) {
    saveFileAttachmentToLocal(attachment);
    return;
  }
  if (isPdfFile(attachment)) {
    showPdfPreview(this, attachment.localPath, attachment.fileName);
    return;
  }
  if (isGitDiffFile(attachment) && !hasValidGitDiffIntegrity(attachment)) {
    AppMessageDialog::show(
        this, AppMessageDialog::Kind::Warning, QStringLiteral("Diff 校验失败"),
        QStringLiteral("文件内容与发送方提供的 SHA256 不一致，已停止渲染。"));
    return;
  }
  const QString displayName = attachment.fileName.isEmpty()
                                  ? QFileInfo(attachment.localPath).fileName()
                                  : attachment.fileName;
  const bool htmlFile = isHtmlFile(attachment);
  QString content = readTextFile(attachment.localPath);
  if (isGitDiffFile(attachment))
    content = FilePreviewDialog::normalizeGitDiffHtmlForQt(content);
  FilePreviewDialog dialog(displayName, content, this,
                           htmlFile
                               ? FilePreviewDialog::ContentFormat::Html
                               : FilePreviewDialog::ContentFormat::Markdown);
  dialog.exec();
}

bool MainWindow::copyAttachmentToPath(const RemoteIMFileAttachment &attachment,
                                      const QString &targetPath,
                                      QString *errorMessage) {
  const auto fail = [errorMessage](const QString &reason) {
    if (errorMessage)
      *errorMessage = reason;
    return false;
  };
  const QString sourcePath = attachment.localPath.trimmed();
  if (sourcePath.isEmpty() || !QFile::exists(sourcePath)) {
    return fail(QStringLiteral("文件尚未下载完成或本地缓存已被清理。"));
  }
  if (targetPath.trimmed().isEmpty()) {
    return fail(QStringLiteral("保存路径为空。"));
  }
  if (QFileInfo(sourcePath).canonicalFilePath() ==
      QFileInfo(targetPath).canonicalFilePath()) {
    return fail(QStringLiteral("目标位置与源文件相同。"));
  }
  // QFile::copy
  // 遇到已存在的目标会失败；覆盖语义由调用方的「另存为」对话框确认过。
  if (QFile::exists(targetPath) && !QFile::remove(targetPath)) {
    return fail(QStringLiteral("无法覆盖已存在的文件：%1").arg(targetPath));
  }
  if (!QFile::copy(sourcePath, targetPath)) {
    return fail(QStringLiteral("写入失败：%1").arg(targetPath));
  }
  return true;
}

void MainWindow::saveFileAttachmentToLocal(
    const RemoteIMFileAttachment &attachment) {
  const QString suggestedName = attachment.fileName.isEmpty()
                                    ? QFileInfo(attachment.localPath).fileName()
                                    : attachment.fileName;
  QString startDir = lastAttachmentSaveDir_;
  if (startDir.isEmpty() || !QDir(startDir).exists()) {
    startDir =
        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
  }
  if (startDir.isEmpty())
    startDir = QDir::homePath();
  const QString targetPath = QFileDialog::getSaveFileName(
      this, QStringLiteral("保存到本地"),
      QDir(startDir).filePath(suggestedName.isEmpty() ? QStringLiteral("file")
                                                      : suggestedName));
  if (targetPath.isEmpty())
    return; // 用户取消

  QString error;
  if (!copyAttachmentToPath(attachment, targetPath, &error)) {
    AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                           QStringLiteral("保存失败"), error);
    return;
  }
  lastAttachmentSaveDir_ = QFileInfo(targetPath).absolutePath();
  AppMessageDialog::show(this, AppMessageDialog::Kind::Info,
                         QStringLiteral("保存成功"),
                         QStringLiteral("已保存到：\n%1")
                             .arg(QDir::toNativeSeparators(targetPath)));
}

// 气泡顶部的引用块：一条竖线 + 「发送者：摘要」。
//
// 内容来自**发送时的快照**，不去本地查原消息——被引用的消息可能根本不在本地
// （对端设备发的、本地已清理、或落在还没加载的分页里）。查不到就渲染成空白，
// 而空白引用块比没有引用更难看。
void MainWindow::beginReplyTo(const RemoteIMMessage &message) {
  const QString peerId = message.direction == RemoteIMMessageDirection::Incoming
                             ? message.fromUserId
                             : message.toUserId;
  if (!peerId.isEmpty() && peerId != displayedPeer())
    return;
  pendingQuote_ = MessageQuote::quoteFor(message);
  // 摘要为空说明这条消息压不出可展示的内容，引用它只会得到一个空白块。
  hasPendingQuote_ = !pendingQuote_.digest.isEmpty();
  refreshPendingReplyBar();
  if (hasPendingQuote_ && messageEditor_)
    messageEditor_->setFocus();
}

void MainWindow::cancelPendingReply() {
  hasPendingQuote_ = false;
  pendingQuote_ = RemoteIMQuote{};
  refreshPendingReplyBar();
}

void MainWindow::refreshPendingReplyBar() {
  if (!pendingReplyBar_ || !pendingReplyLabel_)
    return;
  if (!hasPendingQuote_) {
    pendingReplyBar_->hide();
    return;
  }
  const QString sender = pendingQuote_.senderId.trimmed();
  pendingReplyLabel_->setText(
      sender.isEmpty() ? QStringLiteral("回复：") + pendingQuote_.digest
                       : QStringLiteral("回复 ") + sender +
                             QStringLiteral("：") + pendingQuote_.digest);
  pendingReplyBar_->show();
}

// 跨端只承诺定位到同一条**逻辑 SDK 消息**。desktop 把一条 SDK 消息按 elem
// 拆成多行， 所以命中可能不止一条：锚定下标最小的那条，不承诺定位到 desktop
// 私有拆分后的某个 elem。
void MainWindow::jumpToQuotedMessage(const QString &sdkMsgId) {
  if (sdkMsgId.isEmpty())
    return;

  // 本地主键是 <sdkMsgId>#<元素序号>：一条 SDK 消息可能拆成多行（图片 +
  // 配文）， 定位到序号最小的那一行，才是「原消息的开头」。在 ChatState
  // 的会话列表里找，
  // 不在已渲染的行里找——渲染窗口只覆盖尾部，更早的命中要等扩窗后才有行。
  const QString prefix = sdkMsgId + QLatin1Char('#');
  const auto findLoadedMessage = [this, sdkMsgId, prefix]() -> QString {
      QString best;
      int bestIndex = std::numeric_limits<int>::max();
      app_.chatState().forEachMessageWith(displayedPeer(),
                                          [&sdkMsgId, &prefix, &best, &bestIndex](const RemoteIMMessage& message) {
                                              if (message.id == sdkMsgId) {
                                                  best = message.id;
                                                  return;
                                              }
                                              if (!message.id.startsWith(prefix)) return;
                                              bool ok = false;
                                              const int index = QStringView(message.id).mid(prefix.size()).toInt(&ok);
                                              if (ok && index < bestIndex) {
                                                  bestIndex = index;
                                                  best = message.id;
                                              }
                                          });
      return best;
  };

  // 被引用的消息常常比当前已加载的范围更早——重开会话只加载最近一页。
  // 用户点的是「带我去那条」，所以先按页往回加载再找，而不是直接放弃。
  const QString peerId = displayedPeer();
  const quint64 generation = messageRenderGeneration_;
  auto step = std::make_shared<std::function<void(int)>>();
  const std::weak_ptr<std::function<void(int)>> weakStep = step;
  *step = [this, peerId, generation, findLoadedMessage, weakStep](int page) {
      if (displayedPeer() != peerId || messageRenderGeneration_ != generation) return;
      const QString hit = findLoadedMessage();
      if (!hit.isEmpty()) {
          highlightMessage(hit);
          return;
      }
      if (page >= 20 || !app_.hasEarlierMessages(peerId)) {
          showToast(QStringLiteral("原消息不在本地记录中"), 15, 1600);
          return;
      }
      if (auto next = weakStep.lock()) {
          const QPointer<MainWindow> self(this);
          app_.loadEarlierMessages(peerId, [self, next, page](int loaded, const QString& error) {
              if (!self) return;
              if (loaded > 0 && error.isEmpty())
                  (*next)(page + 1);
              else if (error != "canceled")
                  self->showToast(QStringLiteral("原消息暂不可用"), 15, 1600);
          });
      }
  };
  (*step)(0);
}

// IM 源适配：准备展示值与宿主动作；消息行、附件、时间和菜单统一由共用类组装。
QWidget* MainWindow::createMessageBubble(const RemoteIMMessage& message) {
    if (studioMode_) studioRenderedText_[message.id] = message.text;
    const auto projected = projectImConversationMessage(message);
    // Prepared attachments already occupy this atomic IM row. Its caption
    // can follow the media in the protocol and still needs to be displayed.
    const auto caption = std::find_if(projected.parts.begin(), projected.parts.end(),
        [](const auto& part) { return part.kind == MaiConversationPartKind::Text; });
    auto presentation = conversationProtocolPresentation(projected,
        caption == projected.parts.end() ? nullptr : &*caption, message, messageTimeText(message));
    presentation.toolCard = message.toolCardPresentation;
    presentation.toolExpanded = expandedToolCards_.value(message.id, false);
    if (message.hasQuote && !message.quote.digest.isEmpty())
        presentation.quote =
            ConversationMessageView::Quote{message.quote.msgId, message.quote.senderId, message.quote.digest};
    if (message.hasApprovalRequest && message.approvalRequest.isValid()) {
        ConversationMessageView::Permission request;
        request.targetId = message.approvalRequest.token;
        request.state = approvalDisplayState(message);
        for (const auto action : message.approvalRequest.actions) {
            const auto kind = action == RemoteIMApprovalAction::Reject
                                  ? ConversationMessageView::PermissionChoiceKind::Reject
                              : action == RemoteIMApprovalAction::ApprovePrefix
                                  ? ConversationMessageView::PermissionChoiceKind::Remember
                                  : ConversationMessageView::PermissionChoiceKind::Approve;
            request.choices.append({kind, remoteIMApprovalActionWireName(action), remoteIMApprovalActionTitle(action)});
        }
        presentation.permission = request;
    }
    presentation.availableWidth = messageBubbleMaximumWidth();
    ConversationMessageView::Actions actions;
    const QPointer<MainWindow> owner(this);
    const QString actionPeer = displayedPeer();
    const quint64 pageGeneration = messageRenderGeneration_;
    const auto profile = app_.currentAccountProfile();
    actions.isCurrent = [owner, actionPeer, pageGeneration, profile] {
        if (!owner || owner->messageRenderGeneration_ != pageGeneration ||
            owner->displayedPeer() != actionPeer)
            return false;
        const auto current = owner->app_.currentAccountProfile();
        return current.loggedIn == profile.loggedIn && current.accountId == profile.accountId &&
               current.imUserId == profile.imUserId;
    };
    if (!studioMode_) actions.reply = [owner, message] {
        if (owner) owner->beginReplyTo(message);
    };
    if (app_.usesMaiIM() && !studioMode_ && message.direction==RemoteIMMessageDirection::Outgoing &&
        message.id.startsWith("mi_") && message.text!=tr("消息已撤回")) {
      actions.recall=[owner,id=message.id] { if (owner) owner->app_.recallNative(id); };
    }
    const QString peer = displayedPeer();
    actions.openQuote = [owner, peer](const QString& id) {
        if (owner && owner->displayedPeer() == peer) owner->jumpToQuotedMessage(id);
    };
    actions.toolExpansionChanged = [owner, id = message.id, prepared = message.toolCardPresentation](bool expanded) {
        if (!owner) return;
        owner->expandedToolCards_.insert(id, expanded);
        if (owner->expandedToolCards_.size() > 4096) owner->expandedToolCards_.erase(owner->expandedToolCards_.begin());
        if (!owner->studioMode_ || !prepared || prepared->card["toolType"]!="commandExecution" ||
            !prepared->fields.value("input").isEmpty()) return;
        auto* row=owner->messageRowById_.value(id);
        QPointer<RemoteIMToolCardWidget> widget=row ? row->findChild<RemoteIMToolCardWidget*>() : nullptr;
        if (!widget) return;
        widget->setProperty("studioRead",QVariant());
        if (!expanded) { widget->setPreparedCard(prepared); return; }
        const auto serial=QUuid::createUuid().toString();
        widget->setProperty("studioRead",serial);
        auto loading=std::make_shared<RemoteIMToolCardPresentation>(*prepared);
        loading->note=tr("正在读取命令详情…");
        widget->setPreparedCard(loading);
        owner->studio_->readCommand(prepared->card,[widget,serial,prepared](QJsonObject result,QString error) {
            if (!widget || !widget->isExpanded() || widget->property("studioRead").toString()!=serial) return;
            if (!error.isEmpty()) {
                auto unavailable=std::make_shared<RemoteIMToolCardPresentation>(*prepared);
                unavailable->note=error;
                widget->setPreparedCard(unavailable);
                return;
            }
            // This view-local copy is discarded on collapse. Never write details
            // into the IM archive, the Studio inbox, or the shared card cache.
            auto value=prepared->card;
            auto item=value["item"].toObject();
            item["command"]=result["command"];
            value["item"]=item;
            value["output"]=result["output"];
            value["truncated"]=result["truncated"];
            widget->setPreparedCard(prepareRemoteIMToolCardPresentation(
                QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact))));
        });
    };
    actions.decidePermission = [owner, token = message.approvalRequest.token, allowed = message.approvalRequest.actions,
                                messageId = message.id](const ConversationMessageView::PermissionDecision& decision) {
        RemoteIMApprovalAction action;
        if (decision.targetId != token || !remoteIMApprovalActionFromWireName(decision.choiceKey, &action) ||
            !allowed.contains(action))
            return;
        if (!owner || owner->submittingApprovalTokens_.contains(token) || owner->sentApprovalTokens_.contains(token) ||
            owner->resolvedApprovalTokens_.contains(token) || owner->autoDeclinedApprovalTokens_.contains(token))
            return;
        qInfo().noquote() << QStringLiteral("[approval-ui] button-clicked id=%1 peer=%2 action=%3")
                                 .arg(messageId, owner->displayedPeer(),
                                      remoteIMApprovalActionWireName(action));
        owner->submittingApprovalTokens_.insert(token);
        owner->app_.sendApprovalDecision(token, action, [owner, token, messageId, action](bool ok) {
            if (!owner) return;
            qInfo().noquote() << QStringLiteral("[approval-ui] decision-finished id=%1 peer=%2 action=%3 ok=%4")
                                     .arg(messageId, owner->displayedPeer(),
                                          remoteIMApprovalActionWireName(action),
                                          ok ? QStringLiteral("true") : QStringLiteral("false"));
            owner->submittingApprovalTokens_.remove(token);
            owner->refreshMessages();
        });
    };
    auto* row = new ConversationMessageView(std::move(presentation), actions, messageContainer_);
    // Forward uses the actual source ID at invocation, not this first render's
    // captured body. ChatState traversal is memory-only and copies one match.
    bindConversationHostActions(row, std::move(actions),
        [owner, peer = actionPeer, id = message.id](std::function<void(RemoteIMMessage, const QString&)> done) {
            if (!owner) return;
            std::optional<RemoteIMMessage> latest;
            owner->app_.chatState().forEachMessageWith(peer, [&](const RemoteIMMessage& candidate) {
                if (candidate.id == id) latest = candidate;
            });
            if (!latest) {
                RemoteIMMessage absent;
                absent.id.clear();
                done(std::move(absent), QStringLiteral("原消息已不存在，无法转发。"));
                return;
            }
            done(std::move(*latest), {});
        });
    return row;
}

void MainWindow::bindConversationHostActions(
    ConversationMessageView* row, ConversationMessageView::Actions sourceActions,
    ConversationMessageView::ForwardPreparer prepare) {
    if (!row) return;
    const QPointer<MainWindow> host(this);
    const QPointer<ConversationMessageView> source(row);
    // A copied menu/deferred callback expires across updateActions and owner
    // A->B->A. Fetch this lease when the action is invoked, after binding.
    const auto binding = std::make_shared<std::function<bool()>>();
    const auto currentLease = [host, source, binding] {
        // Also expire the old host closure itself if it was copied separately
        // from the common menu's captured guard, even across A->B->A.
        if (!host || !source || !*binding || !(*binding)()) return std::function<bool()>{};
        return source->actionLease();
    };
    auto forwardPending = std::make_shared<bool>(false);
    sourceActions.forward = prepare ? std::function<void()>(
        [host, source, currentLease, prepare = std::move(prepare), forwardPending] {
            const auto current = currentLease();
            if (!current || !current() || *forwardPending) return;
            *forwardPending = true;
            auto completed = std::make_shared<bool>(false);
            prepare([host, source, current, forwardPending, completed](RemoteIMMessage message, const QString& error) {
                // Source adapters finish their worker preparation on GUI, just
                // like their existing Controller/history/media completions.
                if (*completed) return;
                *completed = true;
                const auto settled = qScopeGuard([forwardPending] { *forwardPending = false; });
                if (!host || !source || !current()) return;
                Q_ASSERT(QThread::currentThread() == host->thread());
                if (!error.isEmpty()) {
                    AppMessageDialog::show(host, AppMessageDialog::Kind::Warning,
                                          QStringLiteral("无法转发"), error);
                    return;
                }
                const bool hasPayload = message.hasImage ? !message.image.localPath.trimmed().isEmpty()
                                      : message.hasFile ? !message.file.localPath.trimmed().isEmpty()
                                      : message.hasVideo ? !message.video.localPath.trimmed().isEmpty()
                                      : message.hasVoice ? !message.voice.localPath.trimmed().isEmpty()
                                                         : !message.text.trimmed().isEmpty();
                if (!hasPayload) {
                    AppMessageDialog::show(host, AppMessageDialog::Kind::Warning, QStringLiteral("无法转发"),
                                          QStringLiteral("原消息没有可转发的内容。"));
                    return;
                }
                host->openForwardDialog(message, current);
            });
        }) : std::function<void()>{};
    sourceActions.previewImage = [host, currentLease](const QString& path, QWidget* origin) {
        const auto current = currentLease();
        if (current && current()) host->openImagePreview(path, origin);
    };
    sourceActions.previewVideo = [host, currentLease](const ConversationMessageView::VideoPlayback& playback) {
        const auto current = currentLease();
        if (current && current()) host->openVideoPreview(playback);
    };
    sourceActions.previewFile = [host, currentLease](const RemoteIMFileAttachment& attachment) {
        const auto current = currentLease();
        if (current && current()) host->openFilePreview(attachment);
    };
    sourceActions.saveFile = [host, currentLease](const RemoteIMFileAttachment& attachment) {
        const auto current = currentLease();
        if (current && current()) host->saveFileAttachmentToLocal(attachment);
    };
    // Exactly one post-construction host binding. No source callback is reset
    // or overwritten apart from these five host-owned fields.
    row->updateActions(std::move(sourceActions));
    *binding = row->actionLease();
}

int MainWindow::messageBubbleMaximumWidth() const {
  int viewportWidth = messageScroll_ && messageScroll_->viewport()
                          ? messageScroll_->viewport()->width()
                          : 0;
  if (viewportWidth <= 80) {
    // 视口尚未完成布局时只能使用暂时宽度；窗口显示或尺寸变化后，
    // updateMessageBubbleWidths() 会以实际视口宽度重新计算气泡。
    viewportWidth = qMax(360, width() / 2);
  }
  const QMargins margins =
      messageLayout_ ? messageLayout_->contentsMargins() : QMargins();
  const int rowWidth = viewportWidth - margins.left() - margins.right();
  return qMax(0, rowWidth);
}

void MainWindow::applyMessageBubbleWidth(QWidget* bubble, bool expanded) const {
    ConversationMessageView::applyBubbleWidth(bubble, messageBubbleMaximumWidth(), expanded);
}

// Markdown children resolve fixed heights after their real width arrives. Commit
// the nested row layouts and QScrollArea range before revealing a rebuilt batch.
// The bounded passes account for nested fixed-height Markdown children; normally
// this converges in two passes, while the guard prevents pathological size loops.
// Dispatch only layout requests for this subtree, never input/timers or SDK work.
void MainWindow::settleMessageLayout() {
  const auto children = messageContainer_->findChildren<QWidget*>();
  for (int pass = 0; pass < 8; ++pass) {
    bool changed = messageLayout_->activate();
    for (QWidget* child : children) {
      child->ensurePolished();
      if (child->layout()) changed = child->layout()->activate() || changed;
      QCoreApplication::sendPostedEvents(child, QEvent::LayoutRequest);
    }
    QCoreApplication::sendPostedEvents(messageContainer_, QEvent::LayoutRequest);
    const int width = messageScroll_->viewport()->width();
    const int wanted = qMax(messageScroll_->viewport()->height(), messageLayout_->totalHeightForWidth(width));
    const QSize size(width, wanted);
    changed = changed || messageContainer_->size() != size;
    messageContainer_->resize(size);
    if (!changed) break;
  }
}

// Keep the scroll geometry and stable row IDs, but only mount heavy text
// bodies near the viewport. One extra screen of hysteresis avoids churn.
void MainWindow::scheduleTextWindow() {
  if (textWindowScheduled_ || (textWindowHeight_ == 0 && renderedMessageIds_.size() <= 2 * kMessageRenderWindow)) return;
  textWindowScheduled_ = true;
  QTimer::singleShot(0, this, [this] {
    textWindowScheduled_ = false;
    updateTextWindow();
  });
}

void MainWindow::updateTextWindow() {
  if (!messageScroll_ || !messageContainer_ || !messageScroll_->isVisible() ||
      renderedPeerId_ != displayedPeer()) return;
  const int height = messageScroll_->viewport()->height();
  const int top = messageScroll_->verticalScrollBar()->value();
  if (height < 1) return;
  const bool compact = renderedMessageIds_.size() > 2 * kMessageRenderWindow;
  textWindowTop_ = top;
  textWindowHeight_ = compact ? height : 0;
  int retired = 0;
  bool more = false;
  for (const auto& id : renderedMessageIds_) {
    auto* row = dynamic_cast<ConversationMessageView*>(messageRowById_.value(id));
    if (!row || row->isHidden()) continue;
    const auto rect = row->geometry();
    if (!compact || (rect.bottom() >= top - height && rect.top() <= top + 2 * height)) {
      row->restoreTextBody(textPool_);
    } else if (rect.bottom() < top - 2 * height || rect.top() > top + 3 * height) {
      if (row->hasParkedText()) continue;
      if (retired == 8) { more = true; continue; }
      if (row->parkTextBody(textPool_)) ++retired;
    }
  }
  if (more) scheduleTextWindow();
}

void MainWindow::updateMessageBubbleWidths() {
  RemoteDiagnostics::PerformanceSpan performance("message-layout");
  QList<QWidget *> bubbles = messageContainer_->findChildren<QWidget *>(
      QStringLiteral("messageBubbleIncoming"));
  bubbles.append(messageContainer_->findChildren<QWidget *>(
      QStringLiteral("messageBubbleOutgoing")));
  for (QWidget *bubble : bubbles) {
    applyMessageBubbleWidth(bubble,
                            bubble->property("expandedTextBubble").toBool());
  }
}

QWidget *MainWindow::createSettingsRow(const QString &title, QLabel *valueLabel,
                                       const QString &helperText) {
  auto *row =
      new QWidget(valueLabel ? valueLabel->parentWidget() : settingsPage_);
  row->setObjectName(QStringLiteral("settingsRow"));
  row->setMinimumHeight(UiZoom::s(64));
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(18, 12, 18, 12);
  layout->setSpacing(20);

  auto *textColumn = new QVBoxLayout();
  textColumn->setContentsMargins(0, 0, 0, 0);
  textColumn->setSpacing(4);
  auto *titleLabel = new QLabel(title, row);
  titleLabel->setObjectName(QStringLiteral("settingsRowTitle"));
  auto *helperLabel = new QLabel(helperText, row);
  helperLabel->setObjectName(QStringLiteral("settingsRowHelper"));
  helperLabel->setWordWrap(true);
  // 简洁行不保留空说明的高度；细节留在 tooltip 和实际操作表单。
  helperLabel->setVisible(!helperText.isEmpty());
  textColumn->addWidget(titleLabel);
  textColumn->addWidget(helperLabel);

  if (valueLabel) {
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    valueLabel->setTextFormat(Qt::PlainText);
    valueLabel->setMinimumWidth(UiZoom::s(180));
    // 供 applyScaledFixedGeometry 在倍率变化时重放最小宽度。
    valueLabel->setProperty("settingsRowValue", true);
  }

  layout->addLayout(textColumn, 1);
  if (valueLabel)
    layout->addWidget(valueLabel);
  return row;
}

void MainWindow::sendCurrentText() {
  const QString peerId = displayedPeer();
  if (peerId.isEmpty())
    return;
  QString text = messageEditor_->toPlainText();
  text.remove(QChar(0xFFFC)); // 去掉内联图片/文件的对象替换占位符
  text = text.trimmed();
  const QList<ComposerAttachment> attachments = collectComposerAttachments();
  if (text.isEmpty() && attachments.isEmpty())
    return;

  if (studioMode_) {
    if (attachments.size() > 1) { showToast(tr("每次只能发送一个附件"),14,2500); return; }
    const auto error = studio_->send(text, attachments.isEmpty() ? QString() : attachments.first().path,
        !attachments.isEmpty() && attachments.first().kind == ComposerAttachment::Kind::Image);
    if (!error.isEmpty()) { showToast(error,14,3400); return; }
    messageEditor_->clear();
    messageEditor_->setCurrentCharFormat(QTextCharFormat());
    cancelPendingReply();
    return;
  }
  const bool captionAbove = !attachments.isEmpty() &&
      composerTextPrecedesFirstAttachment(attachments.first().position);
  const RemoteIMQuote quote = pendingQuote_;
  const bool hasQuote = hasPendingQuote_;
  // 发送会同步通知界面刷新，刷新过程可能切换联系人并保存当前草稿。
  // 先消费这一条的输入，避免已发出的附件又作为未发送草稿恢复出来。
  messageEditor_->clear();
  cancelPendingReply();
  updateComposerState();

  if (attachments.isEmpty()) {
    app_.sendTextTo(peerId, text, quote, hasQuote);
  } else {
    // 文字并入「第一个」附件，合并成一条消息发送；其余附件各自单独发。
    //
    // 配文排在附件上面还是下面，取决于用户在输入框里怎么排的：第一个附件之前
    // 只要有非空白文字，就是「文字在上」。以前这里写死成图上文下，
    // 用户明明是文字在上打的字，发出去却被翻过来。
    for (int i = 0; i < attachments.size(); ++i) {
      const QString caption = (i == 0) ? text : QString();
      switch (attachments.at(i).kind) {
      case ComposerAttachment::Kind::File:
        app_.sendFileTo(peerId, attachments.at(i).path, caption, captionAbove);
        break;
      case ComposerAttachment::Kind::Video:
        app_.sendVideoTo(peerId, attachments.at(i).path, caption, captionAbove);
        break;
      case ComposerAttachment::Kind::Image:
        app_.sendImageTo(peerId, attachments.at(i).path, caption, captionAbove);
        break;
      }
    }
  }
}

void MainWindow::updateComposerState() {
  const bool hasPeer = !displayedPeer().isEmpty();
  QString plain = messageEditor_ ? messageEditor_->toPlainText() : QString();
  plain.remove(QChar(0xFFFC));
  const bool hasText = !plain.trimmed().isEmpty();
  const bool hasAttachments = composerHasAttachments();
  messageEditor_->setEnabled(hasPeer);
  if (commandButton_)
    commandButton_->setEnabled(hasPeer);
  sendButton_->setEnabled(hasPeer && (hasText || hasAttachments));
}

void MainWindow::setStudioCommands(bool enabled) {
  commandMenu_->hide();
  commandMenu_->setProperty("peerId", QString());
  commandMenu_->removeAction(studioSeparator_);
  commandMenu_->removeAction(studioAttach_);
  // Studio v1 accepts ordinary input only. Keep control verbs disabled
  // until a real command capability exists, never forward them as prompts.
  for (auto* action : commandMenu_->actions()) {
    const QString name = action->data().toString();
    const bool available = !enabled || name == "/status" || name == "/help";
    action->setEnabled(available);
    action->setToolTip(available ? QString() : tr("当前工作站不支持此远端命令"));
  }
  commandMenu_->setToolTipsVisible(enabled);
  if (enabled) {
    commandMenu_->addAction(studioSeparator_);
    commandMenu_->addAction(studioAttach_);
  }
  commandButton_->setAccessibleName(enabled ? tr("命令与附件") : tr("命令"));
  commandButton_->setToolTip(enabled ? tr("命令与附件") : QString());
}

void MainWindow::showSlashCommandMenu() {
  const QString peerId = displayedPeer();
  if (peerId.isEmpty() || !commandButton_->isEnabled() ||
      commandMenu_->isVisible())
    return;
  commandMenu_->setProperty("peerId", peerId);
  const QPoint anchor = commandButton_->mapToGlobal(QPoint(0, 0));
  commandMenu_->popup(
      anchor - QPoint(0, commandMenu_->sizeHint().height() + UiZoom::s(6)));
}

void MainWindow::sendSlashCommand(const QString &command) {
  const QString peerId = commandMenu_->property("peerId").toString();
  if (peerId.isEmpty() || peerId != displayedPeer())
    return;
  if (studioMode_) {
    if (command == "/status") {
      const auto device = studio_->friendName(studio_->currentDevice(),
          maiChatNicknameProvider_ ? maiChatNicknameProvider_() : QString());
      showToast(tr("%1 · %2 · 本地消息 %3 条").arg(device, studio_->title()).arg(studio_->messages().size()), 14, 3500);
    } else if (command == "/help") {
      showToast(tr("工作站支持发送文字、原图和文件。远端控制命令暂不可用。"), 14, 4000);
    }
    return;
  }
  QString text = command.trimmed();
  if (command.endsWith(QLatin1Char(' '))) {
    bool accepted = false;
    AppTextInputDialog::Options options;
    options.title = text;
    options.placeholder = QStringLiteral("命令参数");
    const QString arguments =
        AppTextInputDialog::getText(this, options, &accepted).trimmed();
    if (!accepted)
      return;
    if (text == QStringLiteral("/btw") && arguments.isEmpty())
      return;
    if (!arguments.isEmpty())
      text += QLatin1Char(' ') + arguments;
  }
  if (studioMode_ || peerId != displayedPeer() || peerId != commandMenu_->property("peerId").toString())
    return;
  app_.sendText(text);
}

void MainWindow::changeUiZoom(qreal delta) {
  UiZoom::setFactor(UiZoom::factor() + delta);
  applyUiZoom(true);
}

void MainWindow::resetUiZoom() {
  UiZoom::setFactor(1.0);
  applyUiZoom(true);
}

void MainWindow::applyUiZoom(bool showToastPopup) {
  // 全局默认字体随倍率缩放（基准 16px，与 main.cpp 启动设置一致）。
  QFont font = QApplication::font();
  font.setFamilies(UiZoom::fontFamilies());
  font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Body));
  QApplication::setFont(font);
  // 全局样式表按新倍率重放；列表条目行高/头像与气泡样式都依赖倍率，
  // 清空渲染缓存强制消息全量重建。代码级最小宽高也须重放（否则缩不回去）。
  applyScaledFixedGeometry();
  applyStyle();
  UiZoom::refreshText();
  renderedPeerId_.clear();
  refresh();
  if (showToastPopup)
    showZoomToast();
}

// 作用：按当前缩放比例同步固定尺寸控件的几何位置。
void MainWindow::applyScaledFixedGeometry() {
  if (messageLayout_) messageLayout_->setSpacing(imMessageGap());
  setMinimumSize(UiZoom::s(980), UiZoom::s(640));
  if (auto *header = findChild<QWidget *>(QStringLiteral("chatHeader"))) {
    header->setFixedHeight(UiZoom::s(44));
    sizeChatHeader(static_cast<QGridLayout *>(header->layout()));
  }
  if (auto *toolbar = findChild<QWidget *>(QStringLiteral("conversationToolbar"))) {
    toolbar->setFixedHeight(UiZoom::s(44) - 1);
    toolbar->layout()->setContentsMargins(0, 0, UiZoom::s(16), 0);
    if (studioHeading_) studioHeading_->setContentsMargins(UiZoom::s(16), 0, 0, 0);
  }
  // Both pages can stay alive across zoom changes. Scale even hidden headers
  // so switching devices cannot shift the divider by a pixel.
  const int headerHeight = CreatorSurface::headerHeight();
  const int lineHeight = UiZoom::s(1);
  for (const char* name : {"agentHeader", "conversationSourceHeader"})
    for (auto* header : findChildren<QWidget*>(QString::fromLatin1(name)))
      header->setFixedHeight(headerHeight);
  for (const char* name : {"remoteAgentHeader", "agentSessionToolbar"})
    for (auto* header : findChildren<QWidget*>(QString::fromLatin1(name)))
      header->setFixedHeight(headerHeight - lineHeight);
  for (const char* name : {"remoteAgentHeaderDivider", "agentSessionHeaderDivider"})
    for (auto* divider : findChildren<QWidget*>(QString::fromLatin1(name)))
      divider->setFixedHeight(lineHeight);
#ifdef Q_OS_WIN
  for (const char* name : {"profileHeader", "settingsHeader"}) {
    if (auto* header = findChild<QWidget*>(QString::fromLatin1(name))) {
      header->setFixedHeight(UiZoom::s(54));
      header->layout()->setContentsMargins(UiZoom::s(36), 0, UiZoom::s(36), 0);
    }
  }
#endif
  // 必须和构造时一致地定宽。这里原先放的是 160~260（同样是带文字时代的遗留），
  // 会把构造时的 setFixedWidth(64) 顶掉——缩放一次导航栏就胖回去。
  if (navRail_)
    navRail_->setFixedWidth(UiZoom::s(64));
  // navLogo 是生成位图（QPainterPath 灰度抗锯齿），倍率变化时按新尺寸重生成。
  if (auto *container =
          findChild<QWidget *>(QStringLiteral("navLogoContainer"))) {
    container->setFixedSize(UiZoom::s(44), UiZoom::s(44));
  }
  if (auto *logo = findChild<QLabel *>(QStringLiteral("navLogo"))) {
    logo->setFixedSize(UiZoom::s(34), UiZoom::s(34));
    logo->move(UiZoom::s(5), UiZoom::s(5));
    static_cast<AccountAvatarLabel *>(logo)->setProfile(app_.selfProfile());
  }
  if (statusLabel_) {
    statusLabel_->setFixedSize(UiZoom::s(9), UiZoom::s(9));
    updateConnectionIndicator(); // 重画点阵图，否则放大后还是旧尺寸那张
  }
  if (auto *pane = findChild<QWidget *>(QStringLiteral("conversationPane"))) {
    pane->setMinimumWidth(UiZoom::s(220));
  }
  if (auto *pane = findChild<QWidget *>(QStringLiteral("chatContentPane"))) {
    pane->setMinimumWidth(UiZoom::s(520));
  }
  if (auto *pane = findChild<QWidget *>(QStringLiteral("composerPanel"))) {
    pane->setMinimumHeight(UiZoom::s(96));
  }
  if (auto *pane =
          findChild<QWidget *>(QStringLiteral("contactsDirectoryPane"))) {
    pane->setMinimumWidth(UiZoom::s(300));
    pane->setMaximumWidth(UiZoom::s(420));
    pane->layout()->setContentsMargins(0, UiZoom::s(4), 0, 18);
  }
  if (messageEditor_)
    messageEditor_->setMinimumHeight(UiZoom::s(64));
  if (commandButton_) {
    commandButton_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
    commandButton_->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
  }
  if (sendButton_) {
    sendButton_->setFixedSize(UiZoom::s(36), UiZoom::s(36));
    sendButton_->setIconSize(QSize(UiZoom::s(18), UiZoom::s(18)));
    static_cast<ComposerTextEdit *>(messageEditor_)->positionCornerAction();
  }
  for (const char* name : {"profileBody", "settingsBody"}) {
    if (auto* body = findChild<QWidget*>(QString::fromLatin1(name)))
      body->setMaximumWidth(UiZoom::s(840));
  }
  if (settingsProfileAvatar_)
    settingsProfileAvatar_->setFixedSize(UiZoom::s(72), UiZoom::s(72));
  const QList<QWidget *> settingsRows =
      findChildren<QWidget *>(QStringLiteral("settingsRow"));
  for (QWidget *row : settingsRows)
    row->setMinimumHeight(UiZoom::s(64));
  const QList<QLabel *> labels = findChildren<QLabel *>();
  for (QLabel *label : labels) {
    if (label->property("settingsRowValue").toBool())
      label->setMinimumWidth(UiZoom::s(180));
  }
  updateWindowCaptionControls();
}

void MainWindow::showZoomToast() {
  showToast(QStringLiteral("%1%").arg(qRound(UiZoom::factor() * 100)), 18, 900);
}

void MainWindow::showToast(const QString &text, int fontPx, int durationMs) {
  if (!toast_) {
    toast_ = new QLabel(this);
    toast_->setObjectName(QStringLiteral("toast"));
    toast_->setAlignment(Qt::AlignCenter);
    toast_->setAttribute(Qt::WA_TransparentForMouseEvents);
    toastTimer_ = new QTimer(this);
    toastTimer_->setSingleShot(true);
    connect(toastTimer_, &QTimer::timeout, this, [this] { toast_->hide(); });
  }
  toast_->setText(text);
  UiZoom::setStyle(toast_, QStringLiteral(R"(
        QLabel#toast {
            background: rgba(23, 23, 23, 0.88);
            color: #ffffff;
            border-radius: 10px;
            font-size: %1px;
            font-weight: 700;
            padding: 12px 26px;
        }
    )")
                                             .arg(fontPx));
  toast_->adjustSize();
  toast_->move((width() - toast_->width()) / 2,
               (height() - toast_->height()) / 2);
  toast_->raise();
  toast_->show();
  toastTimer_->start(durationMs);
}

void MainWindow::updateRemoteDesktopButton() {
  if (studioMode_) { remoteDesktopButton_->hide(); return; }
  if (!remoteDesktopButton_)
    return;

  const QString peerId = app_.chatState().selectedPeerId();
  const bool webRtcReady = RemoteDesktop::isWebRtcAvailable();
  const RemoteDesktop::ViewerState state =
      remoteDesktop_ ? remoteDesktop_->viewerState()
                     : RemoteDesktop::ViewerState::Idle;

  // 同一个按钮承载三态：发起 / 连接中 / 断开。会话进行中时按钮即出口，
  // 观看窗被最小化也能从主界面掐断。
  LineIconKind icon = LineIconKind::Screen;
  QColor color(QStringLiteral("#525252"));
  QString tooltip;
  bool enabled = webRtcReady && !peerId.isEmpty();

  switch (state) {
  case RemoteDesktop::ViewerState::Inviting:
  case RemoteDesktop::ViewerState::Connecting:
    icon = LineIconKind::ScreenConnecting;
    color = UiPalette::resolveColor(QColor(QStringLiteral("#525252")));
    tooltip = QStringLiteral("正在连接远程桌面…点击取消");
    enabled = true;
    break;
  case RemoteDesktop::ViewerState::Viewing:
    icon = LineIconKind::ScreenDisconnect;
    color = UiPalette::resolveColor(QColor(QStringLiteral("#c62828")));
    tooltip = QStringLiteral("远程桌面已连接 · 点击断开");
    enabled = true;
    break;
  case RemoteDesktop::ViewerState::Idle:
  case RemoteDesktop::ViewerState::Failed:
    // 不可用时用 tooltip 说清原因，避免用户对着灰按钮猜。
    if (!webRtcReady) {
      tooltip = QStringLiteral("当前版本未包含远程桌面组件");
    } else if (peerId.isEmpty()) {
      tooltip = QStringLiteral("请先选择一个会话");
    } else {
      tooltip = QStringLiteral("远程桌面 · 请求查看 %1 的屏幕").arg(peerId);
    }
    break;
  }

  // 只让发起这次连接的入口承担取消或断开操作，避免误断另一个账号的会话。
  const bool active = state != RemoteDesktop::ViewerState::Idle &&
                      state != RemoteDesktop::ViewerState::Failed;
  const QString owner = app_.chatState().ownerUserId();
  const bool ownActive = active && remoteDesktop_->viewerPeerId() == owner;
  const QString busy = QStringLiteral("请先结束当前远程连接");
  myComputerButton_->setEnabled(ownActive || (!active && webRtcReady && !owner.isEmpty()));
  myComputerButton_->setIcon(makeLineIcon(ownActive ? icon : LineIconKind::Screen,
      ownActive ? color : UiPalette::resolveColor(QColor(QStringLiteral("#525252")))));
  myComputerButton_->setToolTip(ownActive || !webRtcReady ? tooltip
      : active ? busy : QStringLiteral("我的电脑"));
  if (active && (ownActive || remoteDesktop_->viewerPeerId() != peerId)) {
    enabled = false;
    tooltip = busy;
    icon = LineIconKind::Screen;
    color = UiPalette::resolveColor(QColor(QStringLiteral("#525252")));
  }
  remoteDesktopButton_->setIcon(makeLineIcon(icon, color));
  remoteDesktopButton_->setToolTip(tooltip);
  remoteDesktopButton_->setEnabled(enabled);
  if (remoteViewerReturnButton_)
    remoteViewerReturnButton_->setVisible(
        state == RemoteDesktop::ViewerState::Inviting ||
        state == RemoteDesktop::ViewerState::Connecting ||
        state == RemoteDesktop::ViewerState::Viewing);
}

// 作用：建立远程桌面配置面板及其操作反馈。
// 页面状态变化和用户操作在这里衔接；退出或失败时维持已显示内容。
QWidget *MainWindow::buildRemoteDesktopSettingsPanel(QWidget *parent) {
  auto *panel = new QWidget(parent);
  panel->setObjectName(QStringLiteral("settingsPanel"));
  auto *layout = new QVBoxLayout(panel);
  // 同上：上下留白，左右保持 0 以便分隔线横贯整宽。
  layout->setContentsMargins(0, UiZoom::s(8), 0, UiZoom::s(8));
  layout->setSpacing(0);

  auto *heading = new QLabel(QStringLiteral("远程桌面"), panel);
  heading->setObjectName(QStringLiteral("settingsSectionTitle"));
  layout->addWidget(heading);

  // 被控模式三选一。默认无人值守：主场景是自己在外面连自己的电脑，
  // 每次都要人在电脑前点同意就失去意义了。
  auto *modeRow = new QWidget(panel);
  modeRow->setObjectName(QStringLiteral("settingsRow"));
  auto *modeLayout = new QVBoxLayout(modeRow);
  modeLayout->setContentsMargins(18, 14, 18, 14);
  modeLayout->setSpacing(8);

  auto *modeTitle = new QLabel(QStringLiteral("被控模式"), modeRow);
  modeTitle->setObjectName(QStringLiteral("settingsRowTitle"));
  modeLayout->addWidget(modeTitle);

  remoteDesktopModeGroup_ = new QButtonGroup(this);
  struct ModeOption {
    RemoteDesktop::HostMode mode;
    QString label;
    QString hint;
  };
  const QVector<ModeOption> options{
      {RemoteDesktop::HostMode::Unattended, QStringLiteral("无人值守"),
       QStringLiteral("收到请求后自动接受，已设置的访问密码仍须验证")},
      {RemoteDesktop::HostMode::Attended, QStringLiteral("每次确认"),
       QStringLiteral("每次收到请求都弹窗，60 秒无应答自动拒绝")},
      {RemoteDesktop::HostMode::Disabled, QStringLiteral("关闭"),
       QStringLiteral("拒绝一切远程请求")}};
  auto* modeChoices = new QHBoxLayout;
  modeChoices->setSpacing(UiZoom::s(22));
  for (const ModeOption &option : options) {
    auto *radio = new QRadioButton(option.label, modeRow);
    radio->setToolTip(option.hint);
    radio->setAccessibleDescription(option.hint);
    radio->setObjectName(QStringLiteral("settingsRadio"));
    radio->setCursor(Qt::PointingHandCursor);
    remoteDesktopModeGroup_->addButton(radio, static_cast<int>(option.mode));
    modeChoices->addWidget(radio);
  }
  modeChoices->addStretch(1);
  modeLayout->addLayout(modeChoices);
  connect(remoteDesktopModeGroup_,
          &QButtonGroup::idClicked, this,
          [this](int id) {
            RemoteDesktopSettings settings = remoteDesktop_->settings();
            settings.mode = static_cast<RemoteDesktop::HostMode>(id);
            // 换模式即视为用户明确表态，清掉此前的失败计数。
            settings.consecutiveAuthFailures = 0;
            remoteDesktop_->updateSettings(settings);
            remoteDesktopSettingsStore_->save(settings);
            refreshRemoteDesktopSettings();
          });
  layout->addWidget(modeRow);

  // 访问密码：可选加固，不是无人值守的前提。
  remoteDesktopPasswordValue_ = new QLabel(panel);
  remoteDesktopPasswordValue_->setObjectName(
      QStringLiteral("settingsRowValue"));
  remoteDesktopPasswordValue_->setProperty("settingsRowValue", true);
  auto *passwordRow = createSettingsRow(
      QStringLiteral("访问密码"), remoteDesktopPasswordValue_, {});
  passwordRow->setToolTip(QStringLiteral("可选；设置后，对方连入仍需输入密码。"));
  auto *passwordButton = new QPushButton(QStringLiteral("设置"), passwordRow);
  passwordButton->setObjectName(QStringLiteral("settingsRowButton"));
  passwordButton->setCursor(Qt::PointingHandCursor);
  connect(passwordButton, &QPushButton::clicked, this,
          &MainWindow::editRemoteDesktopPassword);
  if (auto *rowLayout = qobject_cast<QHBoxLayout *>(passwordRow->layout())) {
    rowLayout->addWidget(passwordButton);
  }
  layout->addWidget(passwordRow);

  // 远程控制：与「允许观看」彼此独立的一道闸，默认关。
  // 不跟着无人值守走——否则那一个开关会在用户不知情的情况下，
  // 把语义从"允许别人看我的屏幕"放大成"允许别人完全操作我的电脑"。
  remoteDesktopControlValue_ = new QLabel(panel);
  remoteDesktopControlValue_->setObjectName(QStringLiteral("settingsRowValue"));
  remoteDesktopControlValue_->setProperty("settingsRowValue", true);
  QString remoteControlHelp = QStringLiteral(
      "关闭时对方只能看画面，动不了你的鼠标键盘。开启后无需每次确认——"
      "人不在电脑前时弹窗没人应答，等于让无人值守失效。");
#ifdef Q_OS_MAC
  remoteControlHelp += QStringLiteral(
      " 在 Mac 上点「去授权」，在系统设置中开启 MaiChat。");
#endif
  auto *controlRow =
      createSettingsRow(QStringLiteral("允许远程控制"),
                        remoteDesktopControlValue_, {});
  controlRow->setToolTip(remoteControlHelp);
  remoteDesktopControlToggle_ =
      new QCheckBox(QStringLiteral("允许"), controlRow);
  remoteDesktopControlToggle_->setObjectName(
      QStringLiteral("remoteControlToggle"));
  remoteDesktopControlToggle_->setAccessibleDescription(remoteControlHelp);
  const bool canInjectInput = RemoteInput::isInputInjectionSupported();
  remoteDesktopControlToggle_->setEnabled(canInjectInput);
  remoteDesktopControlToggle_->setCursor(canInjectInput ? Qt::PointingHandCursor
                                                        : Qt::ArrowCursor);
  connect(remoteDesktopControlToggle_, &QCheckBox::toggled, this,
          [this](bool checked) {
            if (!RemoteInput::isInputInjectionSupported())
              return;
            RemoteDesktopSettings settings = remoteDesktop_->settings();
            if (settings.allowRemoteControl == checked)
              return;
            settings.allowRemoteControl = checked;
            remoteDesktop_->updateSettings(settings);
            remoteDesktopSettingsStore_->save(settings);
            if (checked && !RemoteInput::hasInputInjectionPermission())
              openRemoteAccessibilitySettings();
            refreshRemoteDesktopSettings();
          });
  if (auto *rowLayout = qobject_cast<QHBoxLayout *>(controlRow->layout())) {
#ifdef Q_OS_MACOS
    remoteAccessibilityButton_ = new QPushButton(QStringLiteral("去授权"), controlRow);
    remoteAccessibilityButton_->setObjectName(QStringLiteral("remoteAccessibilityButton"));
    remoteAccessibilityButton_->setProperty("settingsRowButton", true);
    remoteAccessibilityButton_->setCursor(Qt::PointingHandCursor);
    remoteAccessibilityButton_->setToolTip(SharingIndicatorBar::accessibilityHelp());
    remoteAccessibilityButton_->setAccessibleDescription(SharingIndicatorBar::accessibilityHelp());
    remoteAccessibilityButton_->hide();
    connect(remoteAccessibilityButton_, &QPushButton::clicked, this,
            &MainWindow::openRemoteAccessibilitySettings);
    rowLayout->addWidget(remoteAccessibilityButton_);
#endif
    rowLayout->addWidget(remoteDesktopControlToggle_);
  }
  layout->addWidget(controlRow);


  return panel;
}

// 只有本机明确点击授权或开启控制才跳转。邀请、重连及权限轮询只刷新提示。
void MainWindow::openRemoteAccessibilitySettings() {
#ifdef Q_OS_MACOS
  if (RemoteInput::hasInputInjectionPermission()) {
    refreshRemoteDesktopSettings();
    return;
  }
  const QUrl pane(QStringLiteral("x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"));
  if (!QDesktopServices::openUrl(pane)) {
    RemoteInput::requestInputInjectionPermission();
    AppMessageDialog::show(this, AppMessageDialog::Kind::Info,
        QStringLiteral("需要系统授权"),
        SharingIndicatorBar::accessibilityHelp());
  }
#endif
}

void MainWindow::refreshRemoteDesktopSettings() {
  if (!remoteDesktop_ || !remoteDesktopModeGroup_)
    return;
  const RemoteDesktopSettings &settings = remoteDesktop_->settings();

  if (auto *button =
          remoteDesktopModeGroup_->button(static_cast<int>(settings.mode))) {
    button->setChecked(true);
  }
  remoteDesktopPasswordValue_->setText(settings.hasPassword()
                                           ? QStringLiteral("已设置")
                                           : QStringLiteral("未设置"));

  if (remoteDesktopControlToggle_) {
    // 回填时挡掉 toggled：否则会反过来触发一次保存，形成回环。
    QSignalBlocker blocker(remoteDesktopControlToggle_);
    remoteDesktopControlToggle_->setChecked(
        RemoteInput::isInputInjectionSupported() &&
        settings.allowRemoteControl);
  }
  if (remoteDesktopControlValue_) {
    const bool missing = settings.allowRemoteControl && !RemoteInput::hasInputInjectionPermission();
    if (remoteAccessibilityButton_) remoteAccessibilityButton_->setVisible(missing);
    QString status = QStringLiteral("仅可观看");
    if (!RemoteInput::isInputInjectionSupported()) {
      status = QStringLiteral("当前平台暂不支持");
    } else if (missing) {
      status = QStringLiteral("等待系统授权");
    } else if (settings.allowRemoteControl) {
      status = QStringLiteral("已允许");
    }
    remoteDesktopControlValue_->setText(status);
  }

}

void MainWindow::editRemoteDesktopPassword() {
  AppTextInputDialog::Options options;
  options.title = QStringLiteral("访问密码");
  options.description = QStringLiteral(
      "留空表示不设密码。设置后，无人值守连入时仍需输入此密码。");
  options.placeholder = QStringLiteral("留空即不设密码");
  options.password = true;
  bool ok = false;
  const QString password = AppTextInputDialog::getText(this, options, &ok);
  if (!ok)
    return;

  RemoteDesktopSettings settings = remoteDesktop_->settings();
  settings.secret = password.isEmpty()
                        ? RemoteDesktopAuth::StoredSecret{}
                        : RemoteDesktopAuth::deriveSecret(
                              password, settings.secret.salt.isEmpty()
                                            ? RemoteDesktopAuth::generateSalt()
                                            : settings.secret.salt);
  settings.consecutiveAuthFailures = 0;
  remoteDesktop_->updateSettings(settings);
  remoteDesktopSettingsStore_->save(settings);
  refreshRemoteDesktopSettings();
}

// 作用：初始化远程桌面控制器、画面和状态回调。
// 页面状态变化和用户操作在这里衔接；退出或失败时维持已显示内容。
void MainWindow::setupRemoteDesktop() {
  // 配置与本地消息库同级：每账号一份。
  QString root =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  if (root.isEmpty())
    root = QDir::homePath() + QStringLiteral("/.maichat-desktop");
  const QString ownerId = app_.chatState().ownerUserId();
  remoteDesktopSettingsStore_ = std::make_unique<RemoteDesktopSettingsStore>(
      QDir(root).filePath(QStringLiteral("RemoteDesktop/") + ownerId +
                          QStringLiteral("/settings.json")));

  RemoteDesktopController::Config config;
  config.localUserId = ownerId;
  // 与会话同步复用同一个安装身份；账号仅负责 IM 鉴权，设备用于端点定向。
  QSettings identity;
  config.localDeviceId = identity.value(QStringLiteral("session-sync/device-id")).toString();
  if (!QRegularExpression(QStringLiteral("^[a-f0-9]{32}$"))
           .match(config.localDeviceId)
           .hasMatch()) {
    config.localDeviceId = QUuid::createUuid().toString(QUuid::Id128);
    identity.setValue(QStringLiteral("session-sync/device-id"), config.localDeviceId);
  }
  config.localDeviceName = QSysInfo::machineHostName().left(80);
#if defined(Q_OS_WIN)
  config.platform = QStringLiteral("Windows");
#elif defined(Q_OS_MACOS)
  config.platform = QStringLiteral("macOS");
#else
  config.platform = QStringLiteral("Desktop");
#endif



  RemoteDesktopSettings remoteSettings = remoteDesktopSettingsStore_->load();
  if (!RemoteInput::isInputInjectionSupported())
    remoteSettings.allowRemoteControl = false;
  remoteDesktop_ = new RemoteDesktopController(
      config, remoteSettings, std::unique_ptr<RemoteDesktop::IWebRtcEngine>(RemoteDesktop::createWebRtcEngine()),
      [this](const QString &peerId, const QString &text,
             RemoteDesktopController::SignalSendCompletion completion) {
        if (desktopSignalSender_) {
          const auto packet = QJsonDocument::fromJson(
              text.mid(RemoteDesktopSignals::signalPrefix().size()).toUtf8()).object();
          desktopSignalSender_({{"peer", peerId}, {"signal", packet}}, std::move(completion));
        } else if (completion) {
          completion();
        }
      },
      this);
  connect(remoteDesktop_, &RemoteDesktopController::consentRequested, this,
          [this](const QString &fromUserId) {
            handleRemoteDesktopConsent(fromUserId);
          });

  connect(remoteDesktop_, &RemoteDesktopController::sharingStarted, this,
          [this](const QString &peerUserId) {
            sharingIndicator_->startSharing(peerUserId);
          });
  connect(remoteDesktop_, &RemoteDesktopController::sharingStopped, this,
          [this] { sharingIndicator_->stopSharing(); });
  connect(remoteDesktop_, &RemoteDesktopController::accessibilityRequiredChanged,
          sharingIndicator_, &SharingIndicatorBar::setAccessibilityRequired);
  connect(sharingIndicator_, &SharingIndicatorBar::accessibilitySettingsRequested,
          this, &MainWindow::openRemoteAccessibilitySettings);
  connect(sharingIndicator_, &SharingIndicatorBar::stopRequested, this,
          [this] { remoteDesktop_->stopSession(); });

  // 控制器改写设置（失败计数、模式降级）后立即落盘，避免重启后计数丢失。
  connect(remoteDesktop_, &RemoteDesktopController::settingsChanged, this,
          [this](const RemoteDesktopSettings &settings) {
            remoteDesktopSettingsStore_->save(settings);
          });
  connect(
      remoteDesktop_, &RemoteDesktopController::modeDowngraded, this, [this] {
        AppMessageDialog::show(
            this, AppMessageDialog::Kind::Warning, QStringLiteral("远程桌面"),
            QStringLiteral("访问密码连续校验失败次数过多，"
                           "无人值守已自动关闭，现在改为每次弹窗确认。"));
      });

  // 观看状态回调同时驱动按钮、远端画面窗和错误提示；
  // 先更新当前状态再决定是否展示窗口，避免连接中显示旧视频帧。
  connect(
      remoteDesktop_, &RemoteDesktopController::viewerStateChanged, this,
      [this](RemoteDesktop::ViewerState state, const QString &failureReason) {
        // 按钮三态跟着会话状态走，必须先刷新再处理窗口开关。
        updateRemoteDesktopButton();
        switch (state) {
        case RemoteDesktop::ViewerState::Connecting:
          // 复用等待确认时的窗口，已最小化的远控窗不抢焦点。
          {
            const QString peerUserId = remoteDesktop_->viewerPeerId();
            openRemoteDesktopViewer(peerUserId);
            remoteDesktopView_->setStatusText(QStringLiteral("正在连接…"));
            // 已知对端 userId 时无需等待辅流通知。下一轮事件循环
            // 再绑定，确保 startViewing 已发起且 NSView/HWND 已创建。
            QTimer::singleShot(0, this, [this, peerUserId] {
              if (!remoteDesktop_ || !remoteDesktopView_ ||
                  peerUserId.isEmpty() || remoteDesktop_->viewerPeerId() != peerUserId ||
                  !remoteDesktopView_->cardFor(peerUserId)) {
                return;
              }
              const auto state = remoteDesktop_->viewerState();
              if (state != RemoteDesktop::ViewerState::Connecting &&
                  state != RemoteDesktop::ViewerState::Viewing) {
                return;
              }
              remoteDesktop_->bindRemoteView(
                  peerUserId,
                  remoteDesktopView_->renderWindowHandle(peerUserId));
            });
          }
          break;
        case RemoteDesktop::ViewerState::Failed:
          closeRemoteDesktopViewer();
          if (failureReason == RemoteDesktop::reasonBadPassword()) {
            // 只有对方额外设了密码才会走到这里：此时才问，问一次记住。
            promptRemoteDesktopPassword(remoteDesktop_->viewerPeerId());
          } else if (!failureReason.isEmpty()) {
            AppMessageDialog::show(this, AppMessageDialog::Kind::Info,
                                   QStringLiteral("远程桌面"), failureReason);
          }
          break;
        case RemoteDesktop::ViewerState::Idle:
          closeRemoteDesktopViewer();
          break;
        case RemoteDesktop::ViewerState::Inviting:
          openRemoteDesktopViewer(remoteDesktop_->viewerPeerId());
          remoteDesktopView_->setStatusText(QStringLiteral("等待对方确认…"));
          // 新会话不能沿用上一场的编码帧尺寸。首帧/尺寸回调前宁可
          // 暂停坐标输入，也不能拿固定 1920x1080 短暂映射错。
          remoteDesktopRemoteVideoSize_ = QSize();
          if (remoteInputCapture_) {
            remoteInputCapture_->setRemoteVideoSize(QSize());
          }
          break;
        case RemoteDesktop::ViewerState::Viewing:
          break;
        }
      });

  // 辅流状态变化时刷新 UI 并重申绑定；首次订阅已在 Connecting 时主动发起，
  // 不依赖这条可能早于原生窗口创建的单次通知。
  remoteDesktop_->setRemoteVideoHandler(
      [this](const QString &userId, bool available) {
        if (!remoteDesktopView_)
          return;
        const QString peerUserId =
            userId.isEmpty() ? remoteDesktop_->viewerPeerId() : userId;
        if (available && !remoteDesktopView_->isSessionVisible()) {
          openRemoteDesktopViewer(remoteDesktop_->viewerPeerId());
        }
        if (!remoteDesktopView_->isSessionVisible())
          return;
        if (!available && remoteDesktopView_->isControlActive(peerUserId)) {
          toggleRemoteDesktopControl(peerUserId);
        }
        if (available) {
          remoteDesktop_->bindRemoteView(
              peerUserId, remoteDesktopView_->renderWindowHandle(peerUserId));
        }
        remoteDesktopView_->setStreamActive(peerUserId, available);
      });
  // 接收端实际编码帧分辨率，不等于被控屏幕。它与 Accept 里的
  // CaptureGeometry 一起参与两级换算；此前写死 1920x1080 会在首帧前映射错。
  remoteDesktop_->setRemoteVideoSizeHandler(
      [this](const QString &, int width, int height) {
        const QSize size(width, height);
        if (!size.isValid() || size.isEmpty() ||
            remoteDesktopRemoteVideoSize_ == size)
          return;
        remoteDesktopRemoteVideoSize_ = size;
        // 控制进行中也要立刻跟上：尺寸是首帧之后才到的，晚一步就意味着
        // 开控制的头几秒鼠标是偏的。
        if (remoteInputCapture_)
          remoteInputCapture_->setRemoteVideoSize(size);
      });
  // 被控端的状态播报：让用户能区分"对方在等系统授权"和"断网/崩溃"，
  // 而不是对着一块卡住的画面猜。
  connect(
      remoteDesktop_, &RemoteDesktopController::peerNoticeReceived, this,
      [this](const QString &noticeCode) {
        if (!remoteDesktopView_)
          return;
        QString text;
        if (noticeCode ==
            QLatin1String(
                RemoteDesktopSignals::NoticeCodes::kSecureDesktopEntered)) {
          text = QStringLiteral(
              "对方电脑弹出了系统授权框（UAC）或已锁屏。这段时间画面会卡住、"
              "鼠标键盘也点不动，需要有人在那台电脑前操作一下。");
        }
        if (noticeCode == QLatin1String(RemoteDesktopSignals::NoticeCodes::kMacAccessibilityDenied))
          text = QStringLiteral("目前只能观看。请在被控 Mac 的共享提示条点击「去授权」，在系统设置中开启 MaiChat。");
        // 离开安全桌面或恢复授权时撤下提示。
        remoteDesktopView_->setNoticeText(QString(), text);
      });

  remoteDesktop_->setErrorHandler([this](int code, const QString &message) {
    if (remoteDesktopView_) {
      for (const QString &peerId : remoteDesktopView_->sessionPeerIds()) {
        if (remoteDesktopView_->isControlActive(peerId)) {
          toggleRemoteDesktopControl(peerId);
        }
        remoteDesktopView_->setStreamActive(peerId, false);
      }
      remoteDesktopView_->setStatusText(
          QStringLiteral("连接异常（%1）：%2").arg(code).arg(message));
    }
  });
}

void MainWindow::promptRemoteDesktopPassword(const QString &peerUserId) {
  if (peerUserId.isEmpty())
    return;
  const QString deviceId = remoteDesktop_->viewerDeviceId();
  if (deviceId.isEmpty()) return;
  AppTextInputDialog::Options options;
  options.title = QStringLiteral("需要访问密码");
  options.description =
      QStringLiteral("%1 为远程桌面设置了访问密码，输入后即可连接。")
          .arg(peerUserId);
  options.placeholder = QStringLiteral("对方设置的访问密码");
  options.password = true;
  options.confirmText = QStringLiteral("连接");
  bool ok = false;
  const QString password = AppTextInputDialog::getText(this, options, &ok);
  if (!ok || password.isEmpty())
    return;

  // 记住本次会话内的密码，避免重试时反复询问。
  if (remoteDesktop_->viewerDeviceId() != deviceId || remoteDesktop_->viewerPeerId() != peerUserId)
    return;
  remoteDesktopPasswords_.insert(peerUserId + QLatin1Char('/') + deviceId, password);
  remoteDesktop_->requestView(peerUserId, password, deviceId);
}

void MainWindow::openRemoteDesktopViewer(const QString &peerUserId) {
  if (remoteDesktopShutdown_ || peerUserId.isEmpty() ||
      remoteDesktopView_->cardFor(peerUserId))
    return;
  remoteDesktopView_->setWindowTitle(tr("远程桌面 · %1").arg(peerUserId));
  remoteDesktopView_->beginSession(peerUserId);
  // 首次显示放在主窗所在屏幕，后续连接保留用户调整过的位置和大小。
  if (!remoteDesktopView_->testAttribute(Qt::WA_Resized)) {
    const QRect area = screen()->availableGeometry();
    const QSize size = QSize(1100, 700).boundedTo(area.size() * 0.85);
    remoteDesktopView_->resize(size);
    remoteDesktopView_->move(area.center() - remoteDesktopView_->rect().center());
  }
  raiseRemoteDesktopViewer();
}

void MainWindow::raiseRemoteDesktopViewer() {
  if (!remoteDesktopView_->isSessionVisible()) return;
  if (remoteDesktopView_->isMinimized())
    remoteDesktopView_->setWindowState(remoteDesktopView_->windowState() & ~Qt::WindowMinimized);
  remoteDesktopView_->show();
  remoteDesktopView_->raise();
  remoteDesktopView_->activateWindow();
}

void MainWindow::closeRemoteDesktopViewer() {
  if (remoteInputCapture_) {
    remoteInputCapture_->setEnabled(false);
    remoteInputCapture_->attachTo(nullptr);
  }
  // 状态回调只隐藏窗口。调用 close() 会重复发送停止信令。
  remoteDesktopView_->hide();
  remoteDesktopView_->showIdle();
}

void MainWindow::stopRemoteDesktopForShutdown(
    std::function<void()> completion) {
  if (completion)
    remoteDesktopShutdownCallbacks_.push_back(std::move(completion));
  if (remoteDesktopShutdown_) {
    if (remoteDesktopShutdownComplete_) {
      auto callbacks = std::move(remoteDesktopShutdownCallbacks_);
      remoteDesktopShutdownCallbacks_.clear();
      for (auto &callback : callbacks)
        callback();
    }
    return;
  }
  remoteDesktopShutdown_ = true;

  if (remoteInputCapture_) {
    remoteInputCapture_->setEnabled(false);
    remoteInputCapture_->attachTo(nullptr);
  }

  auto completed = std::make_shared<bool>(false);
  auto completeOnce = [this, completed]() {
    if (*completed)
      return;
    *completed = true;
    remoteDesktopShutdownComplete_ = true;
    auto callbacks = std::move(remoteDesktopShutdownCallbacks_);
    remoteDesktopShutdownCallbacks_.clear();
    for (auto &callback : callbacks)
      callback();
  };

  // SDK 异常时不能让应用永久关不掉；正常情况下 sendText 的回执会更早到。
  QTimer::singleShot(RemoteDesktopStopSendTimeoutMs, this, completeOnce);
  if (remoteDesktop_) {
    remoteDesktop_->stopSession(completeOnce);
  } else {
    completeOnce();
  }
}

void MainWindow::toggleRemoteDesktopControl(const QString &peerUserId) {
  if (!remoteDesktop_ || !remoteDesktopView_)
    return;
  auto *card = remoteDesktopView_->cardFor(peerUserId);
  if (card == nullptr)
    return;

  const bool turningOn = !card->isControlActive();
  if (turningOn && !card->isStreamActive())
    return;
  if (turningOn) {
    if (!remoteInputCapture_) {
      remoteInputCapture_ = std::make_unique<RemoteInputCapture>(
          remoteDesktop_->inputSender(), this);
      // 急停：鼠标被注入动作带偏时，键盘是唯一还点得中的退路。
      connect(remoteInputCapture_.get(),
              &RemoteInputCapture::releaseControlRequested, this, [this] {
                if (!remoteDesktopView_)
                  return;
                for (const QString &peerId :
                     remoteDesktopView_->sessionPeerIds()) {
                  if (remoteDesktopView_->isControlActive(peerId)) {
                    toggleRemoteDesktopControl(peerId);
                  }
                }
              });
    }
    // 一次只控一台：换目标前先把上一台的采集停掉并让它全部放开。
    for (const QString &peerId : remoteDesktopView_->sessionPeerIds()) {
      if (peerId != peerUserId)
        remoteDesktopView_->setControlActive(peerId, false);
    }
    remoteInputCapture_->attachTo(card->renderSurface());
    // 首帧/尺寸回调前这里是空尺寸，capture 会保持空映射且不发送坐标。
    remoteInputCapture_->setRemoteVideoSize(remoteDesktopRemoteVideoSize_);
    remoteInputCapture_->setEnabled(true);
  } else if (remoteInputCapture_) {
    // 关掉时 capture 会自动发一次"全部抬起"，不留悬空按键。
    remoteInputCapture_->setEnabled(false);
    remoteInputCapture_->attachTo(nullptr);
  }
  remoteDesktopView_->setControlActive(peerUserId, turningOn);
}

void MainWindow::applyRemoteDesktopFullScreen(bool fullScreen) {
  // 仅切换观看窗的全屏标志，保留最大化状态及原生子窗口句柄。
  auto state = remoteDesktopView_->windowState();
  if (state.testFlag(Qt::WindowFullScreen) == fullScreen) return;
  remoteDesktopView_->setWindowState(state.setFlag(Qt::WindowFullScreen, fullScreen));
}

void MainWindow::handleRemoteDesktopConsent(const QString &fromUserId) {
  RemoteDesktopConsentDialog dialog(fromUserId,
                                    RemoteDesktop::kConsentTimeoutMs, this);
  const bool accepted = dialog.exec() == QDialog::Accepted;
  remoteDesktop_->resolveConsent(accepted);
}

// 作用：收集当前远程桌面诊断信息并请求导出。
void MainWindow::requestRemoteDiagnostics() {
  const QString peerId = app_.chatState().selectedPeerId();
  if (peerId.isEmpty())
    return;

  // 被采集好友也可以负责排查并接收 A+B 合并报告。
  QList<RemoteIMContact> candidates;
  for (const RemoteIMContact &contact : app_.chatState().contacts()) {
    if (contact.userId == app_.chatState().ownerUserId())
      continue;
    auto candidate = contact;
    if (candidate.userId == peerId)
      candidate.displayName += QStringLiteral(" · 当前会话");
    candidates.append(candidate);
  }
  if (candidates.isEmpty()) {
    AppMessageDialog::show(
        this, AppMessageDialog::Kind::Info, QStringLiteral("远程排障"),
        QStringLiteral("没有可以接收报告的好友。先添加一位好友再试。"));
    return;
  }

  // ChatState 没有按 id 取显示名的接口，从联系人列表里找；找不到就用 id 本身，
  // 不留空——确认框里必须能看出是在排查谁。
  QString peerName = peerId;
  for (const RemoteIMContact &contact : app_.chatState().contacts()) {
    if (contact.userId != peerId)
      continue;
    if (!contact.displayName.isEmpty())
      peerName = contact.displayName;
    break;
  }
  const auto confirmedAccount = app_.client().currentAccount();
  RemoteDiagnosticsDialog dialog(peerName, candidates, this);
  if (dialog.exec() != QDialog::Accepted)
    return;
  if (confirmedAccount != app_.client().currentAccount()) {
    diagnosticsStatusLabel_->setText(QStringLiteral(
        "远程排障：确认期间账号已变更，未发起采集，请重新确认。"));
    diagnosticsStatusLabel_->show();
    return;
  }
  const QString recipientId = dialog.selectedRecipientId();
  if (recipientId.isEmpty())
    return;

  if (!diagnostics_) {
    diagnostics_ = new RemoteDiagnosticsController(&app_, this);
    connect(diagnostics_, &RemoteDiagnosticsController::changed, this,
            &MainWindow::refreshDiagnosticsStatus);
  }
  // 收件人在这里定死，交给控制器锁住——之后用户切到别的聊天也不改收件人。
  diagnostics_->start(peerId, recipientId);
  refreshDiagnosticsStatus();
}

void MainWindow::refreshDiagnosticsStatus() {
  if (!diagnostics_)
    return;
  const QString status = diagnostics_->status();
  if (status.isEmpty())
    return;
  if (diagnosticsStatusLabel_) {
    diagnosticsStatusLabel_->setText(QStringLiteral("远程排障：") + status);
    diagnosticsStatusLabel_->show();
  }
}

void MainWindow::requestRemoteDesktop(QString peerId) {
  if (!remoteDesktop_ || peerId.isEmpty())
    return;

  if (remoteDesktop_->viewerState() != RemoteDesktop::ViewerState::Idle &&
      remoteDesktop_->viewerState() != RemoteDesktop::ViewerState::Failed) {
    if (remoteDesktop_->viewerPeerId() == peerId)
      remoteDesktop_->stopSession();
    return;
  }

  // 弹窗期间可能切换账号或会话。邀请必须发给发现时的账号及明确选择的设备。
  const QString owner = app_.chatState().ownerUserId();
  if (owner.isEmpty() || owner != remoteDesktop_->localUserId())
    return;
  QPointer<MainWindow> self(this);
  QPointer<RemoteDesktopDeviceDialog> chooser =
      new RemoteDesktopDeviceDialog(*remoteDesktop_, peerId, this);
  const int result = chooser->exec();
  if (!self || !chooser)
    return;
  const QString deviceId = chooser->selectedDeviceId();
  chooser->deleteLater();
  if (result != QDialog::Accepted || deviceId.isEmpty() ||
      app_.chatState().ownerUserId() != owner ||
      (peerId != owner && app_.chatState().selectedPeerId() != peerId))
    return;
  remoteDesktop_->requestView(
      peerId, remoteDesktopPasswords_.value(peerId + QLatin1Char('/') + deviceId),
      deviceId);
}

void MainWindow::showConversationContextMenu(const QPoint &pos) {
  if (!conversationList_)
    return;
  QListWidgetItem *item = conversationList_->itemAt(pos);
  if (!item)
    return;
  if (item->data(StudioDeviceRole).isValid()) return;
  if (app_.usesMaiIM()) {
    const auto id = item->data(UserIdRole).toString();
    const bool group = item->data(IsChatGroupRole).toBool();
    const auto room = (group ? QStringLiteral("group:") : QStringLiteral("direct:")) + id;
    QPointer<MainWindow> guard(this);
    ActionPopup actions(this);
    auto* pin = actions.addAction(app_.pinned(room) ? tr("取消置顶") : tr("置顶"));
    auto* mute = actions.addAction(app_.muted(room) ? tr("关闭免打扰") : tr("消息免打扰"));
    QAction* clear = group ? nullptr : actions.addAction(tr("删除消息"));
    MessageContextMenu::applyStyle(actions);
    auto* chosen = actions.exec(conversationList_->viewport()->mapToGlobal(pos));
    if (!guard || !chosen) return;
    if (chosen == pin || chosen == mute) app_.changePreference(id,group,chosen == pin);
    if (chosen == clear) {
      auto* current = conversationList_->itemAt(pos);
      if (current && current->data(UserIdRole).toString()==id) clearMessagesFromItem(current);
    }
    return;
  }
  if (item->data(IsChatGroupRole).toBool()) return;
  conversationList_->setCurrentItem(item);

  QMenu menu(this);
  applyMessageContextMenuStyle(menu);
  QAction *clearAction =
      menu.addAction(makeLineIcon(LineIconKind::Trash, kMenuIconColor),
                     QStringLiteral("删除消息"));
  QAction *selectedAction =
      menu.exec(conversationList_->viewport()->mapToGlobal(pos));
  if (selectedAction == clearAction) {
    clearMessagesFromItem(item);
  }
}

void MainWindow::showContactContextMenu(QListWidget *list, const QPoint &pos) {
  if (!list)
    return;
  QListWidgetItem *item = list->itemAt(pos);
  if (!item || item->data(StudioDeviceRole).isValid())
    return;

  if (item->data(IsGroupHeaderRole).toBool()) {
    showContactGroupContextMenu(list, item, pos);
    return;
  }
  list->setCurrentItem(item);

  QMenu menu(this);
  applyMessageContextMenuStyle(menu);
  // 「移动到分组」只在通讯录页出现：会话列表里的行是会话，不是联系人。
  if (list == contactsList_) {
    appendMoveToGroupMenu(menu, item->data(UserIdRole).toString(),
                          item->data(GroupNameRole).toString());
    menu.addSeparator();
  }
  QAction *deleteAction =
      menu.addAction(makeLineIcon(LineIconKind::Trash, kMenuIconColor),
                     QStringLiteral("删除好友"));
  QAction *selectedAction = menu.exec(list->viewport()->mapToGlobal(pos));
  if (selectedAction == deleteAction) {
    deleteContactFromItem(item);
  }
}

void MainWindow::appendMoveToGroupMenu(QMenu &menu, const QString &userId,
                                       const QString &currentGroup) {
  if (userId.isEmpty())
    return;
  QMenu *submenu = menu.addMenu(QStringLiteral("移动到分组"));
  applyMessageContextMenuStyle(*submenu);

  const QStringList groups = app_.chatState().contactGroups();
  for (const QString &group : groups) {
    QAction *action = submenu->addAction(group);
    action->setCheckable(true);
    action->setChecked(group == currentGroup);
    // 当前分组仍然列出并打勾，只是点不动：只列出别的分组的话，
    // 用户就无从知道这个人现在究竟在哪一组。
    action->setEnabled(group != currentGroup);
    connect(action, &QAction::triggered, this,
            [this, userId, group] { app_.setContactGroup(userId, group); });
  }
  // 「移出分组」是个动作，不是一个叫「未分组」的去处——界面上没有那一节。
  if (!currentGroup.isEmpty()) {
    QAction *ungroup = submenu->addAction(QStringLiteral("移出分组"));
    connect(ungroup, &QAction::triggered, this,
            [this, userId] { app_.setContactGroup(userId, QString()); });
  }
}

void MainWindow::showContactGroupContextMenu(QListWidget *list,
                                             QListWidgetItem *item,
                                             const QPoint &pos) {
  const QString groupName = item->data(GroupNameRole).toString();
  if (groupName.isEmpty())
    return;
  QMenu menu(this);
  applyMessageContextMenuStyle(menu);
  QAction *renameAction = menu.addAction(QStringLiteral("重命名分组"));
  QAction *deleteAction =
      menu.addAction(makeLineIcon(LineIconKind::Trash, kMenuIconColor),
                     QStringLiteral("删除分组"));

  QAction *selected = menu.exec(list->viewport()->mapToGlobal(pos));
  if (!selected)
    return;
  if (selected == renameAction) {
    renameContactGroup(groupName);
  } else if (selected == deleteAction) {
    deleteContactGroup(groupName);
  }
}

void MainWindow::openForwardDialog(const RemoteIMMessage& message, const std::function<bool()>& current) {
    if (!current || !current()) return;
    const QList<RemoteIMContact> contacts = acceptedContacts();
    if (contacts.isEmpty()) {
        AppMessageDialog::show(this, AppMessageDialog::Kind::Info, QStringLiteral("还没有联系人"),
                              QStringLiteral("通讯录是空的，暂时无法转发。"));
        return;
    }
    const QPointer<MainWindow> host(this);
    BroadcastDialog dialog(contacts, {}, QString(), BroadcastDialog::Mode::Forward, this);
    if (dialog.exec() != QDialog::Accepted || !host || !current()) return;
    const QStringList peerIds = dialog.selectedPeerIds();
    if (peerIds.size() != 1) return;
    const QString target = peerIds.first();
    bool stillAccepted = false;
    for (const auto& contact : acceptedContacts())
        stillAccepted |= contact.userId == target;
    if (!current()) return;
    if (!stillAccepted) {
        AppMessageDialog::show(this, AppMessageDialog::Kind::Warning, QStringLiteral("无法转发"),
                              QStringLiteral("联系人关系已变更，请重新选择。"));
        return;
    }
    // The existing IM sender makes a new outgoing message from source content.
    // It never treats a Core message/part ID as a server SDK message ID.
    app_.forwardMessage(message, target);
}

void MainWindow::renameContactGroup(const QString &groupName) {
  if (groupName.isEmpty())
    return;
  bool accepted = false;
  AppTextInputDialog::Options options;
  options.title = QStringLiteral("重命名分组");
  options.initialText = groupName;
  options.placeholder = QStringLiteral("分组名");
  const QString name = AppTextInputDialog::getText(this, options, &accepted);
  if (!accepted)
    return;

  const QString clean = ContactGroups::normalize(name);
  if (clean == groupName)
    return;
  if (!ContactGroups::isAcceptableName(clean)) {
    AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                           QStringLiteral("分组名不可用"),
                           QStringLiteral("分组名不能为空。"));
    return;
  }
  if (!app_.renameContactGroup(groupName, clean)) {
    AppMessageDialog::show(
        this, AppMessageDialog::Kind::Warning, QStringLiteral("改名失败"),
        QStringLiteral("已经有一个叫「%1」的分组了。两个分组不会被合并。")
            .arg(clean));
  }
}

void MainWindow::deleteContactGroup(const QString &groupName) {
  if (groupName.isEmpty())
    return;
  int memberCount = 0;
  for (const RemoteIMContact &contact : app_.chatState().contacts()) {
    if (contact.groupName == groupName)
      ++memberCount;
  }
  // 说清楚人不会丢。不说的话，删一个装着十几个好友的分组是很吓人的操作。
  const QString body =
      memberCount == 0
          ? QStringLiteral("分组「%1」是空的，删除后不影响任何联系人。")
                .arg(groupName)
          : QStringLiteral("删除分组「%1」后，组里的 %2 "
                           "位联系人会直接列在通讯录里，好友本身不会被删除。")
                .arg(groupName)
                .arg(memberCount);
  if (!AppMessageDialog::confirm(this, QStringLiteral("删除分组"), body,
                                 QStringLiteral("删除分组"), true)) {
    return;
  }
  app_.deleteContactGroup(groupName);
}

void MainWindow::clearMessagesFromItem(QListWidgetItem *item) {
  if (!item || item->data(StudioDeviceRole).isValid() || item->data(IsChatGroupRole).toBool())
    return;
  const QString userId = item->data(UserIdRole).toString().trimmed();
  if (userId.isEmpty())
    return;
  const QString displayName = item->data(DisplayNameRole).toString().trimmed();
  if (!AppMessageDialog::confirm(
          this, QStringLiteral("删除消息"),
          QStringLiteral(
              "确定删除与“%1”的全部聊天记录吗？好友会保留，此操作不可恢复。")
              .arg(displayName.isEmpty() ? userId : displayName),
          QStringLiteral("删除"), /*destructive=*/true)) {
    return;
  }
  app_.clearMessagesWith(userId);
}

void MainWindow::deleteContactFromItem(QListWidgetItem *item) {
  if (!item)
    return;
  const QString userId = item->data(UserIdRole).toString().trimmed();
  if (userId.isEmpty())
    return;
  const QString displayName = item->data(DisplayNameRole).toString().trimmed();
  if (!AppMessageDialog::confirm(
          this, QStringLiteral("删除好友"),
          QStringLiteral("确定将“%1”移出好友列表吗？聊天历史会保留。")
              .arg(displayName.isEmpty() ? userId : displayName),
          QStringLiteral("删除"), /*destructive=*/true)) {
    return;
  }
  app_.deleteContact(userId);
}

void MainWindow::deleteSelectedContactFromList(QListWidget *list) {
  if (!list)
    return;
  // 与右键菜单语义一致：会话列表 Delete 只清空聊天记录，删除好友走通讯录。
  if (list == conversationList_) {
    clearMessagesFromItem(list->currentItem());
    return;
  }
  deleteContactFromItem(list->currentItem());
}

QString MainWindow::contactName(const QString &userId) const {
  for (const RemoteIMContact &contact : app_.chatState().contacts()) {
    if (contact.userId == userId)
      return contact.displayName.isEmpty() ? contact.userId
                                           : contact.displayName;
  }
  return userId;
}

void MainWindow::acceptDesktopSignal(const QString &from, const QJsonObject &signal) {
  if (!remoteDesktop_ || from.isEmpty() || signal.isEmpty()) return;
  remoteDesktop_->handleIncomingText(from, RemoteDesktopSignals::signalPrefix() +
      QString::fromUtf8(QJsonDocument(signal).toJson(QJsonDocument::Compact)));
}

void MainWindow::setRemoteDesktopCredentialProvider(RemoteDesktopCredentialProvider provider) {
  if (!remoteDesktop_ || !provider)
    return;
  QPointer<MainWindow> owner(this);
  auto refresh = [owner, provider] {
    if (!owner || !owner->remoteDesktop_)
      return;
    const QString deviceId = owner->remoteDesktop_->localDeviceId();
    provider(deviceId, [owner, deviceId](const QString &userId, const QString &sig,
                                         qint64 expires) {
      if (!owner || !owner->remoteDesktop_ || owner->remoteDesktop_->localDeviceId() != deviceId)
        return;
      owner->remoteDesktop_->setMediaCredential(userId, sig, expires);
    });
  };
  auto *timer = new QTimer(this);
  timer->setInterval(20 * 60 * 1000);
  connect(timer, &QTimer::timeout, this, refresh);
  timer->start();
  refresh();
}

// Studio uses opaque local keys; they are not Tencent contacts. Never send an
// IM directly to an old peer while switching the standard composer to Studio.
QString MainWindow::displayedPeer() const {
  if (!studioMode_) return app_.chatState().selectedPeerId();
  return studio_->selected().isEmpty() ? QString() : "studio/" + studio_->selected();
}
QList<RemoteIMMessage> MainWindow::displayedMessages(const QString& peer) const {
  if (studioMode_) return peer == displayedPeer() ? studio_->messages() : QList<RemoteIMMessage>{};
  return app_.chatState().messagesWith(peer);
}
void MainWindow::setStudioDevicesProvider(StudioSessions::Loader loader) {
  studioLoader_ = std::move(loader);
  const auto human = app_.chatState().ownerUserId();
  studio_->configure(maiChatAccountIdProvider_ ? maiChatAccountIdProvider_() : human, human, studioLoader_);
  if (studioLoader_ && app_.connectionReady()) studio_->refresh();
}
void MainWindow::saveStudioDraft() {
  if (!studioMode_ || restoringComposer_ || studio_->selected().isEmpty() || composerPeerId_ != displayedPeer()) return;
  const auto files = collectComposerAttachments();
  auto text = messageEditor_->toPlainText();
  text.remove(QChar(0xfffc));
  studio_->saveDraft(text, files.isEmpty() ? QString() : files.first().path,
      !files.isEmpty() && files.first().kind == ComposerAttachment::Kind::Image,
      files.isEmpty() ? 0 : files.first().position);
}
void MainWindow::setStudioDirectoryVisible(bool visible) {
  conversationList_->setVisible(!visible);
  myComputerButton_->setVisible(!visible);
  addContactButton_->setVisible(!visible);
  studioRefresh_->setVisible(visible);
  studioPanel_->setVisible(visible);
  if (!visible) {
    studioHeading_->clear();
    studioHeading_->setToolTip({});
  }
}

void MainWindow::openStudio(const QString& device, const QString& recentKey) {
  saveStudioDraft();
  studioFromRecent_ = !recentKey.isEmpty();
  app_.setHumanTypingActive(false);
  app_.chatState().setPeerViewSuspended(true);
  activeGroupId_.clear();
  app_.clearSelectedGroup();
  studioMode_ = true;
  setStudioDirectoryVisible(!studioFromRecent_);
  remoteDesktopButton_->hide();
  setStudioCommands(true);
  contentStack_->setCurrentWidget(messagesPage_);
  if (studioFromRecent_) {
    if (studio_->select(recentKey, device)) {
      messageEditor_->setFocus();
    } else {
      closeStudio();
      showToast(tr("工作站会话已失效，请从通讯录重新选择"), 14, 3200);
    }
  } else {
    studio_->list(device);
  }
  syncNavigationSelection();
}
void MainWindow::closeStudio() {
  if (!studioMode_) return;
  saveStudioDraft();
  studioMode_ = false;
  app_.chatState().setPeerViewSuspended(false);
  studio_->leave();
  studioRenderedText_.clear();
  studioFromRecent_ = false;
  setStudioDirectoryVisible(false);
  refreshContacts();
  setStudioCommands(false);
  remoteDesktopButton_->show();
  chatConversationStack_->setCurrentIndex(activeGroupId_.isEmpty() ? 0 : 1);
  refreshMessages();
  updateRemoteDesktopButton();
}
void MainWindow::updateStudio() {
  if (!studioMode_) {
    refreshContacts();
    if (contentStack_->currentWidget() == contactsPage_) refreshContactDirectory();
    return;
  }
  // The recent entry stays selected in the shared IM list, including
  // when new traffic changes the order. Never replace it with the catalog.
  if (studioFromRecent_) {
    if (studio_->currentDevice().isEmpty() || studio_->selected().isEmpty()) {
      closeStudio();
      return;
    }
    refreshContacts();
    chatConversationStack_->setCurrentIndex(0);
    refreshMessages();
    return;
  }
  if (studio_->currentDevice().isEmpty()) {
    showContactsPage();
    return;
  }
  const auto name = studio_->friendName(studio_->currentDevice(),
                                        maiChatNicknameProvider_ ? maiChatNicknameProvider_() : QString());
  studioHeading_->setText(name);
  studioHeading_->setToolTip(name);
  studioNotice_->setText(studio_->notice());
  studioNotice_->setVisible(!studio_->notice().isEmpty());
  const auto scroll = studioList_->verticalScrollBar()->value();
  studioList_->clear();
  for (const auto& item : studio_->entries()) {
    auto* row = new QListWidgetItem(studioList_);
    row->setData(Qt::UserRole,item.key);
    row->setData(Qt::AccessibleTextRole, item.title + " " + item.detail);
    row->setSizeHint(QSize(0,UiZoom::s(66)));
    auto* content = new QWidget(studioList_);
    content->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* line = new QHBoxLayout(content);
    line->setContentsMargins(12, 6, 12, 6);
    line->setSpacing(UiZoom::s(12));
    line->addWidget(new StudioSessionIcon(item.sessionId, content));
    auto* labels = new QVBoxLayout;
    labels->setSpacing(2);
    auto addLabel = [&](const QString& value, bool secondary) {
      auto* label = new QLabel(value,content);
      label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
      label->setTextFormat(Qt::PlainText);
      if (secondary) {
        UiZoom::setFont(label,UiZoom::TextRole::Metadata,label->font());
        label->setForegroundRole(QPalette::PlaceholderText);
      }
      labels->addWidget(label);
    };
    addLabel(item.title,false);
    if (!item.detail.isEmpty()) addLabel(item.detail,true);
    line->addLayout(labels,1);
    if (item.unread) {
      auto* badge = new QLabel(QString::number(item.unread),content);
      badge->setAlignment(Qt::AlignCenter);
      badge->setStyleSheet("color:white;background:#e23b42;border-radius:10px;padding:2px 6px;");
      line->addWidget(badge);
    }
    studioList_->setItemWidget(row,content);
    if (item.key==studio_->selected()) studioList_->setCurrentItem(row);
  }
  studioList_->verticalScrollBar()->setValue(scroll);
  chatConversationStack_->setCurrentWidget(studio_->selected().isEmpty() ? studioEmpty_ :
                                            chatConversationStack_->widget(0));
  refreshMessages();
}

// Recheck the visible room after each nested popup. No permission decision
// is made from the displayed member list; the service verifies the owner.
void MainWindow::showNativeGroupMenu(const QString& group,QWidget* button,const std::vector<std::string>& members) {
    QPointer<MainWindow> self(this);
    const auto generation=app_.connectionGeneration();
    const auto current=[self,generation,group] {
        return self && self->activeGroupId_==group && self->app_.connectionGeneration()==generation;
    };
    const auto point=button->mapToGlobal(QPoint(0,button->height()));
    ActionPopup menu(button);
    auto* invite=menu.addAction(tr("邀请好友"));
    auto* mute=menu.addAction(tr("禁言一小时"));
    auto* unmute=menu.addAction(tr("解除禁言"));
    auto* leave=menu.addAction(tr("退出群聊"));
    auto* dismiss=menu.addAction(tr("解散群聊"));
    MessageContextMenu::applyStyle(menu);
    auto* choice=menu.exec(point);
    if (!choice || !current()) return;
    IM::ValueCallback<bool> done{
        [self,current](bool){ if (current()) {self->app_.refreshGroups(); self->showToast(tr("群设置已更新"),14,2200);} },
        [self,current](auto,const auto&){if (current()) self->showToast(tr("操作未完成，请检查网络或群权限"),14,3000);}
    };
    const auto id=group.toStdString();
    if (choice==leave || choice==dismiss) {
        const auto title=choice==leave?tr("退出群聊"):tr("解散群聊");
        if (!AppMessageDialog::confirm(this,title,tr("确认对当前群执行此操作？"),title,true) || !current()) return;
        if (choice==leave) app_.imClient().Groups().QuitGroup(id,done);
        else app_.imClient().Groups().DismissGroup(id,done);
        return;
    }
    ActionPopup list(this);
    QMap<QAction*,QString> people;
    const auto add=[&](const QString& peer) {
        if (peer==app_.chatState().ownerUserId()) return;
        QString name=peer;
        for (const auto& c:app_.chatState().contacts()) if (c.userId==peer && !c.displayName.isEmpty()) name=c.displayName;
        people.insert(list.addAction(name),peer);
    };
    if (choice==invite) {
        for (const auto& peer:app_.acceptedFriendIds())
            if (std::find(members.begin(),members.end(),peer.toStdString())==members.end()) add(peer);
    } else for (const auto& peer:members) add(QString::fromStdString(peer));
    if (people.isEmpty()) { showToast(tr("没有可选联系人"),14,2200); return; }
    MessageContextMenu::applyStyle(list);
    const auto selected=people.value(list.exec(point)).toStdString();
    if (selected.empty() || !current()) return;
    if (choice==invite) app_.imClient().Groups().InviteGroupMember(id,{selected},done);
    else if (choice==mute || choice==unmute) app_.imClient().Groups().MuteGroupMember(id,selected,choice==mute?3600:0,done);
}
