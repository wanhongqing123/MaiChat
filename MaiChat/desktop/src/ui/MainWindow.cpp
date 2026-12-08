// 文件作用：桌面端共用界面；MainWindow 负责窗口呈现、输入处理和状态反馈，本文件给出其实现。
// 主要入口：event、updateWindowChromeBackground、closeEvent、eventFilter。
// 直接依赖：diagnostics/PerformanceLog.h、model/ContactGroups.h、model/MessageNotification.h、model/MessageQuote.h；实现与这些接口协作。
#include "ui/UiPalette.h"
#include "ui/MainWindow.h"
#include "ui/MessageContextMenu.h"
#include "agent/DesktopAgentStoragePreparation.h"
#include "ui/DesktopRasterImage.h"
#include "app/DesktopPasswordChangeRequests.h"
#include "diagnostics/PerformanceLog.h"

#include <QMenu>

#include "model/ContactGroups.h"
#include "model/MessageNotification.h"
#include "model/MessageQuote.h"
#include "model/MessageSearch.h"
#include "ui/MessageImageLoader.h"
#include "ui/VideoCircleDialog.h"
#include "ui/CloudDriveDialog.h"
#include "ui/RemoteDiagnosticsDialog.h"
#include "MaiCloudModelCatalog.h"
#if defined(MAICHAT_FFMPEG_IMAGE_DECODE)
#include "MaiImageDecode.h"
#endif
#if defined(MAICHAT_HAS_FFPLAY)
#include "MaiChatTools/DesktopMediaTools.h"
#include "MaiChatTools/DesktopRemoteSessionTools.h"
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
#include <QWheelEvent>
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
#include "ui/AppTextInputDialog.h"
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

#include "remote/TrtcEngine.h"
#include "ui/RemoteDesktopConsentDialog.h"
#include "ui/RemoteDesktopDeviceDialog.h"
#include "ui/RemoteDesktopProxyDialog.h"
#include "ui/RemoteDesktopSessionCard.h"
#include "ui/RemoteDesktopViewPanel.h"
#include "ui/SharingIndicatorBar.h"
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
#include "MaiChatTools/DesktopSessionImBindingTools.h"
#include "MaiSshTool.h"
#include "agent/AgentChatPanel.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentController.h"
#include "agent/AgentSessionList.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/DesktopSessionImBridge.h"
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
// 未分组表头在列表里的 GroupNameRole 用空串——和联系人的 groupName 表示法一致。
// 结果太多时列表本身就没用了，截断并提示收窄关键词。
constexpr int MaxGlobalSearchResults = 60;
// 导航栏与会话栏头部的图标统一用这个尺寸：混用会让一列图标看起来大小不一。
constexpr int kNavIconPixels = 20;
// 桌面端、iOS 和 Android 共用 Tabler 的 24px 视觉网格。
constexpr int kNavRailIconPixels = 24;
constexpr int MessageRowGap = 10;
constexpr int RemoteDesktopStopSendTimeoutMs = 800;

// 分隔线保留在现有行内，避免改变分页边界和消息索引。
void setMessageRowDivider(QWidget *row, bool visible) {
  if (row->property("showMessageDivider").isValid() &&
      row->property("showMessageDivider").toBool() == visible)
    return;
  row->setProperty("showMessageDivider", visible);
  row->layout()->setContentsMargins(0, visible ? UiZoom::s(10) : 0, 0, 0);
  row->style()->unpolish(row);
  row->style()->polish(row);
  row->update();
}

QString imToolGroupMemberKey(const QString &owner, const QString &peer,
                             const QString &messageId) {
  return QString::fromUtf8(QJsonDocument(QJsonArray{owner, peer, messageId})
                              .toJson(QJsonDocument::Compact));
}

QString formatActivityDuration(qint64 seconds) {
  const qint64 value = qMax<qint64>(0, seconds);
  if (value < 60)
    return QStringLiteral("%1秒").arg(value);
  return QStringLiteral("%1分%2秒").arg(value / 60).arg(value % 60);
}

class RemoteIMActivityBubble final : public QWidget {
public:
  explicit RemoteIMActivityBubble(const RemoteIMActivitySignal &signal,
                                  QWidget *parent = nullptr)
      : QWidget(parent), signal_(signal) {
    setObjectName(QStringLiteral("remoteImActivityBubble"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAutoFillBackground(false);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFixedSize(sizeHint());
    // 对齐 iOS ProgressView 的节奏：机器状态用十二段渐隐转圈；人工输入仍按
    // 每四帧推进一个圆点，约 360ms 一步。
    ticker_.setInterval(90);
    connect(&ticker_, &QTimer::timeout, this, [this] {
      phase_ = (phase_ + 1) % 24;
      setAccessibleName(statusText());
      update();
    });
    setAccessibleName(statusText());
    ticker_.start();
  }

  QSize sizeHint() const override {
    return signal_.kind == RemoteIMActivityKind::HumanTyping
               ? QSize(UiZoom::s(74), UiZoom::s(38))
               : QSize(UiZoom::s(300), UiZoom::s(38));
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (signal_.kind == RemoteIMActivityKind::HumanTyping) {
      for (int index = 0; index < 3; ++index) {
        QColor dot(QStringLiteral("#171717"));
        dot.setAlpha(index == (phase_ / 4) % 3 ? 255 : 100);
        painter.setBrush(dot);
        const qreal radius =
            (index == (phase_ / 4) % 3 ? 4.0 : 3.5) * UiZoom::factor();
        const QPointF center(UiZoom::s(25 + index * 13), height() / 2.0);
        painter.drawEllipse(center, radius, radius);
      }
      return;
    }

    // 行布局已经与接收正文左边界对齐；转圈的外沿（含线宽）从这里开始，
    // 不再叠加旧气泡的13px内边距，后方状态文字一起平移以保持原有间隔。
    const QPointF center(UiZoom::s(10), height() / 2.0);
    const qreal innerRadius = UiZoom::s(4);
    const qreal outerRadius = UiZoom::s(9);
    const int activeSpoke = phase_ % 12;
    for (int index = 0; index < 12; ++index) {
      const int trail = (index - activeSpoke + 12) % 12;
      QColor color(QStringLiteral("#171717"));
      color.setAlpha(255 - trail * 16);
      painter.setPen(
          QPen(color, 2.0 * UiZoom::factor(), Qt::SolidLine, Qt::RoundCap));
      const qreal angle =
          qDegreesToRadians(static_cast<qreal>(index * 30 - 90));
      const QPointF direction(qCos(angle), qSin(angle));
      painter.drawLine(center + direction * innerRadius,
                       center + direction * outerRadius);
    }

    QFont font = painter.font();
    font.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(UiPalette::resolveColor(QColor(QStringLiteral("#171717"))));
    painter.drawText(
        QRectF(UiZoom::s(29), 0, width() - UiZoom::s(37), height()),
        Qt::AlignVCenter | Qt::AlignLeft, statusText());
  }

private:
  QString statusText() const {
    const qint64 startedAt = signal_.startedAtMs > 0
                                 ? signal_.startedAtMs
                                 : QDateTime::currentMSecsSinceEpoch();
    const qint64 elapsedSeconds = qMax<qint64>(
        0, (QDateTime::currentMSecsSinceEpoch() - startedAt) / 1000);
    const qint64 taskStartedAt =
        signal_.taskStartedAtMs > 0 ? signal_.taskStartedAtMs : startedAt;
    const qint64 taskElapsedSeconds =
        qMax(elapsedSeconds,
             (QDateTime::currentMSecsSinceEpoch() - taskStartedAt) / 1000);
    QString title;
    switch (signal_.kind) {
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
      return QString();
    }
    return QStringLiteral("%1%2，任务总耗时%3")
        .arg(title, formatActivityDuration(elapsedSeconds),
             formatActivityDuration(taskElapsedSeconds));
  }

  RemoteIMActivitySignal signal_;
  QTimer ticker_;
  int phase_ = 0;
};

// IM 的消息正文。**和 AI 助手页是同一套渲染**：都走 MarkdownDocument →
// MarkdownLayout → 自己画，共用一份 MarkdownTheme。
//
// 原来这里是 QTextBrowser：MarkdownRenderer 出一段 HTML，交给 QTextDocument
// 排。 那条路有两个绕不过去的问题——
//
//   外观受限   QTextDocument 只认 CSS 的一个子集：行内 padding、块级圆角、
//              border-left、复选框全都没有。代码块和引用块只能拿表格去模拟。
//   两套皮肤   AI 页换成自绘之后，同一段 markdown 在两边长得不一样，
//              而且改一边另一边不会跟着变。
//
// 这个类现在只负责「IM 特有的那几件事」：右键菜单、回复/转发、复制原始数据、
// 把时间戳接在正文末尾、以及按宽度定高。画字的活全在 MarkdownLabel 里。
class MarkdownMessageView final : public MarkdownLabel {
public:
  explicit MarkdownMessageView(QWidget *parent = nullptr)
      : MarkdownLabel(parent) {
    setObjectName(QStringLiteral("messageMarkdownView"));
    setTheme(MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first()));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // 链接点开走系统浏览器，和原来 setOpenExternalLinks(true) 一样。
    connect(this, &MarkdownLabel::linkActivated, this,
            [](const QString &href) { QDesktopServices::openUrl(QUrl(href)); });

    copyOriginalDataAction_ = new QAction(QStringLiteral("复制原始数据"), this);
    copyOriginalDataAction_->setObjectName(
        QStringLiteral("copyOriginalDataAction"));
    connect(copyOriginalDataAction_, &QAction::triggered, this,
            [this]() { QApplication::clipboard()->setText(markdown()); });
  }

  void setMessageMarkdown(const QString &markdown,
                          const QString &timestamp = {}) {
    setProperty("messageTimestamp", timestamp);
    // 时间戳接在正文最后一行的末尾，不另起一行——另起一行的话，
    // 一条「好」这样的单行消息会凭空多出一整行高。
    setTrailingNote(timestamp.isEmpty()
                        ? QString()
                        : QStringLiteral("  \u00b7 ") + timestamp,
                    UiPalette::resolveColor(QColor(QStringLiteral("#171717"))), UiZoom::textPixels(UiZoom::TextRole::Metadata));
    setMarkdown(markdown);
    updateContentHeight();
  }

protected:
  void resizeEvent(QResizeEvent *event) override {
    MarkdownLabel::resizeEvent(event);
    updateContentHeight();
  }

  // 替换原生英文右键菜单（Copy/Copy Link Location/Select All），
  // 换成与图片/文件气泡一致的飞书式中文菜单。定义在辅助函数之后（见文件下方）。
  void contextMenuEvent(QContextMenuEvent *event) override;

public:
  // 「回复」由 MainWindow 注入：这个视图本身不知道自己渲染的是哪条消息，
  // 把消息塞进来会让它依赖整个消息模型，不如只收一个回调。
  void setReplyHandler(std::function<void()> handler) {
    replyHandler_ = std::move(handler);
  }
  void setForwardHandler(std::function<void()> handler) {
    forwardHandler_ = std::move(handler);
  }

private:
  QAction *copyOriginalDataAction_ = nullptr;
  std::function<void()> replyHandler_;
  std::function<void()> forwardHandler_;

  void updateContentHeight() {
    // 按**自己的宽度**量。原来这里有个 120 的下限（从 QTextBrowser
    // 那版抄来的）， 后果是部件还没拿到真实宽度时先按 120
    // 量一次，拿到之后再排一次—— 每条消息白排一次版。MarkdownLabel
    // 自己有下限，这里不用再兜。
    const int wanted = qMax(UiZoom::s(20), heightForWidth(width()));
    if (height() == wanted && minimumHeight() == wanted)
      return;
    setFixedHeight(wanted);
    updateGeometry();
  }
};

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
    if (index.data(IsChatGroupRole).toBool()) {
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
                            previewRect.top(), badgeWidth, badgeHeight);
      painter->setPen(Qt::NoPen);
      painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#c62828"))));
      painter->drawRoundedRect(badgeRect, badgeHeight / 2.0, badgeHeight / 2.0);
      painter->setFont(badgeFont);
      painter->setPen(Qt::white);
      painter->drawText(badgeRect, Qt::AlignCenter, badgeText);
      clippedPreviewRect.setRight(badgeRect.left() - UiZoom::s(8));
    }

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
    if (!drawRemoteAvatar(painter, avatarRect, avatarUrl, UiZoom::s(8),
                          const_cast<QWidget *>(option.widget))) {
      const qreal dpr =
          option.widget ? option.widget->devicePixelRatioF() : 1.0;
      painter->drawPixmap(
          avatarRect.topLeft(),
          defaultContactAvatar(userId, avatarRect.width(), dpr));
    }

    const int textLeft = avatarRect.right() + UiZoom::s(14);
    const QRect nameRect(textLeft, rowRect.top(),
                         rowRect.right() - textLeft - UiZoom::s(12),
                         rowRect.height());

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

class ClickableImageLabel final : public QLabel {
public:
  explicit ClickableImageLabel(QString imagePath,
                               std::function<void(const QString &, QWidget *)> onClick,
                               QWidget *parent = nullptr)
      : QLabel(parent), imagePath_(std::move(imagePath)),
        onClick_(std::move(onClick)) {
    setCursor(Qt::PointingHandCursor);
  }

protected:
  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && onClick_) {
      onClick_(imagePath_, this);
      event->accept();
      return;
    }
    QLabel::mouseReleaseEvent(event);
  }

private:
  QString imagePath_;
  std::function<void(const QString &, QWidget *)> onClick_;
};

enum class LineIconKind {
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
};

int lineIconKindValue(LineIconKind kind) { return static_cast<int>(kind); }

LineIconKind lineIconKindFromValue(int value) {
  switch (static_cast<LineIconKind>(value)) {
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
  case LineIconKind::Preview: {
    // 眼睛：上下两条弧线 + 瞳孔。
    QPainterPath eye;
    eye.moveTo(8, 24);
    eye.quadTo(24, 8, 40, 24);
    eye.moveTo(8, 24);
    eye.quadTo(24, 40, 40, 24);
    painter.drawPath(eye);
    painter.drawEllipse(QRectF(19, 19, 10, 10));
    break;
  }
  case LineIconKind::Download:
    // 下载：箭头落进托盘。
    painter.drawLine(QPointF(24, 9), QPointF(24, 27));
    painter.drawLine(QPointF(16, 20), QPointF(24, 28));
    painter.drawLine(QPointF(32, 20), QPointF(24, 28));
    painter.drawPolyline(QPolygonF(
        {QPointF(9, 30), QPointF(9, 37), QPointF(39, 37), QPointF(39, 30)}));
    break;
  case LineIconKind::Link:
    // 链接：斜向两节链环。
    painter.save();
    painter.translate(24, 24);
    painter.rotate(-45);
    painter.drawRoundedRect(QRectF(-17, -6, 19, 12), 6, 6);
    painter.drawRoundedRect(QRectF(-2, -6, 19, 12), 6, 6);
    painter.restore();
    break;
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
  case LineIconKind::Forward:
    painter.drawPolyline(QPolygonF({
        QPointF(27, 10),
        QPointF(40, 22),
        QPointF(27, 34),
    }));
    painter.drawLine(QPointF(39, 22), QPointF(20, 22));
    {
      QPainterPath bend;
      bend.moveTo(QPointF(20, 22));
      bend.cubicTo(QPointF(12, 22), QPointF(9, 28), QPointF(8, 38));
      painter.drawPath(bend);
    }
    break;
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
void MarkdownMessageView::contextMenuEvent(QContextMenuEvent *event) {
  ActionPopup menu(this);
  const QString anchor = linkAt(event->pos());
  QAction *replyAction =
      replyHandler_ ? menu.addAction(MessageContextMenu::icon(MessageContextMenu::Icon::Reply),
                                     QStringLiteral("回复")) : nullptr;
  QAction *forwardAction =
      forwardHandler_
          ? menu.addAction(makeLineIcon(LineIconKind::Forward, kMenuIconColor),
                           QStringLiteral("转发"))
          : nullptr;
  if (replyAction != nullptr || forwardAction != nullptr)
    menu.addSeparator();
  QAction *copyAction = menu.addAction(
      makeLineIcon(LineIconKind::Copy, kMenuIconColor), QStringLiteral("复制"));
  copyOriginalDataAction_->setIcon(
      makeLineIcon(LineIconKind::Copy, kMenuIconColor));
  menu.addAction(copyOriginalDataAction_);
  QAction *copyLinkAction =
      anchor.isEmpty()
          ? nullptr
          : menu.addAction(makeLineIcon(LineIconKind::Link, kMenuIconColor),
                           QStringLiteral("复制链接"));
  menu.addSeparator();
  QAction *selectAllAction =
      menu.addAction(makeLineIcon(LineIconKind::SelectAll, kMenuIconColor),
                     QStringLiteral("全选"));
  MessageContextMenu::applyStyle(menu);
  const QPointer<MarkdownMessageView> guard(this);
  QAction *chosen = menu.exec(event->globalPos());
  if (!guard) return;
  if (replyAction != nullptr && chosen == replyAction) {
    replyHandler_();
  } else if (forwardAction != nullptr && chosen == forwardAction) {
    forwardHandler_();
  } else if (chosen == copyAction) {
    // 没选中就整条复制，和原来 QTextBrowser 版本一致。
    if (hasSelection()) {
      copySelection();
    } else {
      QApplication::clipboard()->setText(plainText());
    }
  } else if (copyLinkAction != nullptr && chosen == copyLinkAction) {
    QApplication::clipboard()->setText(anchor);
  } else if (chosen == selectAllAction) {
    selectAll();
  }
}

struct SlashCommandDefinition {
  QString command;
  QString label;
  QString objectName;
};

QList<SlashCommandDefinition> slashCommandDefinitions() {
  return {
      {QStringLiteral("/status"), QStringLiteral("查看状态"),
       QStringLiteral("slashCommandButton_status")},
      {QStringLiteral("/plan"), QStringLiteral("切换 Plan"),
       QStringLiteral("slashCommandButton_plan")},
      {QStringLiteral("/build"), QStringLiteral("切换 Build"),
       QStringLiteral("slashCommandButton_build")},
      {QStringLiteral("/models"), QStringLiteral("模型列表"),
       QStringLiteral("slashCommandButton_models")},
      {QStringLiteral("/model "), QStringLiteral("模型/推理"),
       QStringLiteral("slashCommandButton_model")},
      {QStringLiteral("/goal "), QStringLiteral("管理 Goal"),
       QStringLiteral("slashCommandButton_goal")},
      {QStringLiteral("/btw "), QStringLiteral("子任务"),
       QStringLiteral("slashCommandButton_btw")},
      {QStringLiteral("/diff "), QStringLiteral("仓库 Diff"),
       QStringLiteral("slashCommandButton_diff")},
      {QStringLiteral("/interrupt"), QStringLiteral("中断任务"),
       QStringLiteral("slashCommandButton_interrupt")},
      {QStringLiteral("/compact"), QStringLiteral("压缩上下文"),
       QStringLiteral("slashCommandButton_compact")},
      {QStringLiteral("/clear"), QStringLiteral("清空上下文"),
       QStringLiteral("slashCommandButton_clear")},
      {QStringLiteral("/help"), QStringLiteral("命令帮助"),
       QStringLiteral("slashCommandButton_help")},
  };
}

QString deliveryStatusIndicator(RemoteIMMessageStatus status) {
  switch (status) {
  case RemoteIMMessageStatus::Pending:
  case RemoteIMMessageStatus::Sent:
  case RemoteIMMessageStatus::Received:
    return QString();
  case RemoteIMMessageStatus::Failed:
    return QStringLiteral("!");
  }
  return QString();
}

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

// 输入框里内联附件的资源名前缀：QTextEdit
// 只认得住一个「资源名」，把类型编码进去 是这里区分图片 / 文件 /
// 视频的唯一手段（图片没有前缀，资源名就是原路径）。
const QString kComposerFilePrefix = QStringLiteral("pending-file://");
const QString kComposerVideoPrefix = QStringLiteral("pending-video://");

bool isHtmlFile(const RemoteIMFileAttachment &attachment) {
  const QString mimeType = attachment.mimeType.toLower();
  const QString fileName = attachment.fileName.toLower();
  return mimeType.contains(QStringLiteral("html")) ||
         fileName.endsWith(QStringLiteral(".html")) ||
         fileName.endsWith(QStringLiteral(".htm"));
}

bool isGitDiffFile(const RemoteIMFileAttachment &attachment) {
  const QString fileName = attachment.fileName.toLower();
  const QRegularExpression pattern(QStringLiteral("-([0-9a-f]{64})\\.html$"));
  return isHtmlFile(attachment) &&
         fileName.startsWith(QStringLiteral("remote-im-diff-")) &&
         pattern.match(fileName).hasMatch();
}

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

bool isMarkdownFile(const RemoteIMFileAttachment &attachment) {
  const QString mimeType = attachment.mimeType.toLower();
  const QString fileName = attachment.fileName.toLower();
  return mimeType.contains(QStringLiteral("markdown")) ||
         fileName.endsWith(QStringLiteral(".md")) ||
         fileName.endsWith(QStringLiteral(".markdown"));
}

bool isPdfFile(const RemoteIMFileAttachment &attachment) {
  return attachment.mimeType.compare(QStringLiteral("application/pdf"),
                                     Qt::CaseInsensitive) == 0 ||
         attachment.fileName.endsWith(QStringLiteral(".pdf"),
                                      Qt::CaseInsensitive);
}

// 视频走 IM 的视频消息发出去，但本地回显仍存成文件附件（本地库还没有视频列）。
// 气泡靠 MIME/扩展名认出来，显示成视频卡片而不是一张「文档」卡。
bool isVideoFile(const RemoteIMFileAttachment &attachment) {
  const QString mimeType = attachment.mimeType.toLower();
  const QString fileName = attachment.fileName.toLower();
  return mimeType.startsWith(QStringLiteral("video/")) ||
         fileName.endsWith(QStringLiteral(".mp4")) ||
         fileName.endsWith(QStringLiteral(".mov"));
}

// 仅 md/html 文档支持内嵌预览；其余是普通文件，点击/菜单走「另存为」。
bool isPreviewableDocument(const RemoteIMFileAttachment &attachment) {
  return isHtmlFile(attachment) || isMarkdownFile(attachment) ||
         isPdfFile(attachment);
}

QString fileSizeText(qint64 bytes) {
  if (bytes <= 0)
    return QString();
  if (bytes < 1024)
    return QStringLiteral("%1 B").arg(bytes);
  if (bytes < 1024 * 1024)
    return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
  if (bytes < qint64(1024) * 1024 * 1024) {
    return QStringLiteral("%1 MB").arg(
        QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
  }
  return QStringLiteral("%1 GB").arg(
      QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2));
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
AgentController::ModelConfig loadAgentModelConfig(
    const QHash<QString, QString>& modelKeys) {
  AgentController::ModelConfig config;

  QSettings settings;
  config.modelName = QStringLiteral("deepseek-flash");
  config.reasoningEffort = settings.value(
      QStringLiteral("agent/reasoningEffort"), QStringLiteral("high")).toString();
  if (config.reasoningEffort != QStringLiteral("low") &&
      config.reasoningEffort != QStringLiteral("max"))
    config.reasoningEffort = QStringLiteral("high");
  config.wire = MaiWireApi::Responses;
  config.baseUrl = QStringLiteral("https://api.deepseek.com");
  config.apiKey = modelKeys.value(QStringLiteral("deepseek"));
  config.glmApiKey = modelKeys.value(QStringLiteral("glm"));
  config.miniMaxApiKey = modelKeys.value(QStringLiteral("minimax"));
  const QString policy = settings
                             .value(QStringLiteral("agent/approvalPolicy"),
                                    QStringLiteral("on_request"))
                             .toString();
  config.approvalPolicy = policy == QStringLiteral("never")
                              ? MaiApprovalPolicy::Never
                          : policy == QStringLiteral("unless_trusted")
                              ? MaiApprovalPolicy::UnlessTrusted
                              : MaiApprovalPolicy::OnRequest;
  return config;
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
    : MainWindow(app, 0, {}, {}, parent) {}

MainWindow::MainWindow(RemoteIMApplication& app, DesktopScreenCaptureControl& captureControl,
                       QWidget* parent)
    : MainWindow(app, 0, {}, {}, parent, &captureControl) {}

MainWindow::MainWindow(RemoteIMApplication &app, int imSdkAppId,
                       QWidget *parent)
    : MainWindow(app, imSdkAppId, {}, {}, parent) {}

MainWindow::MainWindow(
    RemoteIMApplication &app, int imSdkAppId,
    std::function<QString()> arkApiKeyProvider,
    std::function<QPair<QString, QString>()> wanCredentialsProvider,
    QWidget *parent, DesktopScreenCaptureControl* captureControl,
    std::unique_ptr<MaiSessionStore> preparedStore,
    std::function<QPair<QString, QString>()> initialMediaAccess,
    std::function<DesktopVideoCircleAccess()> initialVideoAccess)
    : QMainWindow(parent), app_(app), imSdkAppId_(imSdkAppId),
      arkApiKeyProvider_(std::move(arkApiKeyProvider)),
      wanCredentialsProvider_(std::move(wanCredentialsProvider)),
      notificationTracker_(QDateTime::currentMSecsSinceEpoch()) {
  preparedAgentStore_ = std::move(preparedStore);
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
            // macOS 从“辅助功能”设置切回来后立即刷新授权状态。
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
  // QObject destroys children after this body. The bridge must release its
  // controller subscriptions while that borrowed controller is still alive.
  delete sessionImBridge_;
  sessionImBridge_ = nullptr;
}

void MainWindow::prepareForAccountDisconnect(std::function<void()> completion) {
  accountDisconnectPending_ = true;
  if (sessionImBridge_) sessionImBridge_->suspend();
  if (passwordChangeRequests_) passwordChangeRequests_->cancelForAccountChange();
  ++videoCircleProbeGeneration_;
  videoCircleAvailable_ = false;
  ++cloudDriveProbeGeneration_;
  cloudDriveAvailable_ = false;
  if (agentPanel_) agentPanel_->setCloudDriveAvailable(false);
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
    // Refresh the shared binding and console slots after the ordinary composer
    // layout pass; neither action maintains a separate manual position.
    QTimer::singleShot(0, this, [this] { positionSessionBindingEntry(); });
  }
  // Local Send/Return uses the ordinary controller. The persistent Session
  // binding remains active; the bridge tracks typed Core commits and Stop.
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
  if (messageScroll_ && watched == messageScroll_->viewport() && event->type() == QEvent::Wheel) {
    const auto* wheel = static_cast<QWheelEvent*>(event);
    if (wheel->angleDelta().y() < 0 || wheel->pixelDelta().y() < 0) cancelEarlierMessages();
    if (wheel->angleDelta().y() > 0 || wheel->pixelDelta().y() > 0) {
      const QString peer = renderedPeerId_;
      QTimer::singleShot(0, this, [this, peer] {
        if (peer == renderedPeerId_) requestEarlierMessages(false);
      });
    }
  }
  if (messageScroll_ && watched == messageScroll_->viewport() &&
      event->type() == QEvent::Resize) {
    // 校准实际视口宽度后再让子控件绘制。延后到零时定时器会让首帧仍使用
    // 构造时的窄上限，附件即使有最小尺寸也会被气泡裁成细条。
    updateMessageBubbleWidths();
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
       {messageNavButton_, cloudNavButton_, agentNavButton_,
        contactsNavButton_, settingsNavButton_, preferencesNavButton_}) {
    navButton->setIconSize(QSize(kNavRailIconPixels, kNavRailIconPixels));
  }
  applyNavButtonIcon(messageNavButton_, true);
  applyNavButtonIcon(cloudNavButton_, false);
  applyNavButtonIcon(agentNavButton_, false);
  applyNavButtonIcon(contactsNavButton_, false);
  applyNavButtonIcon(settingsNavButton_, false);
  applyNavButtonIcon(preferencesNavButton_, false);
  navLayout->addWidget(messageNavButton_);
  navLayout->addWidget(cloudNavButton_);
  navLayout->addWidget(agentNavButton_);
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
      QStringLiteral("发起群聊、添加朋友或处理好友申请"));
  addContactButton_->setCursor(Qt::PointingHandCursor);
  // 消息顶栏只保留一个加号，好友申请在同一菜单中处理，避免重复占用标题空间。
  conversationHeader->addStretch(1);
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
  auto *headerLayout = new QHBoxLayout(header);
  headerLayout->setContentsMargins(28, 8, 28, 8);
  headerLayout->setSpacing(12);
  titleLabel_ = new QLabel(header);
  titleLabel_->setObjectName(QStringLiteral("chatTitle"));
  headerLayout->addWidget(titleLabel_, 1);
  // 远程桌面入口：跟着当前会话走——正在跟谁聊天就远程谁，无需另选设备。
  remoteDesktopButton_ = makeHeaderIconButton(
      LineIconKind::Screen, QStringLiteral("远程桌面"), header);
  remoteDesktopButton_->setObjectName(QStringLiteral("remoteDesktopButton"));
  connect(remoteDesktopButton_, &QPushButton::clicked, this,
          &MainWindow::requestRemoteDesktop);
  headerLayout->addWidget(remoteDesktopButton_);
  remoteViewerReturnButton_ = makeHeaderIconButton(
      LineIconKind::Screen, QStringLiteral("查看远程画面"), header);
  remoteViewerReturnButton_->setObjectName(
      QStringLiteral("remoteViewerReturnButton"));
  remoteViewerReturnButton_->hide();
  connect(remoteViewerReturnButton_, &QPushButton::clicked, this,
          &MainWindow::showRemotePage);
  headerLayout->addWidget(remoteViewerReturnButton_);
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
  messageLayout_->setContentsMargins(28, 22, 28, 22);
  messageLayout_->setSpacing(14);
  messageScroll_->setWidget(messageContainer_);
  connect(messageScroll_->verticalScrollBar(), &QAbstractSlider::valueChanged, this, [this](int value) {
    if (!adjustingMessageBottom_ && value < messageScroll_->verticalScrollBar()->maximum())
      followingMessageBottom_ = false;
  });
  // 按住滑块时不改变滚动范围；松手后才按新的阅读位置继续预取。
  connect(messageScroll_->verticalScrollBar(), &QAbstractSlider::sliderPressed,
          this, &MainWindow::cancelEarlierMessages);
  connect(messageScroll_->verticalScrollBar(), &QAbstractSlider::sliderReleased, this,
          [this] { requestEarlierMessages(false); });
  connect(messageScroll_->verticalScrollBar(), &QAbstractSlider::actionTriggered, this,
          [this](int) {
            auto* bar = messageScroll_->verticalScrollBar();
            const int before = bar->value();
            if (bar->sliderPosition() > before) cancelEarlierMessages();
            const QString peer = renderedPeerId_;
            QTimer::singleShot(0, this, [this, before, peer] {
              if (peer == renderedPeerId_ && messageScroll_->verticalScrollBar()->value() < before)
                requestEarlierMessages(false);
            });
          });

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
  commandButton_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
  UiZoom::setStyle(commandButton_, QStringLiteral(
      "QPushButton{background:transparent;border:0;border-radius:8px;color:#"
      "737373;"
      "font-size: @title;padding:0;}QPushButton:hover{background:#f0f0f0;}"
      "QPushButton:pressed{background:#dedede;}"));
  static_cast<ComposerTextEdit *>(messageEditor_)
      ->setSecondaryLeadingAction(commandButton_);
  commandMenu_ = new QMenu(commandButton_);
  commandMenu_->setObjectName(QStringLiteral("composerCommandMenu"));
  applyMessageContextMenuStyle(*commandMenu_);
  for (const SlashCommandDefinition &definition : slashCommandDefinitions()) {
    QAction *action =
        commandMenu_->addAction(definition.command.trimmed() +
                                QStringLiteral("    ") + definition.label);
    action->setObjectName(definition.objectName);
    connect(
        action, &QAction::triggered, this,
        [this, command = definition.command] { sendSlashCommand(command); });
  }

  sessionBindingButton_ = new QPushButton(messageEditor_);
  sessionBindingButton_->setObjectName(QStringLiteral("composerSessionBindingButton"));
  sessionBindingButton_->setAccessibleName(QStringLiteral("绑定创作中心会话"));
  sessionBindingButton_->setToolTip(QStringLiteral("绑定创作中心会话"));
  // The sole assistant entry reuses iOS's three-sparkles identity. Binding
  // selects an existing Session; it does not start a separate suggestion model.
  sessionBindingButton_->setIcon(QIcon(QStringLiteral(":/maichat/icons/ai-sparkles.svg")));
  sessionBindingButton_->setIconSize(QSize(UiZoom::s(21), UiZoom::s(21)));
  sessionBindingButton_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
  sessionBindingButton_->setCursor(Qt::PointingHandCursor);
  sessionBindingButton_->setCheckable(true);
  UiZoom::setStyle(sessionBindingButton_, QStringLiteral(
      "QPushButton{background:rgba(23,23,23,23);border:0;border-radius:10px;padding:0;}"
      "QPushButton:hover{background:rgba(23,23,23,38);}"
      "QPushButton:checked{background:rgba(23,23,23,51);}"));
  connect(sessionBindingButton_, &QPushButton::clicked, this, &MainWindow::openSessionBindingDialog);
  static_cast<ComposerTextEdit *>(messageEditor_)->setLeadingAction(sessionBindingButton_);
  positionSessionBindingEntry();

  sessionBindingBar_ = new QWidget(composer);
  sessionBindingBar_->setObjectName(QStringLiteral("imSessionBindingBar"));
  auto* bindingRow = new QHBoxLayout(sessionBindingBar_);
  bindingRow->setContentsMargins(UiZoom::s(10), UiZoom::s(5), UiZoom::s(6), UiZoom::s(5));
  bindingRow->setSpacing(UiZoom::s(8));
  sessionBindingName_ = new QLabel(sessionBindingBar_);
  sessionBindingName_->setObjectName(QStringLiteral("imSessionBindingName"));
  sessionBindingName_->setTextFormat(Qt::PlainText);
  sessionBindingName_->setWordWrap(true);
  sessionBindingName_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  sessionBindingUnbind_ = new QPushButton(QStringLiteral("解除绑定"), sessionBindingBar_);
  sessionBindingUnbind_->setObjectName(QStringLiteral("imSessionBindingUnbind"));
  sessionBindingUnbind_->setCursor(Qt::PointingHandCursor);
  bindingRow->addWidget(sessionBindingName_, 1);
  bindingRow->addWidget(sessionBindingUnbind_);
  UiZoom::setStyle(sessionBindingBar_, QStringLiteral(
      "QWidget#imSessionBindingBar{background:#f5f5f5;border:1px solid #ededed;border-radius:8px;}"
      "QLabel#imSessionBindingName{background:transparent;color:#171717;font-size:@metadata;}"
      "QPushButton#imSessionBindingUnbind{background:transparent;border:0;color:#171717;"
      "font-size:@metadata;padding:4px 6px;}"
      "QPushButton#imSessionBindingUnbind:hover{background:#ededed;border-radius:5px;}"));
  connect(sessionBindingUnbind_, &QPushButton::clicked, this, [this] {
    if (sessionImBridge_) sessionImBridge_->unbind(app_.chatState().selectedPeerId());
  });
  sessionBindingBar_->hide();
  composerLayout->addWidget(sessionBindingBar_);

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
  groupLayout->addWidget(groupHeader);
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
  groupLoadEarlierButton_ = new QPushButton(QStringLiteral("加载更早消息"), groupMessageContainer_);
  groupLoadEarlierButton_->setObjectName(QStringLiteral("groupLoadEarlierButton"));
  groupLoadEarlierButton_->setFlat(true);
  groupLoadEarlierButton_->setCursor(Qt::PointingHandCursor);
  UiPalette::setStyleSheet(groupLoadEarlierButton_, QStringLiteral("color:#171717; padding:8px;"));
  groupMessageLayout_->addWidget(groupLoadEarlierButton_, 0, Qt::AlignHCenter);
  groupMessageLayout_->addStretch(1);
  groupMessageScroll_->setWidget(groupMessageContainer_);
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
        if (!openCloudVideo(display, std::move(source)))
          showToast(QStringLiteral("视频无法播放"), 13, 3000);
      }, cloudDrivePage_, {}, true);
  cloudDriveDialog_->setErrorHandler([this](const QString& error) {
    showToast(error, 13, 4000);
  });
  cloudDriveLayout->addWidget(cloudDriveDialog_);

  // 远程桌面页：画面在应用内展示，不弹独立窗口。
  remotePage_ = new QWidget(contentStack_);
  remotePage_->setObjectName(QStringLiteral("remotePage"));
  auto *remoteLayout = new QVBoxLayout(remotePage_);
  remoteLayout->setContentsMargins(0, 0, 0, 0);
  remoteLayout->setSpacing(0);
  remoteDesktopView_ = new RemoteDesktopViewPanel(remotePage_);
  remoteLayout->addWidget(remoteDesktopView_);
  connect(remoteDesktopView_, &RemoteDesktopViewPanel::fullScreenChanged, this,
          &MainWindow::applyRemoteDesktopFullScreen);
  connect(remoteDesktopView_, &RemoteDesktopViewPanel::controlToggleRequested,
          this, &MainWindow::toggleRemoteDesktopControl);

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
  contentStack_->addWidget(remotePage_);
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
        #messagesNavButton, #cloudNavButton, #agentNavButton,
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
        #agentNavButton[selected="false"]:hover, #contactsNavButton[selected="false"]:hover,
        #settingsNavButton[selected="false"]:hover, #preferencesNavButton[selected="false"]:hover {
            background: #ededed;
        }
        #messagesNavButton[selected="true"], #cloudNavButton[selected="true"],
        #agentNavButton[selected="true"], #contactsNavButton[selected="true"],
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
            font-size: @title;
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
          [this] { refresh(); });
  connect(&app_, &RemoteIMApplication::groupsChanged, this, [this] {
    refreshContacts();
    refreshGroupConversation();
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
        if (connected) restoreSessionBindings();
        refreshSessionBinding();
      });
  updateAvatarConnection(app_.isConnected());
  connect(&app_, &RemoteIMApplication::acceptedFriendsChanged, this, [this] {
    restoreSessionBindings();
    refreshSessionBinding();
  });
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
  connect(groupLoadEarlierButton_, &QPushButton::clicked, this, [this] {
    if (!activeGroupId_.isEmpty()) app_.loadEarlierGroupMessages(activeGroupId_);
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
  connect(agentNavButton_, &QPushButton::clicked, this,
          [this] { showAgentPage(); });
  connect(contentStack_, &QStackedWidget::currentChanged, this,
          [this] { syncNavigationSelection(); });
  connect(sendButton_, &QPushButton::clicked, this,
          [this] { sendCurrentText(); });
  connect(messageEditor_, &QTextEdit::textChanged, this, [this] {
    RemoteDiagnostics::PerformanceSpan performance("composer-change");
    updateComposerState();
    app_.setHumanTypingActive(messageEditor_->hasFocus() &&
                              !messageEditor_->toPlainText().isEmpty());
  });
  connect(&app_, &RemoteIMApplication::activityChanged, this,
          [this](const QString &peerId) {
            if (peerId != app_.chatState().selectedPeerId())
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
            if (current->data(IsChatGroupRole).toBool()) {
              openGroupConversation(current->data(UserIdRole).toString());
              return;
            }
            activeGroupId_.clear();
            app_.clearSelectedGroup();
            chatConversationStack_->setCurrentIndex(0);
            const QString userId = current->data(Qt::UserRole).toString();
            if (userId.isEmpty())
              return;
            if (userId != app_.chatState().selectedPeerId()) {
              app_.selectPeer(userId);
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
  refreshSessionBinding();
}

void MainWindow::refreshSelectedConversation() {
  activeGroupId_.clear();
  app_.clearSelectedGroup();
  chatConversationStack_->setCurrentIndex(0);
  const QString selectedPeer = app_.chatState().selectedPeerId();
  {
    QSignalBlocker blocker(conversationList_);
    for (int row = 0; row < conversationList_->count(); ++row) {
      QListWidgetItem *item = conversationList_->item(row);
      if (item->data(UserIdRole).toString() != selectedPeer)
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
  groupLoadEarlierButton_->setVisible(app_.hasEarlierGroupMessages(activeGroupId_));
  auto *scroll = groupMessageScroll_->verticalScrollBar();
  const int beforeValue = scroll->value();
  const int beforeMax = scroll->maximum();
  const bool atBottom = beforeMax - beforeValue <= UiZoom::s(12);
  // The header button and stretch remain stable. Only message rows are replaced.
  while (groupMessageLayout_->count() > 2) {
    QLayoutItem* item = groupMessageLayout_->takeAt(1);
    if (QWidget* widget = item->widget()) { widget->hide(); widget->deleteLater(); }
    delete item;
  }
  const QList<RemoteIMGroupMessage> messages = app_.groupMessages(activeGroupId_);
  if (messages.isEmpty()) {
    auto *empty = new QLabel(QStringLiteral("还没有消息，发一条文字开始聊天"), groupMessageContainer_);
    empty->setObjectName(QStringLiteral("groupEmptyState"));
    empty->setAlignment(Qt::AlignCenter);
    UiPalette::setStyleSheet(empty, QStringLiteral("color:#a3a3a3;padding:35px;"));
    groupMessageLayout_->insertWidget(1, empty);
  }
  for (const RemoteIMGroupMessage& message : messages) {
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
    UiZoom::setStyle(meta, QStringLiteral("color:#a3a3a3;font-size: @metadata;"));
    meta->setText(message.failed ? QStringLiteral("发送失败") :
        message.pending ? QStringLiteral("发送中…") :
        QDateTime::fromMSecsSinceEpoch(message.createdAtMillis).toString(QStringLiteral("HH:mm")));
    bubbleLayout->addWidget(senderLabel);
    bubbleLayout->addWidget(body);
    bubbleLayout->addWidget(meta, 0, Qt::AlignRight);
    rowLayout->addWidget(bubble);
    if (!message.fromSelf) rowLayout->addStretch(1);
    groupMessageLayout_->insertWidget(groupMessageLayout_->count() - 1, row);
  }
  QTimer::singleShot(0, this, [this, scroll, beforeValue, beforeMax, atBottom] {
    if (!scroll || activeGroupId_.isEmpty()) return;
    if (atBottom) scroll->setValue(scroll->maximum());
    else scroll->setValue(beforeValue + qMax(0, scroll->maximum() - beforeMax));
  });
}

void MainWindow::refreshContacts() {
  const QString selectedPeer = app_.chatState().selectedPeerId();
  QSignalBlocker blocker(conversationList_);
  auto *scroll = conversationList_->verticalScrollBar();
  const int previousValue = scroll->value();
  const auto itemKey = [](const QListWidgetItem *item) {
    return (item->data(IsChatGroupRole).toBool() ? QStringLiteral("group:") : QStringLiteral("peer:"))
        + item->data(UserIdRole).toString();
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
  const auto ensureItem = [&](const QString &id, bool group) {
    const QString key = (group ? QStringLiteral("group:") : QStringLiteral("peer:")) + id;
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
  QList<RemoteIMContact> contacts = app_.chatState().contacts();

  // 会话列表按「最近一条消息」倒序：有新消息的人排到最前面。
  //
  // 此前直接沿用 contacts() 的顺序，而那是按 userId 排的字母序——
  // 结果是刚回你消息的人可能排在第 11 位，而列表顶上是几周没说过话的。
  // 从来没有过消息的联系人排在最后（按名字，保证顺序稳定，不会每次刷新乱跳）。
  QHash<QString, qint64> latestAtByUserId;
  QHash<QString, RemoteIMMessage> latestByUserId;
  for (const RemoteIMContact &contact : contacts) {
    RemoteIMMessage latest;
    if (!app_.chatState().latestMessageWith(contact.userId, &latest))
      continue;
    latestAtByUserId.insert(contact.userId, latest.createdAtMillis);
    latestByUserId.insert(contact.userId, latest);
  }
  std::stable_sort(
      contacts.begin(), contacts.end(),
      [&latestAtByUserId](const RemoteIMContact &a, const RemoteIMContact &b) {
        const bool aHas = latestAtByUserId.contains(a.userId);
        const bool bHas = latestAtByUserId.contains(b.userId);
        if (aHas != bHas)
          return aHas; // 有消息的排在没消息的前面
        if (!aHas)
          return a.userId.localeAwareCompare(b.userId) < 0;
        const qint64 aAt = latestAtByUserId.value(a.userId);
        const qint64 bAt = latestAtByUserId.value(b.userId);
        if (aAt != bAt)
          return aAt > bAt;
        // 时间完全相同时按名字排。产品口径：时间戳是秒级精度，同秒并列按首字母
        // 即可，不引入「最后活动顺序」这类额外状态。名字排序同时保证了顺序稳定——
        // 否则列表每次刷新都可能变一个样。
        return a.userId.localeAwareCompare(b.userId) < 0;
      });

  QList<RemoteIMGroup> groups = app_.groups();
  std::stable_sort(groups.begin(), groups.end(), [this](const auto& a, const auto& b) {
    const auto left = app_.groupMessages(a.groupId);
    const auto right = app_.groupMessages(b.groupId);
    const qint64 leftTime = left.isEmpty() ? 0 : left.last().createdAtMillis;
    const qint64 rightTime = right.isEmpty() ? 0 : right.last().createdAtMillis;
    if (leftTime != rightTime) return leftTime > rightTime;
    return a.name.localeAwareCompare(b.name) < 0;
  });
  for (const RemoteIMGroup& group : groups) {
    const auto messages = app_.groupMessages(group.groupId);
    const auto latest = messages.isEmpty() ? RemoteIMGroupMessage{} : messages.last();
    auto *item = ensureItem(group.groupId, true);
    item->setSizeHint(QSize(0, UiZoom::s(76)));
    item->setData(UserIdRole, group.groupId);
    item->setData(IsChatGroupRole, true);
    item->setData(DisplayNameRole, group.name);
    item->setData(PreviewRole, group.pendingActivation
        ? QStringLiteral("群已创建，请发一条消息激活") : latest.text);
    item->setData(TimeRole, latest.createdAtMillis > 0
        ? QDateTime::fromMSecsSinceEpoch(latest.createdAtMillis).toString(QStringLiteral("HH:mm"))
        : QString());
    item->setData(UnreadRole, app_.groupUnreadCount(group.groupId));
    if (group.groupId == activeGroupId_) selectedItem = item;
  }

  for (int index = 0; index < contacts.size(); ++index) {
    const RemoteIMContact &contact = contacts[index];
    auto *item = ensureItem(contact.userId, false);
    item->setSizeHint(QSize(0, UiZoom::s(76)));
    const bool hasLatestMessage = latestByUserId.contains(contact.userId);
    const RemoteIMMessage latestMessage = latestByUserId.value(contact.userId);
    item->setData(UserIdRole, contact.userId);
    item->setData(DisplayNameRole, contact.displayName.isEmpty()
                                       ? contact.userId
                                       : contact.displayName);
    item->setData(
        PreviewRole,
        latestMessageText(hasLatestMessage ? &latestMessage : nullptr));
    item->setData(TimeRole, latestMessageTime(hasLatestMessage ? &latestMessage
                                                               : nullptr));
    item->setData(UnreadRole, app_.chatState().unreadCount(contact.userId));
    item->setData(AvatarUrlRole, contact.avatarUrl);
    if (activeGroupId_.isEmpty() && contact.userId == selectedPeer)
      selectedItem = item;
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

  // 先按分组归拢。联系人本身已按 userId 排好，桶内顺序自然继承。
  QHash<QString, QList<RemoteIMContact>> byGroup;
  for (const RemoteIMContact &contact : contacts) {
    byGroup[contact.groupName].append(contact);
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
  modelApiKeys_ = std::move(keys);
  modelKeyError_ = error;
  {
    QMutexLocker lock(&modelKeyState_->mutex);
    modelKeyState_->keys = modelApiKeys_;
  }
  const auto pending = std::exchange(pendingModelSelections_, {});
  for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
    const auto &request = it.value();
    if (!agentController_ || request.owner != app_.chatState().ownerUserId() ||
        request.controllerGeneration != agentControllerGeneration_)
      continue;
    const auto info = maiCloudModelInfo(request.model.toStdString());
    if (!info || modelApiKeys_.value(QString::fromStdString(info->provider)).isEmpty()) {
      showToast(modelKeyError_.isEmpty() ?
          QStringLiteral("当前账号暂不可用所选模型") : modelKeyError_, 13, 2500);
      continue;
    }
    // 空白页的选择只在仍为空白时创建首个会话；不可借用稍后打开的另一个会话。
    const bool applied = it.key().isEmpty() ? agentPanel_ && agentPanel_->sessionId().isEmpty() &&
                                                  agentPanel_->applySelectedModel(request.model)
                                            : agentController_->setSessionModelConfiguration(
                                                  it.key(), request.model);
    if (!applied) {
      showToast(QStringLiteral("模型切换失败，已保留原模型"), 13, 2500);
    }
  }
  if (agentPanel_) {
    if (!agentPanel_->sessionId().isEmpty()) {
      agentPanel_->refreshModelConfiguration();
    } else {
      const AgentController::ModelConfig selected = loadAgentModelConfig(modelApiKeys_);
      const bool ready = !selected.apiKey.isEmpty();
      const QString label =
          ready ? selected.modelName
          : !modelKeyError_.isEmpty()
              ? (modelKeyError_.contains(QStringLiteral("未开通")) ? QStringLiteral("模型未开通")
                                                                   : QStringLiteral("模型连接失败"))
          : !modelApiKeys_.isEmpty() ? QStringLiteral("模型未开通")
                                     : QStringLiteral("正在连接模型");
      agentPanel_->setModelLabel(label, ready);
    }
  }
  refreshSettings();
}

void MainWindow::setModelKeyRefreshHandler(std::function<void()> handler) {
  modelKeyRefreshHandler_ = std::move(handler);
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
  if (agentPanel_) agentPanel_->setCloudDriveAvailable(false);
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
    if (agentPanel_) agentPanel_->setCloudDriveAvailable(cloudDriveAvailable_);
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
  if (agentPanel_) agentPanel_->setVideoCircleAvailable(false);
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
    if (agentPanel_) agentPanel_->setVideoCircleAvailable(available);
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

void MainWindow::setSessionSyncCoordinator(DesktopSessionSyncCoordinator* coordinator) {
  sessionSync_ = coordinator;
  if (!sessionSync_) return;
  const QString accountRoot = accountAgentDirectory(app_.chatState().ownerUserId());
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
    guard->remoteAgentSessions_ = sessions;
    if (guard->agentSessions_) guard->agentSessions_->setRemoteSessions(sessions);
    if (!guard->agentRemotePanel_ || !guard->agentPanelStack_ ||
        guard->agentPanelStack_->currentWidget() != guard->agentRemotePanel_) return;
    QJsonObject current = guard->agentRemotePanel_->session();
    for (const QJsonValue& value : sessions) {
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
  });
  sessionSync_->setPayloadHandler([guard](const QJsonObject& session, const QString& kind,
                                          const QJsonObject& payload) {
    if (guard && guard->agentRemotePanel_) guard->agentRemotePanel_->receivePayload(session, kind, payload);
  });
  wireRemoteAgentPanel();
}

void MainWindow::wireRemoteAgentPanel() {
  if (!agentRemotePanel_ || !sessionSync_) return;
  // Bind read-only tool pages to this account/controller lifetime as well as
  // the remote slot/login/session, so replaced callbacks cannot fill new pages.
  agentRemotePanel_->setToolDetailScope(app_.chatState().ownerUserId(), agentControllerGeneration_);
  QPointer<RemoteAgentPanel> panel(agentRemotePanel_);
  agentRemotePanel_->setHistoryHandler([this, panel](const QJsonObject& session, const QString& before, int limit,
                                                      RemoteAgentPanel::Completion completion) {
    sessionSync_->requestRemoteHistory(session, before, limit,
                                       [panel, completion = std::move(completion)](const QJsonObject&,
                                                                                    const QString& error) {
      if (panel) completion(error);
    });
  });
  agentRemotePanel_->setCommandHandler([this, panel](const QJsonObject& session, const QJsonObject& payload,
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
  agentRemotePanel_->setImageAccessProvider([this] {
    return videoCircleAccessProvider_ ? videoCircleAccessProvider_() : DesktopVideoCircleAccess{};
  });
  agentRemotePanel_->setDownloadHandler([this, panel](const QJsonObject& session,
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

void MainWindow::positionSessionBindingEntry() {
  // Binding and console use the shared composer's two leading slots. There is
  // no separate suggestion action or manually positioned third action.
  if (messageEditor_)
    static_cast<ComposerTextEdit *>(messageEditor_)->positionCornerAction();
}

QString MainWindow::sessionBindingSettingsKey() {
  if (accountDisconnectPending_) return {};
  const auto account = app_.client().currentAccount();
  if (account.isValid() && account.ownerUserId != app_.chatState().ownerUserId()) return {};
  if (account.isValid() && account.ownerUserId == app_.chatState().ownerUserId()) {
    const QString identity = QString::number(account.sdkAppId) + QLatin1Char(':') + account.ownerUserId;
    sessionBindingSettingsScope_ = QStringLiteral("imSessionBindings/") + QString::fromLatin1(
        QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex());
  }
  // Keep the already established account scope during a temporary disconnect,
  // so an explicit offline unbind is saved instead of returning on reconnect.
  return sessionBindingSettingsScope_;
}

void MainWindow::saveSessionBindings() {
  if (!sessionImBridge_ || restoringSessionBindings_) return;
  const QString key = sessionBindingSettingsKey();
  if (key.isEmpty()) return;
  QVariantMap stored;
  const auto bindings = sessionImBridge_->readyBindings();
  for (auto it = bindings.constBegin(); it != bindings.constEnd(); ++it)
    stored.insert(it.key(), it.value());
  QSettings settings;
  settings.setValue(key, stored);
}

void MainWindow::restoreSessionBindings() {
  if (!sessionImBridge_ || accountDisconnectPending_ || !app_.connectionReady() || !app_.acceptedFriendsReady()) return;
  const auto account = app_.client().currentAccount();
  if (!account.isValid() || account.ownerUserId != app_.chatState().ownerUserId()) return;
  const QString key = sessionBindingSettingsKey();
  if (key.isEmpty()) return;
  const QVariantMap stored = QSettings().value(key).toMap();
  restoringSessionBindings_ = true;
  for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
    QString ignored;
    sessionImBridge_->bind(it.key(), it.value().toString(), &ignored);
  }
  restoringSessionBindings_ = false;
  // Remove stale/deleted/non-local Session choices with the same validator used
  // by an explicit selection. Restoration does not replay any IM history.
  saveSessionBindings();
  refreshSessionBinding();
}

void MainWindow::refreshSessionBinding() {
  if (!sessionBindingButton_ || !sessionBindingBar_) return;
  const QString peer = app_.chatState().selectedPeerId();
  const auto account = app_.client().currentAccount();
  const bool eligible = activeGroupId_.isEmpty() && !peer.isEmpty() &&
      peer != app_.chatState().ownerUserId() && app_.isAcceptedFriend(peer);
  sessionBindingButton_->setEnabled(eligible && sessionImBridge_ && app_.connectionReady() &&
                                    app_.acceptedFriendsReady() &&
                                    account.isValid() && account.ownerUserId == app_.chatState().ownerUserId() &&
                                    !accountDisconnectPending_);
  const QString sessionId = eligible && sessionImBridge_ ? sessionImBridge_->boundSession(peer) : QString();
  MaiSession session;
  const bool hasBinding = !sessionId.isEmpty() && agentController_ &&
      agentController_->agent().getSession(sessionId.toStdString(), session) && session.isRoot();
  const QSignalBlocker blocked(sessionBindingButton_);
  sessionBindingButton_->setChecked(hasBinding);
  sessionBindingBar_->setVisible(hasBinding);
  if (!hasBinding) {
    sessionBindingName_->clear();
    sessionBindingButton_->setToolTip(QStringLiteral("绑定创作中心会话"));
    return;
  }
  const QString title = session.isUntitled() ? QStringLiteral("新对话") : QString::fromStdString(session.title);
  sessionBindingName_->setText((sessionImBridge_->historyPending(peer)
      ? QStringLiteral("正在导入聊天历史：%1") : QStringLiteral("已绑定创作中心：%1")).arg(title));
  sessionBindingButton_->setToolTip(QStringLiteral("已绑定：%1\n点击更换创作中心会话").arg(title));
}

void MainWindow::openSessionBindingDialog() {
  if (sessionBindingDialog_) {
    sessionBindingDialog_->raise();
    sessionBindingDialog_->activateWindow();
    return;
  }
  if (!sessionImBridge_ || !agentController_ || !sessionBindingButton_->isEnabled()) {
    refreshSessionBinding();
    return;
  }
  const QString peer = app_.chatState().selectedPeerId();
  const auto account = app_.client().currentAccount();
  const QString selected = sessionImBridge_->boundSession(peer);
  const auto connectionGeneration = app_.connectionGeneration();
  const auto controllerGeneration = agentControllerGeneration_;
  const QPointer<AgentController> controller(agentController_);
  auto* dialog = new QDialog(this);
  sessionBindingDialog_ = dialog;
  dialog->setObjectName(QStringLiteral("imSessionBindingDialog"));
  dialog->setWindowTitle(QStringLiteral("绑定创作中心会话"));
  // 沿用 App 输入/消息弹窗的白色圆角面板，避免系统列表和按钮与主界面割裂。
  // 只调整呈现层；选择身份、工作目录 pin 与下面的刷新/确认守卫保持同一条路径。
  dialog->setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
  dialog->setAttribute(Qt::WA_TranslucentBackground, true);
  dialog->setMinimumWidth(UiZoom::s(420));
  dialog->resize(UiZoom::s(520), UiZoom::s(480));
  auto* rootLayout = new QVBoxLayout(dialog);
  rootLayout->setContentsMargins(UiZoom::s(18), UiZoom::s(18), UiZoom::s(18), UiZoom::s(18));
  rootLayout->setSpacing(0);
  auto* panel = new QFrame(dialog);
  panel->setObjectName(QStringLiteral("imSessionBindingPanel"));
  panel->setProperty("maichatPopupSurface", true);
  panel->setProperty("maichatPopupRole", QStringLiteral("message"));
  rootLayout->addWidget(panel);
  auto* layout = new QVBoxLayout(panel);
  layout->setContentsMargins(UiZoom::s(28), UiZoom::s(24), UiZoom::s(28), UiZoom::s(22));
  layout->setSpacing(UiZoom::s(12));
  auto* heading = new QHBoxLayout;
  auto* title = new QLabel(QStringLiteral("绑定会话"), panel);
  title->setObjectName(QStringLiteral("imSessionBindingTitle"));
  heading->addWidget(title);
  heading->addStretch(1);
  auto* close = new QPushButton(QStringLiteral("×"), panel);
  close->setObjectName(QStringLiteral("imSessionBindingClose"));
  close->setAccessibleName(QStringLiteral("关闭绑定会话"));
  close->setToolTip(QStringLiteral("关闭"));
  close->setFixedSize(UiZoom::s(30), UiZoom::s(30));
  close->setAutoDefault(false);
  close->setFocusPolicy(Qt::NoFocus);
  close->setCursor(Qt::PointingHandCursor);
  connect(close, &QPushButton::clicked, dialog, &QDialog::reject);
  heading->addWidget(close);
  layout->addLayout(heading);
  auto* introduction = new QLabel(
      QStringLiteral("先导入本机聊天记录，再由此会话处理新消息并回复好友。"), panel);
  introduction->setObjectName(QStringLiteral("imSessionBindingIntroduction"));
  introduction->setWordWrap(true);
  introduction->setTextFormat(Qt::PlainText);
  layout->addWidget(introduction);
  auto* section = new QLabel(QStringLiteral("选择创作中心会话"), panel);
  section->setObjectName(QStringLiteral("imSessionBindingSection"));
  layout->addWidget(section);
  auto* list = new QListWidget(panel);
  list->setObjectName(QStringLiteral("imSessionBindingSessions"));
  list->setSelectionMode(QAbstractItemView::SingleSelection);
  list->setUniformItemSizes(true);
  list->setSpacing(UiZoom::s(4));
  list->setTextElideMode(Qt::ElideRight);
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  layout->addWidget(list, 1);
  auto* note = new QLabel(QStringLiteral("旧消息仅作上下文，不触发任务。"), panel);
  note->setObjectName(QStringLiteral("imSessionBindingNote"));
  note->setWordWrap(true);
  layout->addWidget(note);
  auto* error = new QLabel(panel);
  error->setObjectName(QStringLiteral("imSessionBindingError"));
  error->setTextFormat(Qt::PlainText);
  error->setWordWrap(true);
  UiZoom::setStyle(error, QStringLiteral("color:#c62828;font-size:@metadata;"));
  error->hide();
  layout->addWidget(error);
  auto* buttons = new QHBoxLayout;
  buttons->setContentsMargins(0, UiZoom::s(6), 0, 0);
  buttons->setSpacing(UiZoom::s(12));
  buttons->addStretch(1);
  auto* cancel = new QPushButton(QStringLiteral("取消"), panel);
  cancel->setObjectName(QStringLiteral("imSessionBindingCancel"));
  auto* confirm = new QPushButton(QStringLiteral("导入历史并绑定"), panel);
  confirm->setObjectName(QStringLiteral("imSessionBindingConfirm"));
  for (auto* button : {cancel, confirm}) {
    button->setMinimumSize(UiZoom::s(104), UiZoom::s(40));
    button->setCursor(Qt::PointingHandCursor);
  }
  confirm->setEnabled(list->currentItem() != nullptr);
  buttons->addWidget(cancel);
  buttons->addWidget(confirm);
  layout->addLayout(buttons);
  UiZoom::setStyle(dialog, QStringLiteral(
      "QDialog#imSessionBindingDialog{background:transparent;}"
      "QFrame#imSessionBindingPanel{background:#ffffff;border:1px solid #dedede;border-radius:16px;}"
      "QLabel#imSessionBindingTitle{color:#171717;font-size:@heading3;font-weight:700;}"
      "QLabel#imSessionBindingIntroduction{background:#f5f5f5;border:1px solid #ededed;"
      "border-radius:10px;color:#171717;font-size:@detail;padding:12px 14px;}"
      "QLabel#imSessionBindingSection{color:#525252;font-size:@metadata;font-weight:600;}"
      "QLabel#imSessionBindingNote{color:#737373;font-size:@metadata;}"
      "QListWidget#imSessionBindingSessions{background:#fafafa;border:1px solid #dedede;"
      "border-radius:10px;padding:6px;color:#171717;font-size:@detail;outline:0;}"
      "QListWidget#imSessionBindingSessions::item{background:#ffffff;border:1px solid transparent;"
      "border-radius:8px;min-height:24px;padding:10px 12px;}"
      "QListWidget#imSessionBindingSessions::item:hover{background:#f5f5f5;}"
      "QListWidget#imSessionBindingSessions::item:selected{background:#f0f0f0;"
      "border-color:#d4d4d4;color:#171717;}"
      "QListWidget#imSessionBindingSessions::item:disabled{background:transparent;color:#a3a3a3;}"
      "QPushButton#imSessionBindingClose{background:transparent;border:0;border-radius:8px;"
      "color:#737373;font-size:@heading2;}"
      "QPushButton#imSessionBindingClose:hover{background:#f0f0f0;color:#404040;}"
      "QPushButton#imSessionBindingCancel,QPushButton#imSessionBindingConfirm{"
      "border-radius:10px;font-size:@detail;font-weight:700;padding:10px 22px;}"
      "QPushButton#imSessionBindingCancel{color:#737373;background:#fafafa;border:1px solid #dedede;}"
      "QPushButton#imSessionBindingCancel:hover{background:#f5f5f5;}"
      "QPushButton#imSessionBindingConfirm{background:#171717;color:#ffffff;border:0;}"
      "QPushButton#imSessionBindingConfirm:hover{background:#171717;}"
      "QPushButton#imSessionBindingConfirm:disabled{background:#d4d4d4;color:#f0f0f0;}"));
  connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
  connect(list, &QListWidget::currentItemChanged, dialog, [confirm](QListWidgetItem* item) {
    confirm->setEnabled(item && (item->flags() & Qt::ItemIsEnabled));
  });
  const QPointer<MainWindow> window(this);
  const auto current = [window, controller, controllerGeneration, connectionGeneration, account, peer] {
    return window && controller && window->agentController_ == controller && window->sessionImBridge_ &&
        window->agentControllerGeneration_ == controllerGeneration &&
        window->app_.connectionGeneration() == connectionGeneration &&
        !window->accountDisconnectPending_ && window->app_.connectionReady() &&
        window->app_.acceptedFriendsReady() && window->app_.isAcceptedFriend(peer) &&
        window->app_.client().currentAccount() == account && window->app_.chatState().selectedPeerId() == peer;
  };
  const auto initialized = std::make_shared<bool>(false);
  const auto refresh = [window, controller, dialog, list, confirm, error, selected, initialized, peer, current] {
    if (!current()) { dialog->reject(); return; }
    const bool first = !*initialized;
    *initialized = true;
    const QString chosen = first ? selected : list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString();
    const QString previousWorkspace = first || !list->currentItem() ? QString() : list->currentItem()->data(Qt::UserRole + 1).toString();
    const int scroll = list->verticalScrollBar()->value();
    const QSignalBlocker block(list);
    list->clear();
    QListWidgetItem* restored = nullptr;
    bool workspaceChanged = false;
    const auto bindings = window->sessionImBridge_->bindings();
    for (const auto& session : controller->agent().listSessions()) {
      if (!session.isRoot()) continue;
      const QString id = QString::fromStdString(session.id);
      const QString workspace = QFileInfo(QString::fromStdString(session.directory)).canonicalFilePath();
      const QString title = session.isUntitled() ? QStringLiteral("新对话") : QString::fromStdString(session.title);
      QString otherPeer;
      for (auto it = bindings.constBegin(); it != bindings.constEnd(); ++it)
        if (it.key() != peer && it.value() == id) { otherPeer = it.key(); break; }
      auto* item = new QListWidgetItem(otherPeer.isEmpty() ? title : title + QStringLiteral("（已绑定其他好友）"), list);
      item->setData(Qt::UserRole, id);
      item->setData(Qt::UserRole + 1, workspace);
      if (!otherPeer.isEmpty() || workspace.isEmpty()) item->setFlags(item->flags() & ~Qt::ItemIsEnabled & ~Qt::ItemIsSelectable);
      if (id == chosen && otherPeer.isEmpty() && !workspace.isEmpty()) {
        workspaceChanged = !previousWorkspace.isEmpty() && previousWorkspace != workspace;
        if (!workspaceChanged) restored = item;
      }
    }
    list->setCurrentItem(restored);
    list->verticalScrollBar()->setValue(scroll);
    confirm->setEnabled(restored != nullptr);
    if (workspaceChanged || (!first && !chosen.isEmpty() && !restored)) {
      error->setText(workspaceChanged ? QStringLiteral("所选会话的工作目录已变化，请重新选择。") : QStringLiteral("所选会话已不可用，请重新选择。"));
      error->show();
    } else if (list->count() == 0) {
      error->setText(QStringLiteral("还没有本机会话，请先到创作中心新建会话。"));
      error->show();
    }
  };
  connect(controller, &AgentController::sessionStructureChanged, dialog, refresh);
  connect(controller, &AgentController::sessionTitleChanged, dialog, [refresh](const QString&, const QString&) { refresh(); });
  connect(sessionImBridge_, &DesktopSessionImBridge::bindingChanged, dialog, [refresh](const QString&) { refresh(); });
  connect(controller, &QObject::destroyed, dialog, &QDialog::reject);
  connect(&app_, &RemoteIMApplication::selectionChanged, dialog, [dialog, current](const QString&) { if (!current()) dialog->reject(); });
  connect(&app_, &RemoteIMApplication::connectionChanged, dialog, [dialog, current](bool) { if (!current()) dialog->reject(); });
  refresh();
  connect(confirm, &QPushButton::clicked, dialog, [window, controller, dialog, list, error, peer, current] {
    if (!window || !window->sessionImBridge_ || !list->currentItem()) return;
    if (!current()) {
      error->setText(QStringLiteral("账号或好友会话已改变，请重新选择。"));
      error->show();
      return;
    }
    MaiSession chosen;
    const QString id = list->currentItem()->data(Qt::UserRole).toString();
    if (!controller->agent().getSession(id.toStdString(), chosen) || !chosen.isRoot() ||
        QFileInfo(QString::fromStdString(chosen.directory)).canonicalFilePath() != list->currentItem()->data(Qt::UserRole + 1).toString()) {
      list->setCurrentItem(nullptr);
      error->setText(QStringLiteral("所选会话或工作目录已变化，请重新选择。"));
      error->show();
      return;
    }
    QString failure;
    if (!window->sessionImBridge_->bind(peer, id, &failure)) {
      error->setText(failure);
      error->show();
      return;
    }
    dialog->accept();
  });
  const QPointer<QDialog> guard(dialog);
  dialog->exec();
  if (!window) return;
  sessionBindingDialog_.clear();
  if (guard) delete guard.data();
  refreshSessionBinding();
}

void MainWindow::registerSessionImBindingTool(MaiToolRegistry& registry) {
  if (QThread::currentThread() != thread()) return;
  auto registrationAccount = app_.client().currentAccount();
  // Real startup constructs the window before IM login. Only the trusted
  // configured SDK app and owner may fill that initially absent identity; a
  // later arbitrary connection must never become an old tool's registration.
  if (!registrationAccount.isValid() && imSdkAppId_ > 0 && !app_.chatState().ownerUserId().isEmpty())
    registrationAccount = {quint64(imSdkAppId_), app_.chatState().ownerUserId()};
  const auto registrationGeneration = agentControllerGeneration_;
  const QPointer<MainWindow> window(this);
  registerDesktopSessionImBindingTools(registry, this,
      [window, registrationAccount, registrationGeneration]() -> DesktopSessionImBridge* {
        if (!window || window->thread() != QThread::currentThread() || !registrationAccount.isValid() ||
            window->accountDisconnectPending_ || !window->app_.connectionReady() ||
            window->agentControllerGeneration_ != registrationGeneration)
          return nullptr;
        const auto account = window->app_.client().currentAccount();
        if (account != registrationAccount || account.ownerUserId != window->app_.chatState().ownerUserId())
          return nullptr;
        return window->sessionImBridge_;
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
  pendingModelSelections_.clear();
  delete sessionImBridge_;
  sessionImBridge_ = nullptr;
  sessionBindingAgentSend_.clear();
  sessionBindingAgentEditor_.clear();

  const QString sessionToRestore =
      agentPanel_ == nullptr ? QString() : agentPanel_->sessionId();
  const QJsonObject remoteToRestore =
      agentPanelStack_ && agentRemotePanel_ && agentPanelStack_->currentWidget() == agentRemotePanel_
          ? agentRemotePanel_->session() : QJsonObject();
  const QList<int> sizesToRestore = agentSplitter->sizes();

  if (agentPanelStack_) delete agentPanelStack_;
  else delete agentPanel_;
  agentPanelStack_ = nullptr;
  agentPanel_ = nullptr;
  agentRemotePanel_ = nullptr;
  delete agentSessions_;
  agentSessions_ = nullptr;
  delete agentController_;
  agentController_ = nullptr;

  AgentController::ModelConfig modelConfig = loadAgentModelConfig(modelApiKeys_);
  const auto keyState = modelKeyState_;
  modelConfig.accountModelKeyProvider = [keyState](const QString& provider) {
    QMutexLocker lock(&keyState->mutex);
    return keyState->keys.value(provider);
  };
  modelConfig.glmApiKeyProvider = [keyState] {
    QMutexLocker lock(&keyState->mutex);
    return keyState->keys.value(QStringLiteral("glm"));
  };
  modelConfig.miniMaxApiKeyProvider = [keyState] {
    QMutexLocker lock(&keyState->mutex);
    return keyState->keys.value(QStringLiteral("minimax"));
  };
  modelConfig.glmBaseUrl = QStringLiteral("https://open.bigmodel.cn/api/v1");
  modelConfig.deepseekBaseUrl = QStringLiteral("https://api.deepseek.com");
  modelConfig.openrouterBaseUrl = QStringLiteral("https://openrouter.ai/api/v1");
  // OpenAI uses the same live provider-key cache as the other account routes.
  modelConfig.openaiBaseUrl = QStringLiteral("https://api.openai.com/v1");
  modelConfig.arkApiKeyProvider = arkApiKeyProvider_;
  modelConfig.wanCredentialsProvider = wanCredentialsProvider_;
  modelConfig.mediaServiceAccessProvider = mediaServiceAccessProvider_;
  agentController_ = new AgentController(
      modelConfig, agentDatabasePath(app_.chatState().ownerUserId()),
      std::move(preparedAgentStore_),
      [this](MaiToolRegistry &registry) {
        registerSessionImBindingTool(registry);
        registerMaiChatHostTools(registry, app_);
        QPointer<MainWindow> cloudPresenter(this);
        registerDesktopCloudDriveTools(
            registry, videoCircleAccessProvider_, this,
            [cloudPresenter](const QString& path, bool isImage,
                             std::shared_ptr<MaiCloudVod> cloudSource) {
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
                QObject::connect(cloudPresenter->imagePreviewDialog_, &QObject::destroyed,
                                 cloudPresenter.data(), [path] { QFile::remove(path); });
                return true;
              }
              if (!cloudPresenter->openCloudVideo(path, std::move(cloudSource))) return false;
              return true;
            },
            [cloudPresenter](const QString& session) {
              return cloudPresenter && cloudPresenter->sessionSync_ ?
                  cloudPresenter->sessionSync_->localRoom(session) : DesktopSessionRoom{};
            });
        registerDesktopRemoteSessionTools(
            registry, this, [this] { return sessionSync_; });
        const auto sshPassword =
            [this](const std::string &host, int port,
                   const std::string &username) -> MaiResult<std::string> {
          QString password;
          bool accepted = false;
          const auto prompt = [&] {
            password = QInputDialog::getText(
                this, QStringLiteral("SSH 登录"),
                QStringLiteral("%1@%2:%3 的密码：")
                    .arg(QString::fromUtf8(username.c_str()),
                         QString::fromUtf8(host.c_str()))
                    .arg(port),
                QLineEdit::Password, QString(), &accepted);
          };
          if (QThread::currentThread() == thread())
            prompt();
          else
            QMetaObject::invokeMethod(this, prompt,
                                      Qt::BlockingQueuedConnection);
          if (!accepted)
            return {MaiErrorCode::Canceled, "SSH password entry was canceled"};
          const QByteArray utf8 = password.toUtf8();
          return std::string(utf8.constData(),
                             static_cast<std::size_t>(utf8.size()));
        };
        const auto sshTrust =
            [this](const std::string &host, int port,
                   const std::string &fingerprint) -> MaiResult<bool> {
          bool trusted = false;
          const auto verify = [&] {
            const QString key = QStringLiteral("ssh/known-hosts/%1:%2")
                                    .arg(QString::fromUtf8(host.c_str()))
                                    .arg(port);
            QSettings settings;
            if (settings.contains(key)) {
              trusted = settings.value(key).toString() ==
                        QString::fromUtf8(fingerprint.c_str());
              if (!trusted)
                QMessageBox::warning(
                    this, QStringLiteral("SSH 服务器身份变化"),
                    QStringLiteral("%1:%2 的主机指纹与以前不同，连接已拒绝。")
                        .arg(QString::fromUtf8(host.c_str()))
                        .arg(port));
              return;
            }
            trusted =
                QMessageBox::question(
                    this, QStringLiteral("确认 SSH 服务器身份"),
                    QStringLiteral("%1:%2\n%3\n请先与云主机控制台核对指纹。")
                        .arg(QString::fromUtf8(host.c_str()))
                        .arg(port)
                        .arg(QString::fromUtf8(fingerprint.c_str())),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No) == QMessageBox::Yes;
            if (trusted)
              settings.setValue(key, QString::fromUtf8(fingerprint.c_str()));
          };
          if (QThread::currentThread() == thread())
            verify();
          else
            QMetaObject::invokeMethod(this, verify,
                                      Qt::BlockingQueuedConnection);
          return trusted;
        };
        registry.add(makeMaiSshTool(sshPassword, sshTrust));
#if defined(MAICHAT_HAS_FFPLAY)
        registerDesktopMediaTools(registry, this);
#endif
      },
      this);
  sessionImBridge_ = new DesktopSessionImBridge(app_, *agentController_, this);
  connect(sessionImBridge_, &DesktopSessionImBridge::bindingChanged, this, [this](const QString&) {
    saveSessionBindings();
    refreshSessionBinding();
  });
  connect(sessionImBridge_, &DesktopSessionImBridge::relayError, this,
          [this](const QString& peer, const QString& message) {
            showToast(QStringLiteral("%1：%2").arg(contactName(peer), message), 13, 3500);
          });
  connect(agentController_, &AgentController::sessionTitleChanged, this,
          [this](const QString&, const QString&) { refreshSessionBinding(); });
  connect(agentController_, &AgentController::sessionStructureChanged, this,
          [this] { refreshSessionBinding(); });
  agentSessions_ = new AgentSessionList(*agentController_, agentSplitter);
  connect(agentSessions_, &AgentSessionList::localRootIdsProjected, sessionImBridge_,
          &DesktopSessionImBridge::scheduleHistoryMaintenance);
  sessionImBridge_->scheduleHistoryMaintenance(agentSessions_->projectedLocalRootIds());
  agentPanelStack_ = new QStackedWidget(agentSplitter);
  agentPanel_ = new AgentChatPanel(*agentController_, agentPanelStack_);
  sessionBindingAgentSend_ = agentPanel_->findChild<QPushButton*>(QStringLiteral("agentSendButton"));
  sessionBindingAgentEditor_ = agentPanel_->findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
  connect(agentController_, &AgentController::contextImported, this, [this](const QString& session) {
    // Refresh through the ordinary page path; imported context is never
    // announced as a submitted user message or an assistant/turn receipt.
    if (agentPanel_ && agentPanel_->sessionId() == session) agentPanel_->openSession(session);
  });
  if (sessionBindingAgentSend_) sessionBindingAgentSend_->installEventFilter(this);
  if (sessionBindingAgentEditor_) sessionBindingAgentEditor_->installEventFilter(this);
  // 远端待发内容与本地 Agent 使用同一账号私有目录，避免账号切换共享出站记录。
  agentRemotePanel_ = new RemoteAgentPanel(agentPanelStack_,
      QDir(accountAgentDirectory(app_.chatState().ownerUserId()))
          .filePath(QStringLiteral("remote-agent-outbox.json")));
  agentPanelStack_->addWidget(agentPanel_);
  agentPanelStack_->addWidget(agentRemotePanel_);
  agentSessions_->setRemoteSessions(remoteAgentSessions_);
  agentSessions_->setRemoteDevices(remoteAgentDevices_);
  wireRemoteAgentPanel();
  const QString accountRoot = accountAgentDirectory(app_.chatState().ownerUserId());
  const QString defaultWorkspace = accountRoot.isEmpty() ? QString() :
      QDir(accountRoot).filePath(QStringLiteral("Workspace"));
  agentPanel_->setDefaultWorkspaceDirectory(defaultWorkspace);
  if (sessionSync_) sessionSync_->setDefaultWorkspaceDirectory(defaultWorkspace);
#if defined(MAICHAT_HAS_FFPLAY)
  agentPanel_->setOpenVideoCallback([this](const QString &path, const QStringList &paths) {
    openVideoWindow(path, paths);
  });
#endif
  agentPanel_->setForwardMediaCallback(
      [this](const QString &path, const QString &type) {
        const QList<RemoteIMContact> contacts = acceptedContacts();
        if (contacts.isEmpty())
          return;
        BroadcastDialog dialog(contacts, {}, QString(),
                               BroadcastDialog::Mode::Forward, this);
        if (dialog.exec() != QDialog::Accepted ||
            dialog.selectedPeerIds().size() != 1)
          return;
        app_.selectPeer(dialog.selectedPeerIds().first());
        if (type == QStringLiteral("image"))
          app_.sendImage(path);
        else if (type == QStringLiteral("video"))
          app_.sendVideo(path);
        else
          app_.sendFile(path);
      });
  connect(agentPanel_, &AgentChatPanel::videoCircleRequested, this,
          [this] { openVideoCircle(); });
  connect(agentPanel_, &AgentChatPanel::videoCirclePublishRequested, this,
          [this](const QString& card, const QString& source) { openVideoCircle(card, source); });
  connect(agentPanel_, &AgentChatPanel::cloudDriveSaveRequested, this,
          [this](const QString& source) { openCloudDrive(source); });
  agentPanel_->setCloudDriveAvailable(cloudDriveAvailable_);
  probeVideoCircleAvailability();
  const bool modelReady = !modelConfig.baseUrl.isEmpty() &&
                          !modelConfig.apiKey.isEmpty();
  const QString modelLabel = modelReady ? modelConfig.modelName :
      !modelKeyError_.isEmpty() ?
          (modelKeyError_.contains(QStringLiteral("未开通")) ?
              QStringLiteral("模型未开通") : QStringLiteral("模型连接失败")) :
      !modelApiKeys_.isEmpty() ? QStringLiteral("模型未开通") :
                                 QStringLiteral("正在连接模型");
  agentPanel_->setModelLabel(modelLabel, modelReady);
  agentPanel_->setReasoningEffortLabel(modelConfig.reasoningEffort);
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

  connect(agentSessions_, &AgentSessionList::selected, agentPanel_,
          [this](const QString &sessionId) {
            agentPanelStack_->setCurrentWidget(agentPanel_);
            agentPanel_->openSession(sessionId);
          });
  connect(agentSessions_, &AgentSessionList::remoteSelected, agentRemotePanel_,
          [this](const QJsonObject& session) {
            if (!sessionSync_) {
              showToast(QStringLiteral("设备同步服务尚未连接"), 13, 2500);
              return;
            }
            agentPanelStack_->setCurrentWidget(agentRemotePanel_);
            agentRemotePanel_->openSession(session);
          });
  connect(agentSessions_, &AgentSessionList::newSessionRequested, agentPanel_,
          [this] {
            if (agentPanel_->chooseDirectoryAndCreateSession())
              agentPanelStack_->setCurrentWidget(agentPanel_);
          });
  connect(agentSessions_, &AgentSessionList::deleteSessionRequested, this,
          [this](const QString& sessionId) {
            MaiSession session;
            if (!agentController_->agent().getSession(sessionId.toStdString(), session)) {
              agentSessions_->refresh();
              return;
            }
            const QString title = session.isUntitled()
                                      ? QStringLiteral("新对话")
                                      : QString::fromUtf8(session.title.c_str());
            if (!AppMessageDialog::confirm(
                    this, QStringLiteral("删除对话"),
                    QStringLiteral("删除“%1”及其中的聊天记录？\n删除后无法恢复。")
                        .arg(title),
                    QStringLiteral("删除"), /*destructive=*/true))
              return;
            const auto result = agentController_->agent().submit(
                MaiDeleteSession{sessionId.toStdString()});
            if (!result) {
              showToast(result.error().code() == MaiErrorCode::Busy
                            ? QStringLiteral("对话仍在执行，请先停止后再删除")
                            : QString::fromUtf8(result.error().message().c_str()),
                        13, 3500);
            }
          });
  connect(agentSessions_, &AgentSessionList::remoteCreateRequested, this,
          [this](const QJsonObject& device) {
            if (!sessionSync_) {
              showToast(QStringLiteral("设备同步服务尚未连接"), 13, 3000);
              return;
            }
            QPointer<MainWindow> guard(this);
            sessionSync_->sendRemoteLifecycle(
                device, {{QStringLiteral("action"), QStringLiteral("session_create")}},
                [guard](const QJsonObject& result, const QString& error) {
                  if (!guard) return;
                  guard->showToast(error.isEmpty() && result.value(QStringLiteral("ok")).toBool()
                                       ? QStringLiteral("对话已在所属设备创建")
                                       : error.isEmpty() ? QStringLiteral("新建对话失败") : error,
                                   13, 3500);
                });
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
                    guard->agentPanelStack_->setCurrentWidget(guard->agentPanel_);
                    guard->agentSessions_->setCurrent(guard->agentPanel_->sessionId());
                  }
                });
          });
  connect(agentPanel_, &AgentChatPanel::sessionListChanged, agentSessions_,
          [this] {
            agentSessions_->refresh();
            if (agentPanelStack_->currentWidget() == agentRemotePanel_)
              agentSessions_->setCurrentRemote(agentRemotePanel_->session());
            else
              agentSessions_->setCurrent(agentPanel_->sessionId());
          });
  connect(agentPanel_, &AgentChatPanel::modelConfigurationRequested, this,
          [this] {
            if (modelKeyRefreshHandler_) modelKeyRefreshHandler_();
            showToast(QStringLiteral("正在从账号服务更新模型凭据"), 13, 2500);
          });
  connect(agentPanel_, &AgentChatPanel::modelChangeRequested, this,
          &MainWindow::requestAgentModelChange);
  connect(agentPanel_, &AgentChatPanel::reasoningEffortChangeRequested, this,
          [this](const QString& effort) {
            // Controller 按目标模型统一校验，宿主不能用固定三档挡掉 Fable 的合法强度。
            if (agentPanel_->sessionId().isEmpty()) agentPanel_->openSession();
            AgentController::SessionModelConfiguration configuration;
            if (!agentController_->sessionModelConfiguration(agentPanel_->sessionId(),
                                                             configuration) ||
                !agentController_->setSessionModelConfiguration(agentPanel_->sessionId(),
                                                                configuration.model, effort)) {
              showToast(QStringLiteral("思考强度保存失败"), 13, 2500);
            }
            agentPanel_->refreshModelConfiguration();
          });
  if (!sessionToRestore.isEmpty())
    agentPanel_->openSession(sessionToRestore);
  // Opening a retained page only changes selection; it no longer rebuilds the
  // directory. Populate it once at initialization, including persisted sessions
  // which emit no new-session event during this process.
  agentSessions_->refresh();
  agentSessions_->setCurrent(agentPanel_->sessionId());
  if (!remoteToRestore.isEmpty()) {
    agentPanelStack_->setCurrentWidget(agentRemotePanel_);
    agentRemotePanel_->openSession(remoteToRestore);
    agentSessions_->setCurrentRemote(remoteToRestore);
  }
  restoreSessionBindings();
  refreshSessionBinding();
}

void MainWindow::requestAgentModelChange(const QString& model) {
  const QString selected = model.trimmed();
  const auto info = maiCloudModelInfo(selected.toStdString());
  if (!info || !agentController_ || !agentPanel_) return;
  const QString target = agentPanel_->sessionId();
  // 用户再次选择原模型也会取消此前等待 Key 的切换意图。
  pendingModelSelections_.remove(target);
  AgentController::SessionModelConfiguration current;
  if (agentController_->sessionModelConfiguration(target, current) && current.model == selected)
    return;
  if (!modelApiKeys_.value(QString::fromStdString(info->provider)).isEmpty()) {
    const bool applied = target.isEmpty()
                             ? agentPanel_->applySelectedModel(selected)
                             : agentController_->setSessionModelConfiguration(target, selected);
    if (!applied) showToast(QStringLiteral("模型切换失败，已保留原模型"), 13, 2500);
    agentPanel_->refreshModelConfiguration();
    return;
  }
  pendingModelSelections_.insert(
      target, {selected, app_.chatState().ownerUserId(), agentControllerGeneration_});
  if (modelKeyRefreshHandler_) modelKeyRefreshHandler_();
  else setAccountModelKeys(modelApiKeys_, modelKeyError_);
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
  trayIcon_->setToolTip(QStringLiteral("MaiChat"));
  trayIcon_->show();

  connect(trayIcon_, &QSystemTrayIcon::messageClicked, this,
          [this] { openConversationFromNotification(lastNotifiedPeerId_); });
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
  // App reception, SQLite persistence and unread updates have already committed.
  // Consult the latest local preference before occupying any notification gate.
  if (MessageNotification::doNotDisturbEnabled()) {
    notificationTracker_.clearAll();
    lastNotifiedPeerId_.clear();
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

void MainWindow::showMessagesPage() {
  // 用户看到消息了，堆积计数归零；不清的话下一条通知会显示成「第 5 条」，
  // 而他其实前 4 条都读过了。
  notificationTracker_.clear(app_.chatState().selectedPeerId());
  contentStack_->setCurrentWidget(messagesPage_);
  syncNavigationSelection();
  messageEditor_->setFocus();
}

void MainWindow::showContactsPage() {
  app_.refreshFriendList();
  refreshContactDirectory();
  contentStack_->setCurrentWidget(contactsPage_);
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

void MainWindow::showRemotePage() {
  contentStack_->setCurrentWidget(remotePage_);
  syncNavigationSelection();
}

void MainWindow::showAgentPage() {
  // 第一次进来才建会话：不进这一页的用户不该在库里留下一个空会话。
  // 已经有历史的话挑最近动过的那个接着用（listSessions 按 updated 倒序）。
  if (agentPanel_->sessionId().isEmpty()) {
    const std::vector<MaiSession> existing =
        agentController_->agent().listSessions();
    if (existing.empty()) {
      agentPanel_->openSession();
    } else {
      agentPanel_->openSession(
          QString::fromUtf8(existing.front().id.data(),
                            static_cast<int>(existing.front().id.size())));
    }
  }
  contentStack_->setCurrentWidget(agentPage_);
  syncNavigationSelection();
}

void MainWindow::syncNavigationSelection() {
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
  if (contentStack_->currentWidget() == remotePage_) {
    updateNavigationSelection(nullptr);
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
                                        agentNavButton_, contactsNavButton_,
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
  if (!composerPeerId_.isEmpty()) {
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
  if (composerDrafts_.contains(peerId)) {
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
  const QString selectedPeer = app_.chatState().selectedPeerId();
  syncComposerPeer(selectedPeer);
  titleLabel_->setText(selectedPeer.isEmpty() ? QStringLiteral("请选择会话")
                                              : contactName(selectedPeer));
  updateConnectionIndicator();
  updateComposerState();

  const QList<RemoteIMMessage> messages =
      app_.chatState().messagesWith(selectedPeer);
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
  messageScroll_->setUpdatesEnabled(false);
  const auto reveal = qScopeGuard([this] {
    updateMessageBubbleWidths();
    settleMessageLayout();
    scrollMessagesToBottom();
    messageScroll_->setUpdatesEnabled(true);
  });
  QObject::disconnect(messageScrollToBottomConn_);
  followingMessageBottom_ = false;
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
  renderedMessageIds_.clear();
  messageRowById_.clear();
  renderedStatusById_.clear();
  renderedApprovalStateById_.clear();
  loadEarlierButton_ = nullptr;
  activityBubble_ = nullptr;
  const RemoteIMActivitySignal activity = app_.activityForPeer(peerId);
  renderedEmptyView_ = messages.isEmpty() && activity.activityId.isEmpty();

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

  // 布局固定结构：[0]=加载更早按钮（无更早时隐藏），随后消息行，末尾弹簧。
  loadEarlierButton_ =
      new QPushButton(QStringLiteral("加载更早的消息"), messageContainer_);
  loadEarlierButton_->setObjectName(QStringLiteral("loadEarlierButton"));
  loadEarlierButton_->setCursor(Qt::PointingHandCursor);
  UiZoom::setStyle(loadEarlierButton_, QStringLiteral(R"(
        QPushButton#loadEarlierButton {
            background: #f0f0f0;
            border: 1px solid #dedede;
            border-radius: 14px;
            color: #525252;
            font-size: @metadata;
            font-weight: 700;
            padding: 5px 14px;
        }
        QPushButton#loadEarlierButton:hover {
            background: #dedede;
        }
    )"));
  connect(loadEarlierButton_, &QPushButton::clicked, this,
          [this] { requestEarlierMessages(true); });
  auto *buttonRow = new QWidget(messageContainer_);
  auto *buttonRowLayout = new QHBoxLayout(buttonRow);
  buttonRowLayout->setContentsMargins(0, 0, 0, 0);
  buttonRowLayout->addStretch(1);
  buttonRowLayout->addWidget(loadEarlierButton_);
  buttonRowLayout->addStretch(1);
  messageLayout_->addWidget(buttonRow);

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
  messageLayout_->addStretch(1);
  reconcileImToolGroups(messages);
  updateActivityBubble();
  updateLoadEarlierVisibility();

  QTimer::singleShot(0, this, [this, peerId, renderGeneration, renderedApprovalIds] {
    if (messageRenderGeneration_ != renderGeneration || renderedPeerId_ != peerId ||
        app_.chatState().selectedPeerId() != peerId)
      return;
    QTimer::singleShot(0, this, [this, peerId, renderGeneration, renderedApprovalIds] {
      if (messageRenderGeneration_ != renderGeneration || renderedPeerId_ != peerId ||
          app_.chatState().selectedPeerId() != peerId)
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

  // 窗口剩余部分分块补渲染：每块走一轮事件循环，点击先出画面、补排版在后台
  // 落地。块不能太大，否则单块又是一次可感知的停顿。
  if (syncRows < window) {
    constexpr int kFillChunkRows = 6;
    const int targetRows = window;
    auto fillStep = std::make_shared<std::function<void()>>();
    const std::weak_ptr<std::function<void()>> weakFill = fillStep;
    *fillStep = [this, peerId, renderGeneration, targetRows, weakFill, kFillChunkRows]() {
      // 切走了/整屏重建了就停；窗口补满也停。
      if (messageRenderGeneration_ != renderGeneration || renderedPeerId_ != peerId ||
          app_.chatState().selectedPeerId() != peerId)
        return;
      if (renderedMessageIds_.size() >= targetRows)
        return;
      const QList<RemoteIMMessage> messages =
          app_.chatState().messagesWith(peerId);
      int head = messages.size();
      for (int i = 0; i < messages.size(); ++i) {
        if (messageRowById_.contains(messages.at(i).id)) {
          head = i;
          break;
        }
      }
      prependRenderWindow(messages, qMax(0, head - kFillChunkRows), true);
      if (auto next = weakFill.lock())
        QTimer::singleShot(0, this, [next] { (*next)(); });
    };
    QTimer::singleShot(30, this, [fillStep] { (*fillStep)(); });
  }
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
  constexpr int kLayoutBase = 1; // [0] 是加载更早按钮行
  QStringList newIds;
  for (int i = newHeadIndex; i < currentHead; ++i) {
    const RemoteIMMessage &message = messages.at(i);
    QWidget *row = createMessageBubble(message);
    setMessageRowDivider(row, i > 0);
    messageLayout_->insertWidget(kLayoutBase + (i - newHeadIndex), row);
    row->show();
    newIds.append(message.id);
    messageRowById_.insert(message.id, row);
    renderedStatusById_.insert(message.id, message.status);
    renderedApprovalStateById_.insert(message.id,
                                      approvalDisplayState(message));
  }
  renderedMessageIds_ = newIds + renderedMessageIds_;
  renderedWindowByPeer_.insert(app_.chatState().selectedPeerId(),
                               renderedMessageIds_.size());
  reconcileImToolGroups(messages);
  updateLoadEarlierVisibility();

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
  const QString peerId = app_.chatState().selectedPeerId();
  const auto restore = [this, peerId, bar, oldMax, oldValue, anchor, anchorY, anchorGeneration] {
    if (anchorGeneration != earlierAnchorGeneration_ || renderedPeerId_ != peerId ||
        app_.chatState().selectedPeerId() != peerId) return;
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
  if (messageRowById_.contains(messageId))
    return true;
  const QString peer = app_.chatState().selectedPeerId();
  if (peer.isEmpty())
    return false;
  const QList<RemoteIMMessage> messages = app_.chatState().messagesWith(peer);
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
  const QString peer = app_.chatState().selectedPeerId();
  if (imToolCardPresentationOwner_ != owner || imToolCardPresentationPeer_ != peer) {
    imToolCardPresentationById_.clear();
    imToolCardPresentationOwner_ = owner;
    imToolCardPresentationPeer_ = peer;
  }
  auto found = imToolCardPresentationById_.find(message.id);
  if (found != imToolCardPresentationById_.end() && found->json == message.toolCardJson)
    return found->card;

  ImToolCardPresentation presentation;
  presentation.json = message.toolCardJson;
  presentation.card = QJsonDocument::fromJson(message.toolCardJson.toUtf8()).object();
  const auto &card = presentation.card;
  const QStringList fields{QStringLiteral("scopeKey"), QStringLiteral("peerId"),
                           QStringLiteral("sourceSessionId"), QStringLiteral("threadId"),
                           QStringLiteral("turnId")};
  QJsonArray identity;
  bool canonical = card.value(QStringLiteral("schema")).toString() ==
                       QStringLiteral("multi-ai-code-tool-card") &&
                   card.value(QStringLiteral("version")).toInt() == 1 &&
                   card.value(QStringLiteral("cardKey")).toString() == message.id &&
                   card.value(QStringLiteral("peerId")).toString() == peer;
  for (const QString &field : fields) {
    const QString value = card.value(field).toString();
    canonical &= !value.trimmed().isEmpty();
    identity.append(value);
  }
  // Legacy or incomplete identity remains a standalone card. Command text and
  // timestamps cannot establish ownership or the boundary of a tool run.
  if (canonical) {
    presentation.identity = QString::fromUtf8(QJsonDocument(identity).toJson(QJsonDocument::Compact));
    presentation.taskId = card.value(QStringLiteral("taskId")).toString();
  }
  imToolCardPresentationById_.insert(message.id, presentation);
  return presentation.card;
}

void MainWindow::reconcileImToolGroups(const QList<RemoteIMMessage> &messages) {
  const QString owner = app_.chatState().ownerUserId();
  const QString peer = app_.chatState().selectedPeerId();
  if (renderedPeerId_ != peer) return;
  if (imToolCardPresentationOwner_ != owner || imToolCardPresentationPeer_ != peer) {
    imToolCardPresentationById_.clear();
    imToolCardPresentationOwner_ = owner;
    imToolCardPresentationPeer_ = peer;
  }
  struct Run {
    QString identity;
    QString taskId;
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
    const bool owned = message.direction == RemoteIMMessageDirection::Incoming
        ? message.fromUserId == peer && message.toUserId == owner
        : message.fromUserId == owner && message.toUserId == peer;
    if (!owned || !message.hasToolCard || message.hasToolFrame ||
        message.origin != RemoteIMMessageOrigin::Machine || message.hasImage ||
        message.hasFile || message.hasVoice || message.hasVideo || message.hasQuote ||
        message.hasApprovalRequest || message.hasApprovalDecision) {
      finishRun();
      continue;
    }
    const QJsonObject card = cachedImToolCardData(message);
    const auto found = imToolCardPresentationById_.constFind(message.id);
    if (found == imToolCardPresentationById_.cend() || found->identity.isEmpty()) {
      finishRun();
      continue;
    }
    const QString identity = QString::fromUtf8(QJsonDocument(QJsonArray{
        found->identity, QString::number(static_cast<int>(message.direction)),
        message.fromUserId, message.toUserId}).toJson(QJsonDocument::Compact));
    // Remember the known task for the whole run: A, missing, B must not bridge
    // two explicit tasks. Missing taskId alone does not reject older cards.
    if (!run.members.isEmpty() &&
        (run.identity != identity || (!run.taskId.isEmpty() &&
         !found->taskId.isEmpty() && run.taskId != found->taskId)))
      finishRun();
    if (run.members.isEmpty()) run.identity = identity;
    if (run.taskId.isEmpty()) run.taskId = found->taskId;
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
        owner, peer, value.identity, value.taskId, value.members.first()})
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
              app_.chatState().selectedPeerId() != peer || renderedPeerId_ != peer)
            return;
          setImToolGroupExpanded(header->property("toolGroupKey").toString(), header->isExpanded());
        });
      }
      retainedHeaders.insert(group.header.data());
      if (group.header->parentWidget() != row) {
        if (QWidget *parent = group.header->parentWidget())
          if (parent->layout()) parent->layout()->removeWidget(group.header);
        group.header->setParent(row);
      }
      auto *layout = static_cast<QBoxLayout *>(row->layout());
      if (layout->indexOf(group.header) < 0) layout->insertWidget(0, group.header, 0, Qt::AlignLeft);
      group.header->setProperty("toolGroupKey", group.key);
      QString title = agentToolGroupTitle(value.states, value.tools);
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
    QWidget *row = messageRowById_.value(id);
    if (!row || !row->findChild<RemoteIMToolCardWidget *>()) continue;
    const auto group = imToolGroups_.constFind(imToolGroupByMessageId_.value(id));
    const bool grouped = group != imToolGroups_.cend();
    const bool expanded = grouped && imToolGroupDisclosureByKey_.value(group->key).expanded;
    const bool first = grouped && !group->renderedMembers.isEmpty() && group->renderedMembers.first() == id;
    // Keep one top-level row per original message ID. Only visibility changes,
    // so layout indices, unread accounting, card selection and pages stay intact.
    row->setVisible(!grouped || expanded || first);
    const auto contents = row->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
    for (QWidget *content : contents) {
      if (content->objectName() != QStringLiteral("remoteImToolGroup"))
        content->setVisible(!grouped || expanded);
    }
  }
  for (const ImToolGroup &group : imToolGroups_) {
    if (!group.header) continue;
    const bool expanded = imToolGroupDisclosureByKey_.value(group.key).expanded;
    group.header->setExpanded(expanded);
    auto *button = group.header->disclosureButton();
    button->setProperty("toolGroupCount", group.members.size());
    button->setProperty("toolGroupExpanded", expanded);
    button->setAccessibleName(button->text());
    button->setAccessibleDescription(expanded ? QStringLiteral("工具组已展开") : QStringLiteral("工具组已收起"));
    group.header->show();
  }
}

void MainWindow::setImToolGroupExpanded(const QString &key, bool expanded) {
  auto found = imToolGroups_.constFind(key);
  if (found == imToolGroups_.cend()) return;
  const QString owner = app_.chatState().ownerUserId();
  const QString peer = app_.chatState().selectedPeerId();
  if (peer != renderedPeerId_) return;
  const QStringList members = found->members;
  const QPointer<AgentToolGroupWidget> header = found->header;
  QWidget *viewport = messageScroll_ ? messageScroll_->viewport() : nullptr;
  const int headerY = header && viewport ? header->mapTo(viewport, QPoint()).y() : 0;
  imToolGroupDisclosureByKey_[key] = {expanded, ++imToolGroupDisclosureRevision_};
  // Expanding materializes only this already-loaded run, through the normal
  // render-window helper. It never requests a database page or wire history.
  if (expanded && !members.isEmpty()) ensureMessageRendered(members.first());
  applyImToolGroupVisibility();
  updateMessageBubbleWidths();
  if (header && viewport) QTimer::singleShot(0, this, [this, owner, peer, header, headerY] {
    if (!header || app_.chatState().ownerUserId() != owner ||
        app_.chatState().selectedPeerId() != peer || renderedPeerId_ != peer)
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
  const QString peerId = app_.chatState().selectedPeerId();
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
  constexpr int kLayoutBase = 1; // [0] 是加载更早按钮行
  QStringList resultIds;
  resultIds.reserve(messages.size());
  for (int i = 0; i < messages.size(); ++i) {
    const RemoteIMMessage &message = messages.at(i);
    if (QWidget *existing = messageRowById_.value(message.id)) {
      resultIds.append(message.id);
      setMessageRowDivider(existing, i > 0);
      // 工具增量只更新原卡片；保留展开状态、选择和滚动，不重建消息行。
      if (message.hasToolCard) {
        if (auto *card = existing->findChild<RemoteIMToolCardWidget *>()) {
          card->setCard(cachedImToolCardData(message));
          continue;
        }
      }
      const ApprovalDisplayState approvalState = approvalDisplayState(message);
      if (renderedStatusById_.value(message.id) != message.status ||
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
                                    app_.chatState().selectedPeerId(),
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
  updateLoadEarlierVisibility();

  QTimer::singleShot(
      0, this,
      [this, peerId, prepended, appended, wasNearBottom, oldMax, oldValue,
       appendedApprovalIds] {
        if (renderedPeerId_ != peerId ||
            app_.chatState().selectedPeerId() != peerId)
          return;
        updateMessageBubbleWidths();
        QScrollBar *bar = messageScroll_->verticalScrollBar();
        QObject::disconnect(messageScrollToBottomConn_);
        if (prepended) {
          // 向上翻页：锚定原可视位置（新内容顶入的高度差补偿到滚动值）。
          messageScrollToBottomConn_ =
              connect(bar, &QAbstractSlider::rangeChanged, this,
                      [this, peerId, bar, oldMax, oldValue](int, int max) {
                        if (renderedPeerId_ != peerId ||
                            app_.chatState().selectedPeerId() != peerId) {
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
              app_.chatState().selectedPeerId() != peerId)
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
                       .arg(messageId, app_.chatState().selectedPeerId(),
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
    ++earlierMessagesGeneration_;
    ++earlierAnchorGeneration_;
    QObject::disconnect(earlierAnchorConnection_);
    earlierAnchorConnection_ = {};
    if (earlierMessagesPending_) {
        earlierMessagesPending_ = false;
        updateLoadEarlierVisibility();
    }
}

void MainWindow::requestEarlierMessages(bool manual) {
    if (!messageScroll_ || earlierMessagesPending_ || renderedPeerId_.isEmpty() ||
        renderedPeerId_ != app_.chatState().selectedPeerId())
        return;
    const auto* bar = messageScroll_->verticalScrollBar();
    if (!manual && (bar->isSliderDown() || bar->value() > qMax(UiZoom::s(160), bar->pageStep()))) return;
    const bool hasMemory = app_.chatState().messageCountWith(renderedPeerId_) > renderedMessageIds_.size();
    if (!hasMemory && !app_.hasEarlierMessages(renderedPeerId_)) return;
    earlierMessagesPending_ = true;
    updateLoadEarlierVisibility();
    const QString peer = renderedPeerId_;
    const quint64 generation = ++earlierMessagesGeneration_;
    QTimer::singleShot(0, this,
                       [this, peer, generation, manual] { continueEarlierMessages(peer, generation, manual, 0, {}); });
}

void MainWindow::continueEarlierMessages(const QString& peer, quint64 generation, bool manual, int pages,
                                         const QString& targetId) {
    if (generation != earlierMessagesGeneration_ || peer != renderedPeerId_ ||
        peer != app_.chatState().selectedPeerId())
        return;
    const auto finish = [this] {
        earlierMessagesPending_ = false;
        updateLoadEarlierVisibility();
    };
    auto messages = app_.chatState().messagesWith(peer);
    auto headIndex = [this](const QList<RemoteIMMessage>& list) -> int {
        for (int i = 0; i < list.size(); ++i)
            if (messageRowById_.contains(list.at(i).id)) return i;
        return int(list.size());
    };
    int head = headIndex(messages);
    QString target = targetId;
    if (target.isEmpty()) {
        if (pages >= (manual ? 1 : 3)) {
            finish();
            return;
        }
        if (head == 0 && app_.hasEarlierMessages(peer)) {
            if (app_.loadEarlierMessages(peer) <= 0) {
                finish();
                return;
            }
            if (generation != earlierMessagesGeneration_ || peer != renderedPeerId_) return;
            messages = app_.chatState().messagesWith(peer);
            head = headIndex(messages);
        }
        if (head <= 0 || messages.isEmpty()) {
            finish();
            return;
        }
        target = messages.at(qMax(0, head - kMessageRenderWindow)).id;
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
        prependRenderWindow(messages, qMax(wanted, head - 6), true);
        QTimer::singleShot(16, this, [this, peer, generation, manual, pages, target] {
            continueEarlierMessages(peer, generation, manual, pages, target);
        });
        return;
    }
    const auto* bar = messageScroll_->verticalScrollBar();
    if (manual || bar->value() > qMax(UiZoom::s(160), bar->pageStep())) {
        finish();
        return;
    }
    QTimer::singleShot(16, this, [this, peer, generation, manual, pages] {
        continueEarlierMessages(peer, generation, manual, pages, {});
    });
}

void MainWindow::updateLoadEarlierVisibility() {
  if (!loadEarlierButton_)
    return;
  const QString peer = app_.chatState().selectedPeerId();
  // 按钮承担两件事：补渲染内存里没画的窗口外消息，以及内存用尽后向 DB 翻页。
  const bool unrenderedInMemory =
      app_.chatState().messageCountWith(peer) > renderedMessageIds_.size();
  loadEarlierButton_->setVisible(unrenderedInMemory ||
                                 app_.hasEarlierMessages(peer));
  loadEarlierButton_->setEnabled(!earlierMessagesPending_);
  loadEarlierButton_->setText(earlierMessagesPending_ ? QStringLiteral("正在加载更早的消息…")
                                                     : QStringLiteral("加载更早的消息"));
}

void MainWindow::updateActivityBubble() {
  const QString peerId = app_.chatState().selectedPeerId();
  const RemoteIMActivitySignal activity = app_.activityForPeer(peerId);
  const bool hasActivity = !activity.activityId.isEmpty();
  if (renderedEmptyView_) {
    if (hasActivity)
      rebuildMessageList(peerId, app_.chatState().messagesWith(peerId));
    return;
  }
  if (activityBubble_) {
    messageLayout_->removeWidget(activityBubble_);
    activityBubble_->deleteLater();
    activityBubble_ = nullptr;
  }
  if (!hasActivity) {
    if (app_.chatState().messagesWith(peerId).isEmpty()) {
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
  layout->addWidget(new RemoteIMActivityBubble(activity, row));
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
    status->setText(QStringLiteral("等待你处理的好友申请"));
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
  if (app_.chatState().selectedPeerId().isEmpty())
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
      if (!frag.isValid() || !frag.charFormat().isImageFormat())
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

bool MainWindow::openCloudVideo(const QString& name, std::shared_ptr<MaiCloudVod> source) {
#if defined(MAICHAT_HAS_FFPLAY)
  if (!source || !maiChatAccountIdProvider_ || maiChatAccountIdProvider_().isEmpty()) return false;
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
  if (dialog->prepareAndShow()) return true;
  dialog->close();
  return false;
#else
  Q_UNUSED(name);
  Q_UNUSED(source);
  return false;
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

void MainWindow::openVideoPreview(const RemoteIMVideoAttachment &attachment) {
  const QString path = attachment.localPath.trimmed();
  if (path.isEmpty() || !QFile::exists(path)) {
    AppMessageDialog::show(
        this, AppMessageDialog::Kind::Warning, QStringLiteral("无法播放"),
        QStringLiteral("视频尚未下载完成或本地缓存已被清理。"));
    return;
  }
#if defined(MAICHAT_HAS_FFPLAY)
  if (!openVideoWindow(path))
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
  if (!peerId.isEmpty() && peerId != app_.chatState().selectedPeerId())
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
  const auto findLoadedMessage = [this, &sdkMsgId, &prefix]() -> QString {
    QString best;
    int bestIndex = std::numeric_limits<int>::max();
    app_.chatState().forEachMessageWith(
        app_.chatState().selectedPeerId(),
        [&sdkMsgId, &prefix, &best,
         &bestIndex](const RemoteIMMessage &message) {
          if (message.id == sdkMsgId) {
            best = message.id;
            return;
          }
          if (!message.id.startsWith(prefix))
            return;
          bool ok = false;
          const int index =
              QStringView(message.id).mid(prefix.size()).toInt(&ok);
          if (ok && index < bestIndex) {
            bestIndex = index;
            best = message.id;
          }
        });
    return best;
  };

  // 被引用的消息常常比当前已加载的范围更早——重开会话只加载最近一页。
  // 用户点的是「带我去那条」，所以先按页往回加载再找，而不是直接放弃。
  constexpr int kMaxPagesToLoad = 20;
  const QString peerId = app_.chatState().selectedPeerId();
  for (int page = 0;; ++page) {
    const QString hit = findLoadedMessage();
    if (!hit.isEmpty()) {
      // highlightMessage 内部会把渲染窗口扩到覆盖命中并滚动过去。
      highlightMessage(hit);
      return;
    }
    if (page >= kMaxPagesToLoad)
      break;
    if (!app_.hasEarlierMessages(peerId))
      break;
    if (app_.loadEarlierMessages(peerId) <= 0)
      break;
  }

  // 翻到头也没有：原消息不在本地（别的设备发的、或本地已清理）。引用块里的
  // 快照已经把内容显示出来了，但必须说一声——点了完全没反应最让人困惑，
  // 而这个块还带着手型光标，等于承诺了会有反应。
  showToast(QStringLiteral("原消息不在本地记录中"), 15, 1600);
}

namespace {

// 会随宽度变化重新计算省略号的单行标签。
//
// QLabel 不会自动省略：setWordWrap(false) 只是把超出的部分**硬裁掉**，
// 裁在半个字上，看起来像渲染坏了。摘要虽然已经限到 120 字，
// 但气泡宽度装不下 120 个汉字，所以一定会触发。
class ElidedLabel : public QLabel {
public:
  using QLabel::QLabel;

  void setFullText(const QString &text) {
    fullText_ = text;
    applyElide();
  }

  QSize minimumSizeHint() const override {
    // 不让完整文本决定最小宽度，否则气泡会被一条长引用撑爆。
    return QSize(0, QLabel::minimumSizeHint().height());
  }

protected:
  void resizeEvent(QResizeEvent *event) override {
    QLabel::resizeEvent(event);
    applyElide();
  }

private:
  QString fullText_;

  void applyElide() {
    if (fullText_.isEmpty())
      return;
    const int available = qMax(0, width());
    QLabel::setText(available <= 0 ? fullText_
                                   : fontMetrics().elidedText(
                                         fullText_, Qt::ElideRight, available));
  }
};

} // namespace

namespace {

// 引用块要整块可点。QWidget 自己不发点击信号，套一个只管 mouseReleaseEvent 的
// 小子类，比在 MainWindow::eventFilter 里按 objectName 分发要干净——那种分发
// 以后每多一个可点部件都得回去改同一个函数。
class ClickableWidget final : public QWidget {
public:
  ClickableWidget(QWidget *parent, std::function<void()> onClick)
      : QWidget(parent), onClick_(std::move(onClick)) {}

protected:
  void mouseReleaseEvent(QMouseEvent *event) override {
    // 只认「按下和松开都在块内」的左键，和按钮的判定一致：
    // 从块里按下拖出去再松手不该触发跳转。
    if (event->button() == Qt::LeftButton && rect().contains(event->pos()) &&
        onClick_) {
      onClick_();
    }
    QWidget::mouseReleaseEvent(event);
  }

private:
  std::function<void()> onClick_;
};

} // namespace

QWidget *MainWindow::createQuoteBlock(const RemoteIMMessage &message,
                                      QWidget *parent) {
  if (!message.hasQuote || message.quote.digest.isEmpty())
    return nullptr;

  const QString quoteMsgId = message.quote.msgId;
  // 只有拿得到原始 SDK 消息 ID 时才做成可点的。没有 ID 的引用块照常显示，
  // 但既不给手型光标也不装点击处理——点了没反应比不可点更让人困惑。
  QWidget *block =
      quoteMsgId.isEmpty()
          ? new QWidget(parent)
          : new ClickableWidget(parent, [this, quoteMsgId] {
              // 定位可能触发「加载更早」，那会整屏刷新、重建气泡——在被点部件
              // 自己的事件处理里同步做这件事，等于在自己脚下拆房子。
              const QString peerId = app_.chatState().selectedPeerId();
              QTimer::singleShot(0, this, [this, peerId, quoteMsgId] {
                if (app_.chatState().selectedPeerId() == peerId)
                  jumpToQuotedMessage(quoteMsgId);
              });
            });
  block->setObjectName(QStringLiteral("messageQuoteBlock"));
  auto *layout = new QHBoxLayout(block);
  layout->setContentsMargins(UiZoom::s(9), UiZoom::s(6), UiZoom::s(9),
                             UiZoom::s(6));
  layout->setSpacing(UiZoom::s(8));

  auto *bar = new QLabel(block);
  bar->setObjectName(QStringLiteral("messageQuoteBar"));
  bar->setFixedWidth(UiZoom::s(3));
  layout->addWidget(bar);

  const QString sender = message.quote.senderId.trimmed();
  auto *text = new ElidedLabel(block);
  text->setObjectName(QStringLiteral("messageQuoteText"));
  text->setFullText(sender.isEmpty()
                        ? message.quote.digest
                        : sender + QStringLiteral("：") + message.quote.digest);
  // 引用块是单行摘要，超出用省略号，绝不让它把气泡撑高。
  text->setWordWrap(false);
  text->setTextInteractionFlags(Qt::NoTextInteraction);
  text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  layout->addWidget(text, 1);

  if (!quoteMsgId.isEmpty()) {
    block->setCursor(Qt::PointingHandCursor);
    block->setProperty("quoteMsgId", quoteMsgId);
  }

  UiZoom::setStyle(block, QStringLiteral(R"(
        #messageQuoteBlock {
            background: rgba(23, 23, 23, 0.04);
            border-radius: 8px;
        }
        #messageQuoteBar {
            background: #a3a3a3;
            border-radius: 2px;
        }
        #messageQuoteText {
            color: #525252;
            font-size: @metadata;
            background: transparent;
        }
    )"));
  return block;
}

// 作用：按消息类型组装文本、媒体和操作气泡，并为每个组件建立稳定的父子关系。
// 气泡几何尺寸由真实内容和当前宽度确定；附件加载只更新该行，不重建整个消息页。
QWidget *MainWindow::createMessageBubble(const RemoteIMMessage &message) {
  const bool outgoing = message.direction == RemoteIMMessageDirection::Outgoing;
  const bool expandedTextBubble = message.hasToolCard || message.hasApprovalRequest ||
                                  (!message.hasImage && !message.hasFile &&
                                   !message.hasVideo && !message.hasVoice &&
                                   (!outgoing || message.text.size() >= 50 ||
                                    message.text.contains(QLatin1Char('\n'))));
  const bool fullWidthBody = !outgoing || message.hasToolCard;
  auto *row = new QWidget(messageContainer_);
  row->setObjectName(outgoing ? QStringLiteral("messageRowOutgoing")
                              : QStringLiteral("messageRowIncoming"));
  row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto *rowLayout = new QBoxLayout(
      fullWidthBody ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, row);
  rowLayout->setContentsMargins(0, 0, 0, 0);
  rowLayout->setSpacing(UiZoom::s(fullWidthBody ? 4 : MessageRowGap));

  auto *bubble = new QWidget(row);
  bubble->setObjectName(outgoing && !message.hasToolCard ? QStringLiteral("messageBubbleOutgoing")
                                                       : QStringLiteral("messageBubbleIncoming"));
  bubble->setProperty("fullWidthBody", fullWidthBody);
  bubble->setProperty("expandedTextBubble", expandedTextBubble);
  // 普通发送正文按真实排版收窄；字数和换行并不代表它一定需要占满整行。
  // 带引用或交互卡片的气泡继续由其完整子布局决定尺寸。
  bubble->setProperty("compactTextBubble", outgoing && !message.hasToolCard && !message.hasQuote &&
      !message.hasApprovalRequest && !message.hasImage && !message.hasFile &&
      !message.hasVideo && !message.hasVoice);
  applyMessageBubbleWidth(bubble, expandedTextBubble);
  bubble->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  // 取消消息外框；发送仍用浅蓝底区分，接收正文融入聊天背景。
  UiZoom::setStyle(bubble,
      outgoing && !message.hasToolCard
          ? QStringLiteral("#messageBubbleOutgoing{background:#f0f0f0;border:0;"
                           "border-radius:12px;}")
          : QStringLiteral(
                "#messageBubbleIncoming{background:transparent;border:0;}"));

  auto *bubbleLayout = new QVBoxLayout(bubble);
  const int verticalPadding = UiZoom::s(8);
  // The Markdown line box includes leading below the visible text. Share
  // that space between both sides of an ordinary outgoing text bubble.
  const int opticalInset = bubble->property("compactTextBubble").toBool()
      ? qMin(verticalPadding, qRound(UiZoom::textPixels(UiZoom::TextRole::Body)
                                     * TypographyTokens::kLineGapRatio / 2)) : 0;
  bubbleLayout->setContentsMargins(fullWidthBody ? 0 : UiZoom::s(14),
                                   verticalPadding + opticalInset, UiZoom::s(14),
                                   verticalPadding - opticalInset);
  bubbleLayout->setSpacing(7);

  // 引用块在正文之上，和聊天软件的惯例一致：先看到「在回复什么」，再看到回复内容。
  if (QWidget *quoteBlock = createQuoteBlock(message, bubble)) {
    bubbleLayout->addWidget(quoteBlock);
  }

  const bool inlineDate = !message.hasImage && !message.hasFile &&
                          !message.hasVideo && !message.hasVoice &&
                          !message.hasApprovalRequest && !message.hasToolCard;

  // 工具卡及媒体/文本分支只负责气泡主体；时间、投递状态和审批控件在主体之后统一组装。
  // 附件路径可能暂时没有实体文件，视图要保留可恢复的占位与打开反馈。
  auto *contentRow = new QHBoxLayout();
  contentRow->setContentsMargins(0, 0, 0, 0);
  contentRow->setSpacing(10);
  QLabel *deliveryStatusLabel = nullptr;

  if (message.hasToolCard) {
    auto *card = new RemoteIMToolCardWidget(message.id, bubble);
    card->setCard(cachedImToolCardData(message));
    card->setExpanded(expandedToolCards_.value(message.id, false));
    card->expansionChanged = [this, id = message.id](bool expanded) {
      expandedToolCards_.insert(id, expanded);
      // 仅保存界面偏好；完整工具记录由普通消息库持有，不复制到窗口缓存。
      if (expandedToolCards_.size() > 4096) expandedToolCards_.erase(expandedToolCards_.begin());
    };
    contentRow->addWidget(card, 1);
  } else if (message.hasImage) {
    {
      auto *imageLabel = new ClickableImageLabel(
          message.image.localPath,
          [this](const QString &path, QWidget *source) { openImagePreview(path, source); }, bubble);
      imageLabel->setObjectName(QStringLiteral("messageImageLabel"));
      // 高分屏（DPR>1）按物理分辨率解码并声明
      // DPR，否则缩略图被绘制层二次放大而发虚； 控件尺寸用逻辑值（物理尺寸 /
      // DPR）。
      const qreal thumbDpr = imageLabel->devicePixelRatioF();
      const QSize targetPixels =
          (QSizeF(UiZoom::s(280), UiZoom::s(200)) * thumbDpr).toSize();
      // 接收缩略图的可见像素贴齐正文左沿；占位尺寸与发送消息原排布保持稳定。
      imageLabel->setAlignment((outgoing ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter);
      // 先按目标尺寸占位，避免解码回来时气泡高度突变把列表顶得乱跳。
      imageLabel->setMinimumSize((QSizeF(targetPixels) / thumbDpr).toSize());
      // 共享图片加载器后台解码，GUI线程仅将结果贴回同一个QLabel。
      MessageImageLoader::instance().loadInto(
          message.image.localPath, targetPixels, imageLabel,
          [imageLabel, thumbDpr] {
            imageLabel->setText(QStringLiteral("图片暂不可预览"));
            imageLabel->setMinimumSize(QSize());
            Q_UNUSED(thumbDpr);
          });
      // 右键菜单（飞书式）：复制图片 / 预览 / 保存到本地。
      imageLabel->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(imageLabel, &QLabel::customContextMenuRequested, this,
              [this, imageLabel, image = message.image,
               quoted = message](const QPoint &pos) {
                QMenu menu(imageLabel);
                applyMessageContextMenuStyle(menu);
                QAction *replyAction = menu.addAction(QStringLiteral("回复"));
                QAction *forwardAction = menu.addAction(
                    makeLineIcon(LineIconKind::Forward, kMenuIconColor),
                    QStringLiteral("转发"));
                menu.addSeparator();
                QAction *copyAction = menu.addAction(
                    makeLineIcon(LineIconKind::Copy, kMenuIconColor),
                    QStringLiteral("复制"));
                QAction *previewAction = menu.addAction(
                    makeLineIcon(LineIconKind::Preview, kMenuIconColor),
                    QStringLiteral("预览"));
                menu.addSeparator();
                QAction *saveAction = menu.addAction(
                    makeLineIcon(LineIconKind::Download, kMenuIconColor),
                    QStringLiteral("保存到本地…"));
                QAction *chosen = menu.exec(imageLabel->mapToGlobal(pos));
                if (chosen == replyAction) {
                  beginReplyTo(quoted);
                } else if (chosen == forwardAction) {
                  openForwardDialog(quoted);
                } else if (chosen == copyAction) {
                  // 位图 + 文件 URL
                  // 一起放剪贴板：贴到聊天/文档得到图片，贴到资源管理器得到文件。
                  const QImage imageData = desktopReadRasterFile(image.localPath).image;
                  if (imageData.isNull()) {
                    AppMessageDialog::show(
                        this, AppMessageDialog::Kind::Warning,
                        QStringLiteral("复制失败"),
                        QStringLiteral("图片缓存已不存在，无法复制。"));
                    return;
                  }
                  auto *mimeData = new QMimeData();
                  mimeData->setImageData(imageData);
                  mimeData->setUrls({QUrl::fromLocalFile(image.localPath)});
                  QApplication::clipboard()->setMimeData(mimeData);
                } else if (chosen == previewAction) {
                  openImagePreview(image.localPath, imageLabel);
                } else if (chosen == saveAction) {
                  saveFileAttachmentToLocal(RemoteIMFileAttachment{
                      image.localPath, QFileInfo(image.localPath).fileName(),
                      QString(), image.sizeBytes});
                }
              });
      contentRow->addWidget(imageLabel);
    }
  } else if (message.hasVoice) {
    // 语音气泡：时长 + 点击用系统播放器打开。腾讯 IM 的语音多是 AMR/SILK，
    // Qt Multimedia 在 Windows 上不一定解得了，交给系统关联程序更可靠。
    auto *voiceButton = new QPushButton(bubble);
    voiceButton->setObjectName(QStringLiteral("messageVoiceButton"));
    voiceButton->setCursor(Qt::PointingHandCursor);
    const int seconds = qMax(1, message.voice.durationSeconds);
    voiceButton->setText(QStringLiteral("🔊 语音 %1\"").arg(seconds));
    voiceButton->setMinimumWidth(UiZoom::s(120 + qMin(seconds, 30) * 4));
    voiceButton->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    UiZoom::setStyle(voiceButton, QStringLiteral(R"(
            QPushButton#messageVoiceButton {
                background: #fafafa;
                border: 1px solid #dedede;
                border-radius: 8px;
                color: #171717;
                font-size: @detail;
                padding: 10px 14px;
                text-align: left;
            }
            QPushButton#messageVoiceButton:hover {
                border-color: #171717;
                background: #f5f5f5;
            }
        )"));
    connect(voiceButton, &QPushButton::clicked, this,
            [this, path = message.voice.localPath]() {
              if (path.trimmed().isEmpty() || !QFile::exists(path)) {
                AppMessageDialog::show(
                    this, AppMessageDialog::Kind::Warning,
                    QStringLiteral("无法播放"),
                    QStringLiteral("语音尚未下载完成或本地缓存已被清理。"));
                return;
              }
              QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            });
    voiceButton->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(voiceButton, &QPushButton::customContextMenuRequested, this,
            [this, voiceButton, quoted = message](const QPoint &pos) {
              QMenu menu(voiceButton);
              applyMessageContextMenuStyle(menu);
              QAction *replyAction = menu.addAction(QStringLiteral("回复"));
              QAction *forwardAction = menu.addAction(
                  makeLineIcon(LineIconKind::Forward, kMenuIconColor),
                  QStringLiteral("转发"));
              QAction *chosen = menu.exec(voiceButton->mapToGlobal(pos));
              if (chosen == replyAction)
                beginReplyTo(quoted);
              else if (chosen == forwardAction)
                openForwardDialog(quoted);
            });
    contentRow->addWidget(voiceButton);
  } else if (message.hasVideo) {
    // 视频气泡：封面 + 中心播放角标，点击开播。封面拿不到（老消息、或生成失败）
    // 时退化成深色底 + 角标，仍然可点——不能因为没有封面就让视频打不开。
    auto *videoButton = new QPushButton(bubble);
    videoButton->setObjectName(QStringLiteral("messageVideoButton"));
    videoButton->setCursor(Qt::PointingHandCursor);
    videoButton->setFlat(true);

    constexpr int kCoverMaxWidth = 240;
    // 封面同样不在这里同步解码：先摆一张纯色占位，解码回来再把带角标的封面换上。
    const int coverWidth = UiZoom::s(kCoverMaxWidth);
    const int coverHeight = UiZoom::s(135);
    const qreal coverDpr = videoButton->devicePixelRatioF();
    QPixmap cover((QSizeF(coverWidth, coverHeight) * coverDpr).toSize());
    cover.setDevicePixelRatio(coverDpr);
    cover.fill(QColor(0x17, 0x17, 0x17));
    // 播放角标画进封面本身：QPushButton 的 icon 只有一层，叠控件在这里
    // 会被气泡的布局挤走。
    // 抽成 lambda：占位封面和随后解码回来的真封面都要画同一个角标。
    auto paintPlayBadge = [](QPixmap &target) {
      QPainter painter(&target);
      painter.setRenderHint(QPainter::Antialiasing, true);
      const QSizeF logicalSize =
          QSizeF(target.size()) / target.devicePixelRatioF();
      const QPointF center(logicalSize.width() / 2.0,
                           logicalSize.height() / 2.0);
      const double radius =
          qMin(logicalSize.width(), logicalSize.height()) * 0.16;
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0, 0, 0, 110));
      painter.drawEllipse(center, radius, radius);
      QPainterPath triangle;
      const double half = radius * 0.62;
      const double shift = half * 0.18;
      triangle.moveTo(center.x() - half * 0.55 + shift, center.y() - half);
      triangle.lineTo(center.x() - half * 0.55 + shift, center.y() + half);
      triangle.lineTo(center.x() + half * 0.85 + shift, center.y());
      triangle.closeSubpath();
      painter.setBrush(QColor(255, 255, 255, 230));
      painter.drawPath(triangle);
    };
    paintPlayBadge(cover);
    videoButton->setIcon(QIcon(cover));
    videoButton->setIconSize(QSize(coverWidth, coverHeight));
    // 老版 Mac 上传的封面可能就是占位图。本地视频存在时从原文件后台解码
    // 首帧，失败才沿用 SDK 封面；不改消息原文或下载状态，不在 UI 线程解码。
    const QSize targetPixels = (QSizeF(coverWidth, coverHeight) * coverDpr).toSize();
    const auto showFrame = [videoButton, targetPixels, coverDpr, paintPlayBadge](const QPixmap& loaded) {
      QPixmap composed = loaded.scaled(targetPixels, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
      composed.setDevicePixelRatio(coverDpr);
      paintPlayBadge(composed);
      videoButton->setIcon(QIcon(composed));
    };
    const auto loadCover = [path = message.video.coverPath, targetPixels, videoButton, showFrame] {
      if (!path.trimmed().isEmpty())
        MessageImageLoader::instance().load(path, targetPixels, videoButton, showFrame, {}, true);
    };
    if (QFileInfo(message.video.localPath).isFile())
      MessageImageLoader::instance().load(message.video.localPath, targetPixels, videoButton, showFrame, loadCover, true);
    else
      loadCover();
    videoButton->setFixedSize(coverWidth, coverHeight);
    UiPalette::setStyleSheet(videoButton,
        QStringLiteral("QPushButton#messageVideoButton { border: none; "
                       "padding: 0; background: transparent; }"));
    const QString durationText =
        message.video.durationSeconds > 0
            ? QStringLiteral("%1:%2")
                  .arg(message.video.durationSeconds / 60, 2, 10,
                       QLatin1Char('0'))
                  .arg(message.video.durationSeconds % 60, 2, 10,
                       QLatin1Char('0'))
            : QString();
    const QString sizeText = fileSizeText(message.video.sizeBytes);
    QStringList parts;
    if (!durationText.isEmpty())
      parts << durationText;
    if (!sizeText.isEmpty())
      parts << sizeText;
    videoButton->setToolTip(parts.isEmpty()
                                ? QStringLiteral("点击播放")
                                : QStringLiteral("点击播放 · %1")
                                      .arg(parts.join(QStringLiteral(" · "))));
    connect(
        videoButton, &QPushButton::clicked, this,
        [this, attachment = message.video]() { openVideoPreview(attachment); });
    videoButton->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(videoButton, &QPushButton::customContextMenuRequested, this,
            [this, videoButton, quoted = message](const QPoint &pos) {
              QMenu menu(videoButton);
              applyMessageContextMenuStyle(menu);
              QAction *replyAction = menu.addAction(QStringLiteral("回复"));
              QAction *forwardAction = menu.addAction(
                  makeLineIcon(LineIconKind::Forward, kMenuIconColor),
                  QStringLiteral("转发"));
              QAction *previewAction = menu.addAction(
                  makeLineIcon(LineIconKind::Preview, kMenuIconColor),
                  QStringLiteral("预览"));
              QAction *chosen = menu.exec(videoButton->mapToGlobal(pos));
              if (chosen == replyAction)
                beginReplyTo(quoted);
              else if (chosen == forwardAction)
                openForwardDialog(quoted);
              else if (chosen == previewAction)
                openVideoPreview(quoted.video);
            });
    contentRow->addWidget(videoButton);
    if (!parts.isEmpty()) {
      auto *metaLabel = new QLabel(parts.join(QStringLiteral(" · ")), bubble);
      UiZoom::setStyle(metaLabel,
          QStringLiteral("color: #737373; font-size: @metadata;"));
      contentRow->addWidget(metaLabel);
    }
  } else if (message.hasFile) {
    // 文件气泡优先使用用户可读名称，并按文档、差异、视频或普通文件选择打开行为。
    // 预览不可用时保留另存为入口，不把尚未下载的缓存路径当成可复制文件。
    auto *fileButton = new QPushButton(bubble);
    fileButton->setObjectName(QStringLiteral("messageFileButton"));
    fileButton->setCursor(Qt::PointingHandCursor);
    const QString displayName =
        message.file.fileName.isEmpty()
            ? QFileInfo(message.file.localPath).fileName()
            : message.file.fileName;
    QString subtitle;
    QString icon = QStringLiteral("📄");
    if (isGitDiffFile(message.file)) {
      icon = QStringLiteral("Δ");
      subtitle = QStringLiteral("代码 Diff · 点击查看");
    } else if (isHtmlFile(message.file)) {
      subtitle = QStringLiteral("HTML 文件，点击预览");
    } else if (isMarkdownFile(message.file)) {
      subtitle = QStringLiteral("Markdown 文件，点击预览");
    } else if (isVideoFile(message.file)) {
      icon = QStringLiteral("🎬");
      const QString size = fileSizeText(message.file.sizeBytes);
      subtitle = size.isEmpty()
                     ? QStringLiteral("视频，点击另存为")
                     : QStringLiteral("视频 · %1，点击另存为").arg(size);
    } else {
      // 普通文件：无内嵌预览，点击直接另存为；有大小时一并展示。
      const QString size = fileSizeText(message.file.sizeBytes);
      subtitle = size.isEmpty()
                     ? QStringLiteral("文件，点击另存为")
                     : QStringLiteral("文件 · %1，点击另存为").arg(size);
    }
    fileButton->setText(
        QStringLiteral("%1 %2\n%3")
            .arg(icon)
            .arg(displayName.isEmpty() ? QStringLiteral("file") : displayName)
            .arg(subtitle));
    fileButton->setMinimumWidth(UiZoom::s(220));
    fileButton->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    UiZoom::setStyle(fileButton, QStringLiteral(R"(
            QPushButton#messageFileButton {
                background: #fafafa;
                border: 1px solid #dedede;
                border-radius: 8px;
                color: #171717;
                font-size: @detail;
                font-weight: 700;
                padding: 10px 12px;
                text-align: left;
            }
            QPushButton#messageFileButton:hover {
                border-color: #171717;
                background: #f5f5f5;
            }
        )"));
    connect(fileButton, &QPushButton::clicked, this,
            [this, attachment = message.file]() {
              if (isPreviewableDocument(attachment)) {
                openFilePreview(attachment);
              } else {
                saveFileAttachmentToLocal(attachment);
              }
            });
    // 右键菜单（飞书式）：复制文件 / 预览（仅文档） / 保存到本地。
    fileButton->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(fileButton, &QPushButton::customContextMenuRequested, this,
            [this, fileButton, attachment = message.file,
             quoted = message](const QPoint &pos) {
              QMenu menu(fileButton);
              applyMessageContextMenuStyle(menu);
              QAction *replyAction = menu.addAction(QStringLiteral("回复"));
              QAction *forwardAction = menu.addAction(
                  makeLineIcon(LineIconKind::Forward, kMenuIconColor),
                  QStringLiteral("转发"));
              menu.addSeparator();
              QAction *copyAction = menu.addAction(
                  makeLineIcon(LineIconKind::Copy, kMenuIconColor),
                  QStringLiteral("复制"));
              QAction *previewAction =
                  isPreviewableDocument(attachment)
                      ? menu.addAction(
                            makeLineIcon(LineIconKind::Preview, kMenuIconColor),
                            QStringLiteral("预览"))
                      : nullptr;
              menu.addSeparator();
              QAction *saveAction = menu.addAction(
                  makeLineIcon(LineIconKind::Download, kMenuIconColor),
                  QStringLiteral("保存到本地…"));
              QAction *chosen = menu.exec(fileButton->mapToGlobal(pos));
              if (chosen == replyAction) {
                beginReplyTo(quoted);
              } else if (chosen == forwardAction) {
                openForwardDialog(quoted);
              } else if (chosen == copyAction) {
                // 以文件形式放剪贴板：可直接粘贴到资源管理器/聊天窗口。
                if (attachment.localPath.trimmed().isEmpty() ||
                    !QFile::exists(attachment.localPath)) {
                  AppMessageDialog::show(
                      this, AppMessageDialog::Kind::Warning,
                      QStringLiteral("复制失败"),
                      QStringLiteral("文件尚未下载完成或本地缓存已被清理。"));
                  return;
                }
                auto *mimeData = new QMimeData();
                mimeData->setUrls({QUrl::fromLocalFile(attachment.localPath)});
                QApplication::clipboard()->setMimeData(mimeData);
              } else if (previewAction && chosen == previewAction) {
                openFilePreview(attachment);
              } else if (chosen == saveAction) {
                saveFileAttachmentToLocal(attachment);
              }
            });
    contentRow->addWidget(fileButton);
  } else {
    // 纯文本由 Markdown 视图统一排版；回复和转发仍引用这条消息的稳定标识。
    auto *markdownView = new MarkdownMessageView(bubble);
    markdownView->setReplyHandler(
        [this, quoted = message] { beginReplyTo(quoted); });
    markdownView->setForwardHandler(
        [this, forwarded = message] { openForwardDialog(forwarded); });
    markdownView->setMessageMarkdown(
        message.text, inlineDate ? messageTimeText(message) : QString());
    contentRow->addWidget(markdownView, 1);
  }

  const QString status =
      outgoing ? deliveryStatusIndicator(message.status) : QString();
  // 仅发出失败时创建提示；成功消息不生成回执控件，也不预留其尾部宽度。
  // 收到的消息不凭本地状态补一个假回执。
  if (!status.isEmpty()) {
    deliveryStatusLabel = new QLabel(status, row);
    deliveryStatusLabel->setObjectName(QStringLiteral("messageStatusLabel"));
    deliveryStatusLabel->setAlignment(Qt::AlignCenter);
    deliveryStatusLabel->setFixedSize(UiZoom::s(16), UiZoom::s(16));
    const QString receiptColor = QStringLiteral("#737373");
    UiZoom::setStyle(deliveryStatusLabel, QStringLiteral(R"(
            QLabel#messageStatusLabel {
                border: 1px solid %1;
                border-radius: 8px;
                background: transparent;
                color: %1;
                font-size: @metadata;
                font-weight: 700;
                padding: 0;
            }
        )").arg(receiptColor));
  }
  bubbleLayout->addLayout(contentRow);

  if (!outgoing && message.hasApprovalRequest &&
      message.approvalRequest.isValid()) {
    // 审批按钮读取消息模型的最新决定状态；网络回调后重新按模型刷新本行。
    // 已处理、正在发送和可点击必须互斥，避免重复提交审批。
    const QString token = message.approvalRequest.token;
    const ApprovalDisplayState approvalState = approvalDisplayState(message);
    if (approvalState != ApprovalDisplayState::Available) {
      const bool sent = approvalState == ApprovalDisplayState::Sent;
      const bool autoDeclined =
          approvalState == ApprovalDisplayState::AutoDeclined;
      const bool resolved = approvalState == ApprovalDisplayState::Resolved;
      auto *sentLabel =
          new QLabel(autoDeclined ? QStringLiteral("✕ 审批已因新消息自动拒绝")
                     : resolved   ? QStringLiteral("✓ 审批已处理")
                     : sent       ? QStringLiteral("✓ 审批选择已发送")
                                  : QStringLiteral("审批选择正在发送…"),
                     bubble);
      sentLabel->setObjectName(QStringLiteral("approvalSentLabel"));
      UiZoom::setStyle(sentLabel,
          QStringLiteral("QLabel#approvalSentLabel{color:%1;font-size: @detail;"
                         "font-weight:700;"
                         "padding:7px 2px;background:transparent;}")
              .arg(autoDeclined ? QStringLiteral("#737373")
                   : resolved   ? QStringLiteral("#737373")
                                : QStringLiteral("#737373")));
      bubbleLayout->addWidget(sentLabel);
    } else {
      auto *divider = new QFrame(bubble);
      divider->setFrameShape(QFrame::HLine);
      UiPalette::setStyleSheet(divider,
          QStringLiteral("color:#d4d4d4;background:#d4d4d4;max-height:1px;"));
      bubbleLayout->addWidget(divider);

      auto *actions = new QHBoxLayout();
      actions->setContentsMargins(0, 0, 0, 0);
      actions->setSpacing(UiZoom::s(8));
      for (RemoteIMApprovalAction action : message.approvalRequest.actions) {
        auto *button =
            new QPushButton(remoteIMApprovalActionTitle(action), bubble);
        const bool reject = action == RemoteIMApprovalAction::Reject;
        const bool persistent = action == RemoteIMApprovalAction::ApprovePrefix;
        button->setObjectName(
            action == RemoteIMApprovalAction::ApproveOnce
                ? QStringLiteral("approvalApproveOnceButton")
            : persistent ? QStringLiteral("approvalApprovePrefixButton")
                         : QStringLiteral("approvalRejectButton"));
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(UiZoom::s(38));
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        UiZoom::setStyle(button,
            reject ? QStringLiteral("QPushButton{background:transparent;border:"
                                    "1px solid #c62828;"
                                    "border-radius:9px;color:#c62828;font-size:"
                                    "13px;font-weight:700;padding:7px 10px;}"
                                    "QPushButton:hover{background:#f5f5f5;}")
                   : QStringLiteral(
                         "QPushButton{background:%1;border:1px solid "
                         "%1;border-radius:9px;"
                         "color:white;font-size: @detail;font-weight:700;padding:"
                         "7px 10px;}"
                         "QPushButton:hover{background:%2;border-color:%2;}")
                         .arg(persistent ? QStringLiteral("#737373")
                                         : QStringLiteral("#171717"),
                              persistent ? QStringLiteral("#525252")
                                         : QStringLiteral("#171717")));
        connect(
            button, &QPushButton::clicked, this,
            [this, token, action, messageId = message.id] {
              if (submittingApprovalTokens_.contains(token) ||
                  sentApprovalTokens_.contains(token) ||
                  resolvedApprovalTokens_.contains(token) ||
                  autoDeclinedApprovalTokens_.contains(token))
                return;
              qInfo().noquote()
                  << QStringLiteral(
                         "[approval-ui] button-clicked id=%1 peer=%2 action=%3")
                         .arg(messageId, app_.chatState().selectedPeerId(),
                              remoteIMApprovalActionWireName(action));
              submittingApprovalTokens_.insert(token);
              app_.sendApprovalDecision(
                  token, action, [this, token, messageId, action](bool ok) {
                    qInfo().noquote()
                        << QStringLiteral("[approval-ui] decision-finished "
                                          "id=%1 peer=%2 action=%3 ok=%4")
                               .arg(messageId,
                                    app_.chatState().selectedPeerId(),
                                    remoteIMApprovalActionWireName(action),
                                    ok ? QStringLiteral("true")
                                       : QStringLiteral("false"));
                    submittingApprovalTokens_.remove(token);
                    // 不能只改点击时的旧控件：网络回调前切换会话/重建列表后，
                    // 旧控件已销毁。按消息模型重新计算，失败恢复按钮，成功显示已发送。
                    refreshMessages();
                  });
            });
        actions->addWidget(button);
      }
      bubbleLayout->addLayout(actions);
    }
  }

  // 图片/文件带配文时：配文与附件同属一条气泡，上下位置按发送时的排版走。
  // 占位文字（[图片消息]/[文件消息] …）不是真正配文，不再重复展示。
  if ((message.hasImage || message.hasFile) &&
      !message.text.trimmed().isEmpty() &&
      !message.text.startsWith(QStringLiteral("[图片消息] ")) &&
      !message.text.startsWith(QStringLiteral("[文件消息] "))) {
    auto *captionView = new MarkdownMessageView(bubble);
    captionView->setReplyHandler(
        [this, quoted = message] { beginReplyTo(quoted); });
    captionView->setForwardHandler(
        [this, forwarded = message] { openForwardDialog(forwarded); });
    captionView->setMessageMarkdown(message.text);
    if (message.captionAbove) {
      // 附件是这条气泡里先加进来的部件，插到 0 就排到它上面。
      bubbleLayout->insertWidget(0, captionView);
    } else {
      bubbleLayout->addWidget(captionView);
    }
  }
  UiZoom::setStyle(row, QStringLiteral(R"(
        #messageRowIncoming[showMessageDivider="true"], #messageRowOutgoing[showMessageDivider="true"] {
            border-top: 1px solid #ededed;
        }
        #messageTimeLabel {
            color: #171717;
            font-size: @metadata;
            font-weight: 500;
            background: transparent;
        }
        #messageRowOutgoing[searchHit="true"], #messageRowIncoming[searchHit="true"] {
            background: #f5f5f5;
            border-radius: 10px;
        }
    )"));

  auto *bubbleRow = new QHBoxLayout();
  bubbleRow->setContentsMargins(0, 0, 0, 0);
  bubbleRow->setSpacing(UiZoom::s(8));
  bubbleRow->setAlignment(outgoing ? Qt::AlignRight : Qt::AlignLeft);
  bubbleRow->addWidget(bubble);
  int trailingWidth = deliveryStatusLabel ? UiZoom::s(24) : 0;
  if (!inlineDate) {
    // 附件/语音/审批的时间也属于气泡内部，在内容下方右对齐。
    // 不挤占气泡外的横向空间，图片配文和视频卡片使用同一条路径。
    auto *date =
        new QLabel(QStringLiteral("· ") + messageTimeText(message), row);
    date->setObjectName(QStringLiteral("messageTimeLabel"));
    date->setProperty("messageTimestamp", messageTimeText(message));
    bubbleLayout->addWidget(date, 0, Qt::AlignRight);
  }
  if (deliveryStatusLabel)
    bubbleRow->addWidget(deliveryStatusLabel, 0, Qt::AlignVCenter);
  // 尾部时间和投递标识完成实测后再确定气泡宽度；
  // 宽度不能提前凭文件类型估算，否则长文本和附件容易挤占可视区。
  bubble->setProperty("trailingMetadataWidth", trailingWidth);
  applyMessageBubbleWidth(bubble, expandedTextBubble);
  if (outgoing)
    rowLayout->addStretch(1);
  rowLayout->addLayout(bubbleRow);
  return row;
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

void MainWindow::applyMessageBubbleWidth(QWidget *bubble, bool expanded) const {
  if (!bubble)
    return;
  int maximumWidth = messageBubbleMaximumWidth();
  maximumWidth =
      qMax(0, maximumWidth - bubble->property("trailingMetadataWidth").toInt());
  if (!bubble->property("fullWidthBody").toBool())
    maximumWidth = qMin(maximumWidth, 1280);
  if (bubble->property("compactTextBubble").toBool()) {
    if (auto* body = bubble->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"))) {
      const QMargins padding = bubble->layout()->contentsMargins();
      const int horizontalPadding = padding.left() + padding.right();
      const int available = qMax(1, maximumWidth - horizontalPadding);
      const int actual = qMin(maximumWidth, body->naturalWidthForWidth(available) + horizontalPadding);
      bubble->setMinimumWidth(actual);
      bubble->setMaximumWidth(actual);
      return;
    }
  }
  bubble->setMaximumWidth(maximumWidth);
  bubble->setMinimumWidth(expanded ? maximumWidth : 0);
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
  const QString peerId = app_.chatState().selectedPeerId();
  if (peerId.isEmpty())
    return;
  QString text = messageEditor_->toPlainText();
  text.remove(QChar(0xFFFC)); // 去掉内联图片/文件的对象替换占位符
  text = text.trimmed();
  const QList<ComposerAttachment> attachments = collectComposerAttachments();
  if (text.isEmpty() && attachments.isEmpty())
    return;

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
  const bool hasPeer = !app_.chatState().selectedPeerId().isEmpty();
  QString plain = messageEditor_ ? messageEditor_->toPlainText() : QString();
  plain.remove(QChar(0xFFFC));
  const bool hasText = !plain.trimmed().isEmpty();
  const bool hasAttachments = composerHasAttachments();
  messageEditor_->setEnabled(hasPeer);
  if (commandButton_)
    commandButton_->setEnabled(hasPeer);
  refreshSessionBinding();
  sendButton_->setEnabled(hasPeer && (hasText || hasAttachments));
}

void MainWindow::showSlashCommandMenu() {
  const QString peerId = app_.chatState().selectedPeerId();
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
  if (peerId.isEmpty() || peerId != app_.chatState().selectedPeerId())
    return;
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
  if (peerId != app_.chatState().selectedPeerId())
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
  setMinimumSize(UiZoom::s(980), UiZoom::s(640));
  if (auto *header = findChild<QWidget *>(QStringLiteral("chatHeader"))) {
    header->setFixedHeight(UiZoom::s(44));
    header->layout()->setContentsMargins(UiZoom::s(28), UiZoom::s(8),
                                         UiZoom::s(28), UiZoom::s(8));
  }
  if (auto *toolbar = findChild<QWidget *>(QStringLiteral("conversationToolbar"))) {
    toolbar->setFixedHeight(UiZoom::s(44) - 1);
    toolbar->layout()->setContentsMargins(0, 0, UiZoom::s(16), 0);
  }
  for (auto* header : findChildren<QWidget*>(QStringLiteral("agentHeader")))
    header->setFixedHeight(UiZoom::s(54));
  for (const char* name : {"remoteAgentHeader", "agentSessionToolbar"})
    for (auto* header : findChildren<QWidget*>(QString::fromLatin1(name)))
      header->setFixedHeight(UiZoom::s(54) - qMax(1, UiZoom::s(1)));
  for (const char* name : {"remoteAgentHeaderDivider", "agentSessionHeaderDivider"})
    for (auto* divider : findChildren<QWidget*>(QString::fromLatin1(name)))
      divider->setFixedHeight(qMax(1, UiZoom::s(1)));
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
  if (sessionBindingButton_) {
    sessionBindingButton_->setFixedSize(UiZoom::s(30), UiZoom::s(30));
    sessionBindingButton_->setIconSize(QSize(UiZoom::s(21), UiZoom::s(21)));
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
  if (!remoteDesktopButton_)
    return;

  const QString peerId = app_.chatState().selectedPeerId();
  const bool trtcReady = RemoteDesktop::isTrtcAvailable();
  const RemoteDesktop::ViewerState state =
      remoteDesktop_ ? remoteDesktop_->viewerState()
                     : RemoteDesktop::ViewerState::Idle;

  // 同一个按钮承载三态：发起 / 连接中 / 断开。会话进行中时按钮即出口，
  // 观看窗被最小化也能从主界面掐断。
  LineIconKind icon = LineIconKind::Screen;
  QColor color(QStringLiteral("#525252"));
  QString tooltip;
  bool enabled = trtcReady && !peerId.isEmpty();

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
    if (!trtcReady) {
      tooltip = QStringLiteral("当前版本未包含远程桌面组件");
    } else if (peerId.isEmpty()) {
      tooltip = QStringLiteral("请先选择一个会话");
    } else {
      tooltip = QStringLiteral("远程桌面 · 请求查看 %1 的屏幕").arg(peerId);
    }
    break;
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
      " macOS 首次开启还需在“隐私与安全性 > 辅助功能”中允许 MaiChat。");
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
            if (checked && !RemoteInput::hasInputInjectionPermission()) {
              RemoteInput::requestInputInjectionPermission();
              AppMessageDialog::show(
                  this, AppMessageDialog::Kind::Info,
                  QStringLiteral("需要辅助功能权限"),
                  QStringLiteral(
                      "请在“系统设置 > 隐私与安全性 > 辅助功能”中允许 MaiChat。"
                      "授权后返回本应用即可接受远程鼠标和键盘操作。"));
            }
            refreshRemoteDesktopSettings();
          });
  if (auto *rowLayout = qobject_cast<QHBoxLayout *>(controlRow->layout())) {
    rowLayout->addWidget(remoteDesktopControlToggle_);
  }
  layout->addWidget(controlRow);

  remoteDesktopProxyValue_ = new QLabel(panel);
  remoteDesktopProxyValue_->setObjectName(QStringLiteral("settingsRowValue"));
  remoteDesktopProxyValue_->setProperty("settingsRowValue", true);
  auto *proxyRow = createSettingsRow(
      QStringLiteral("网络代理"), remoteDesktopProxyValue_,
      QStringLiteral("重启后生效"));
  proxyRow->setToolTip(QStringLiteral("远程桌面独立 SOCKS5 代理，不影响消息连接。"));
  auto *proxyButton = new QPushButton(QStringLiteral("配置"), proxyRow);
  proxyButton->setObjectName(QStringLiteral("settingsRowButton"));
  proxyButton->setCursor(Qt::PointingHandCursor);
  connect(proxyButton, &QPushButton::clicked, this,
          &MainWindow::editRemoteDesktopProxy);
  if (auto *rowLayout = qobject_cast<QHBoxLayout *>(proxyRow->layout())) {
    rowLayout->addWidget(proxyButton);
  }
  layout->addWidget(proxyRow);

  return panel;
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
    QString status = QStringLiteral("仅可观看");
    if (!RemoteInput::isInputInjectionSupported()) {
      status = QStringLiteral("当前平台暂不支持");
    } else if (settings.allowRemoteControl &&
               !RemoteInput::hasInputInjectionPermission()) {
      status = QStringLiteral("等待辅助功能授权");
    } else if (settings.allowRemoteControl) {
      status = QStringLiteral("已允许");
    }
    remoteDesktopControlValue_->setText(status);
  }
  if (remoteDesktopProxyValue_) {
    remoteDesktopProxyValue_->setText(
        settings.trtcProxyEnabled
            ? QStringLiteral("%1:%2 · %3")
                  .arg(settings.trtcProxyHost)
                  .arg(settings.trtcProxyPort)
                  .arg(settings.trtcProxyUdp ? QStringLiteral("TCP + UDP")
                                             : QStringLiteral("仅 TCP"))
            : QStringLiteral("直连"));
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

void MainWindow::editRemoteDesktopProxy() {
  const RemoteDesktopSettings current = remoteDesktop_->settings();
  RemoteDesktopProxyDialog::Config dialogConfig;
  dialogConfig.enabled = current.trtcProxyEnabled;
  dialogConfig.host = current.trtcProxyHost;
  dialogConfig.port = current.trtcProxyPort;
  dialogConfig.supportUdp = current.trtcProxyUdp;
  RemoteDesktopProxyDialog dialog(dialogConfig, this);
  if (dialog.exec() != QDialog::Accepted)
    return;
  const RemoteDesktopProxyDialog::Config proxy = dialog.config();

  RemoteDesktopSettings settings = current;
  settings.trtcProxyEnabled = proxy.enabled;
  settings.trtcProxyHost =
      proxy.host.isEmpty() ? QStringLiteral("127.0.0.1") : proxy.host;
  settings.trtcProxyPort = proxy.port;
  settings.trtcProxyUdp = proxy.supportUdp;
  if (!remoteDesktopSettingsStore_->save(settings)) {
    AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                           QStringLiteral("保存失败"),
                           QStringLiteral("无法保存 TRTC 网络代理设置。"));
    return;
  }
  remoteDesktop_->updateSettings(settings);
  refreshRemoteDesktopSettings();
  AppMessageDialog::show(
      this, AppMessageDialog::Kind::Info, QStringLiteral("代理设置已保存"),
      QStringLiteral("重启 MaiChat 后，TRTC 将使用新的网络代理。"));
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
  config.sdkAppId = imSdkAppId_;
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
  RemoteDesktop::TrtcNetworkProxyConfig proxyConfig;
  proxyConfig.enabled = remoteSettings.trtcProxyEnabled;
  proxyConfig.host = remoteSettings.trtcProxyHost;
  proxyConfig.port = remoteSettings.trtcProxyPort;
  proxyConfig.supportUdp = remoteSettings.trtcProxyUdp;
  auto trtcEngine = std::unique_ptr<RemoteDesktop::ITrtcEngine>(
      RemoteDesktop::createTrtcEngine(proxyConfig));
  const QString trtcInitializationError = trtcEngine->initializationError();
  remoteDesktop_ = new RemoteDesktopController(
      config, remoteSettings, std::move(trtcEngine),
      [this](const QString &peerId, const QString &text,
             RemoteDesktopController::SignalSendCompletion completion) {
// 远程桌面协议帧由程序生成，不是用户聊天输入；接收方不得通过 IM 自动回复。
        app_.client().sendMachineText(
            peerId, text,
            [completion = std::move(completion)](
                bool, const QString &, const RemoteIMSendReceipt &) mutable {
              if (completion)
                completion();
            });
      },
      this);
  if (!trtcInitializationError.isEmpty()) {
    QTimer::singleShot(0, this, [this, trtcInitializationError] {
      AppMessageDialog::show(this, AppMessageDialog::Kind::Warning,
                             QStringLiteral("TRTC 初始化失败"),
                             trtcInitializationError);
    });
  }

  connect(&app_, &RemoteIMApplication::remoteDesktopSignalReceived, this,
          [this](const QString &fromUserId, const QString &text) {
            remoteDesktop_->handleIncomingText(fromUserId, text);
          });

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
          // 对方已同意：先把观看窗开出来，渲染句柄要在窗口显示后才有效。
          {
            const QString peerUserId = remoteDesktop_->viewerPeerId();
            openRemoteDesktopViewer(peerUserId);
            // 已知对端 userId 时无需等待辅流通知。下一轮事件循环
            // 再绑定，确保 startViewing 已发起且 NSView/HWND 已创建。
            QTimer::singleShot(0, this, [this, peerUserId] {
              if (!remoteDesktop_ || !remoteDesktopView_ ||
                  peerUserId.isEmpty() ||
                  !remoteDesktopView_->isSessionVisible()) {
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
  // TRTC 接收端实际编码帧分辨率，不等于被控屏幕。它与 Accept 里的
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
        // 离开安全桌面时 text 为空，正好撤下提示。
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
  if (!remoteDesktopView_)
    return;
  remoteDesktopView_->beginSession(peerUserId);
  // 自动切到远程页：用户刚点了发起，画面理应立刻可见，不必再手动找。
  showRemotePage();
}

void MainWindow::closeRemoteDesktopViewer() {
  if (!remoteDesktopView_)
    return;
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
  // 只收窗口外壳，不动卡片自身层级：画面渲染在原生子窗口上，
  // 一旦重新 parent 就可能重建 HWND，TRTC 手里的句柄失效直接黑屏。
  if (fullScreen) {
    remoteFullScreenWasMaximized_ = isMaximized();
    showRemotePage();
    if (navRail_)
      navRail_->hide();
    showFullScreen();
  } else {
    if (navRail_)
      navRail_->show();
    if (remoteFullScreenWasMaximized_) {
      showMaximized();
    } else {
      showNormal();
    }
  }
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

void MainWindow::requestRemoteDesktop() {
  if (!remoteDesktop_)
    return;

  // 会话进行中时同一个按钮就是断开入口（连接中点击则取消）。
  if (remoteDesktop_->viewerState() != RemoteDesktop::ViewerState::Idle &&
      remoteDesktop_->viewerState() != RemoteDesktop::ViewerState::Failed) {
    remoteDesktop_->stopSession();
    return;
  }

  const QString peerId = app_.chatState().selectedPeerId();
  if (peerId.isEmpty())
    return;

  // 先通过 IM 发现并明确选择电脑；对方的其他登录端不参与这次邀请。
  QPointer<MainWindow> self(this);
  QPointer<RemoteDesktopDeviceDialog> chooser =
      new RemoteDesktopDeviceDialog(*remoteDesktop_, peerId, this);
  const int result = chooser->exec();
  if (!self || !chooser)
    return;
  const QString deviceId = chooser->selectedDeviceId();
  const QString targetPeer = chooser->selectedPeerId();
  chooser->deleteLater();
  if (result != QDialog::Accepted || deviceId.isEmpty() ||
      app_.chatState().selectedPeerId() != peerId)
    return;
  remoteDesktop_->requestView(
      targetPeer, remoteDesktopPasswords_.value(targetPeer + QLatin1Char('/') + deviceId),
      deviceId);
}

void MainWindow::showConversationContextMenu(const QPoint &pos) {
  if (!conversationList_)
    return;
  QListWidgetItem *item = conversationList_->itemAt(pos);
  if (!item)
    return;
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
  if (!item)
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

void MainWindow::openForwardDialog(const RemoteIMMessage &message) {
  const QList<RemoteIMContact> contacts = acceptedContacts();
  if (contacts.isEmpty()) {
    AppMessageDialog::show(this, AppMessageDialog::Kind::Info,
                           QStringLiteral("还没有联系人"),
                           QStringLiteral("通讯录是空的，暂时无法转发。"));
    return;
  }

  BroadcastDialog dialog(contacts, {}, QString(),
                         BroadcastDialog::Mode::Forward, this);
  if (dialog.exec() != QDialog::Accepted)
    return;
  const QStringList peerIds = dialog.selectedPeerIds();
  if (peerIds.size() != 1)
    return;
  app_.forwardMessage(message, peerIds.first());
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
  if (!item)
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
