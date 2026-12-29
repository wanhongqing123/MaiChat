#include "ui/UiPalette.h"
#include "ui/MessageContextMenu.h"
// 文件作用：桌面端共用界面；FilePreviewDialog 负责对话框呈现、确认交互和结果回传，本文件给出其实现。
// 主要入口：buildUi、applyStyle、contentAwareInitialSize。
// 直接依赖：markdown/MarkdownDocument.h、markdown/MarkdownLayout.h、markdown/MarkdownView.h、ui/UiZoom.h；实现与这些接口协作。
#include <QAbstractItemView>

#include "ui/FilePreviewDialog.h"

#include <QApplication>
#include <QAbstractTextDocumentLayout>
#include <QDesktopServices>
#include <QFontMetrics>
#include <QFrame>
#include <QList>
#include <QPair>
#include <QTextDocument>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSizeGrip>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QUrl>
#include <QtMath>
#include <QVariant>
#include <QFile>
#include <QFileInfo>
#include <QDir>

#include "markdown/MarkdownDocument.h"
#include "markdown/MarkdownLayout.h"
#include "markdown/MarkdownView.h"
#include "ui/UiZoom.h"
#include "ui/DesktopRasterImage.h"
#include "ui/DesktopDocumentImage.h"

namespace {

class PreviewRasterDocument final : public QTextDocument {
public:
    explicit PreviewRasterDocument(QObject* parent = nullptr) : QTextDocument(parent) {}

protected:
    QVariant loadResource(int type, const QUrl& name) override {
        QImage image;
        if (type == ImageResource) {
            // Compiled UI artwork, including SVG, retains Qt's presentation
            // path. User files/data never enter this trusted resource branch.
            if (name.scheme() == QStringLiteral("qrc") && name.path().startsWith(QStringLiteral("/maichat/"))) {
                const QVariant artwork = QTextDocument::loadResource(type, name);
                if (artwork.isValid()) return artwork;
            } else if (name.scheme() == QStringLiteral("data")) {
                image = desktopDocumentDataImage(name);
            } else {
                QString path;
                if (name.isLocalFile() && name.host().isEmpty())
                    path = name.toLocalFile();
                else if (name.isRelative() && name.host().isEmpty())
                    path = name.path(QUrl::FullyDecoded);
                // Local Windows drive paths may be present in existing HTML;
                // other URL schemes and UNC/network authorities are rejected.
                else if (name.scheme().size() == 1 && name.scheme().front().isLetter() &&
                         QDir::isAbsolutePath(name.toString(QUrl::FullyDecoded)))
                    path = name.toString(QUrl::FullyDecoded);
                if (!path.isEmpty() && !path.contains(QChar::Null) &&
                    !QDir::fromNativeSeparators(path).startsWith(QStringLiteral("//"))) {
                    if (QFileInfo(path).suffix().compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0) {
                        QFile file(path);
                        if (file.open(QIODevice::ReadOnly) && file.size() > 0 &&
                            file.size() <= kDesktopDocumentImageMaxEncodedBytes) {
                            const QByteArray bytes = file.read(kDesktopDocumentImageMaxEncodedBytes + 1);
                            if (bytes.size() <= kDesktopDocumentImageMaxEncodedBytes)
                                image = desktopDocumentVectorImage(bytes);
                        }
                    } else {
                        image = desktopReadRasterFile(path).image;
                    }
                }
            }
        }
        const QVariant result = QVariant::fromValue(image);
        addResource(type, name, result);
        return result;
    }
};

class PreviewSizeGrip final : public QSizeGrip {
public:
    using QSizeGrip::QSizeGrip;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f5f5f5"))));
        painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), UiZoom::s(5), UiZoom::s(5));
        painter.setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))), qMax(1, UiZoom::s(2))));
        const int corner = UiZoom::s(5);
        for (int offset = UiZoom::s(5); offset <= UiZoom::s(15); offset += UiZoom::s(5)) {
            painter.drawLine(width() - corner - offset, height() - corner, width() - corner,
                             height() - corner - offset);
        }
    }
};

}  // namespace

FilePreviewDialog::FilePreviewDialog(const QString& displayName, const QString& content,
                                     QWidget* parent, ContentFormat format)
    : QDialog(parent) {
    buildUi(displayName, content, format);
    applyStyle();
    resize(contentAwareInitialSize());
}

// 根据文件格式和显示名建立预览内容、标题与关闭操作。
// 文本或 Markdown 的真实布局决定后续初始窗口尺寸，不使用固定占位高度。
void FilePreviewDialog::buildUi(const QString& displayName, const QString& content,
                                ContentFormat format) {
    fullTitle_ = displayName.trimmed().isEmpty() ? QStringLiteral("文件预览") : displayName.trimmed();

    setObjectName(QStringLiteral("filePreviewDialog"));
    setWindowTitle(fullTitle_);
    setModal(true);
    // 去掉系统标题栏，文件名改由面板内的标签承担（与 AppMessageDialog 一致）。
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(18, 18, 18, 18);
    rootLayout->setSpacing(0);

    auto* panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("filePreviewPanel"));
    panel->setProperty("maichatPopupSurface", true);
    panel->setProperty("maichatPopupRole", QStringLiteral("message"));
    rootLayout->addWidget(panel);
    panel_ = panel;
    // 缩放判定带跨在面板边线两侧：外圈是对话框自己的透明区，内侧几像素落在
    // 面板上。不开鼠标跟踪的话，没按下按钮时收不到 MouseMove，光标就不会变，
    // 用户根本看不出这里可以拖。
    setMouseTracking(true);
    panel_->setMouseTracking(true);
    panel_->installEventFilter(this);

    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(UiZoom::s(24), UiZoom::s(20), UiZoom::s(24), UiZoom::s(18));
    layout->setSpacing(UiZoom::s(12));

    // 自制标题栏：显示文件名 + 承担窗口拖动 + 右侧关闭。
    header_ = new QWidget(panel);
    header_->setObjectName(QStringLiteral("filePreviewHeader"));
    header_->installEventFilter(this);
    auto* headerRow = new QHBoxLayout(header_);
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(UiZoom::s(10));

    title_ = new QLabel(fullTitle_, header_);
    title_->setObjectName(QStringLiteral("filePreviewTitle"));
    // 让标题不决定窗口宽度：过长的文件名在 resizeEvent 里省略，而不是把窗口撑开。
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    // 鼠标事件要落到 header_ 上才能拖动，标签本身不吃事件。
    title_->setAttribute(Qt::WA_TransparentForMouseEvents);
    // 省略必须跟着标签自己的宽度走：对话框 resize 时布局还没把拉伸空间分给标签，
    // 那一刻算出来的可用宽度极小，会把文件名截成一两个字符再也不恢复。
    title_->installEventFilter(this);
    headerRow->addWidget(title_, 1);

    // 标题栏不再放 ✕：底部已有「关闭」，两个出口并排反而让人犹豫该点哪个
    // （远程观看窗那次也是同样的取舍）。关闭入口只留底部按钮 + Esc。
    layout->addWidget(header_);

    if (format == ContentFormat::Markdown) {
        markdownSource_ = content;
        markdownView_ = new MarkdownView(panel);
        markdownView_->setContextMenuPresentation(MessageContextMenu::presentMarkdownMenu);
        markdownView_->setObjectName(QStringLiteral("filePreviewMarkdownView"));
        markdownView_->setTheme(MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first()));
        markdownView_->setMaxContentWidth(UiZoom::s(920));
        markdownView_->addItem(QStringLiteral("document"), MarkdownView::Style::Document,
                               content);
        connect(markdownView_, &MarkdownView::linkActivated, this,
                [](const QString& href) { QDesktopServices::openUrl(QUrl(href)); });
        layout->addWidget(markdownView_, 1);
    } else {
        content_ = new QTextBrowser(panel);
        content_->setDocument(new PreviewRasterDocument(content_));
        content_->setObjectName(QStringLiteral("filePreviewContent"));
        content_->setOpenExternalLinks(true);
        content_->setReadOnly(true);
        content_->setFrameShape(QFrame::NoFrame);
        // HTML 仍使用 Qt 富文本，默认字体跟随应用以保持平台一致。
        content_->document()->setDefaultFont(QApplication::font());
        // All HTML attachments share the ordinary read-only preview.
        content_->setHtml(content);
        layout->addWidget(content_, 1);
    }

    auto* footerRow = new QHBoxLayout();
    footerRow->setContentsMargins(0, 0, 0, 0);
    footerRow->setSpacing(UiZoom::s(10));
    footerRow->addStretch(1);

    auto* close = new QPushButton(QStringLiteral("关闭"), panel);
    close->setObjectName(QStringLiteral("filePreviewClose"));
    close->setCursor(Qt::PointingHandCursor);
    close->setDefault(true);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    footerRow->addWidget(close);

    // 无边框窗口没有系统缩放边框，靠右下角的 grip 补回来。
    auto* grip = new PreviewSizeGrip(panel);
    grip->setObjectName(QStringLiteral("filePreviewGrip"));
    grip->setFixedSize(UiZoom::s(28), UiZoom::s(28));
    grip->setCursor(Qt::SizeFDiagCursor);
    grip->setToolTip(QStringLiteral("拖动调整窗口大小"));
    grip->setAccessibleName(QStringLiteral("调整预览窗口大小"));
    grip->installEventFilter(this);
    footerRow->addWidget(grip, 0, Qt::AlignBottom);

    layout->addLayout(footerRow);

    setMinimumSize(UiZoom::s(480), UiZoom::s(360));
}

// 作用：应用页面现有的颜色、字号、间距和控件外观。
void FilePreviewDialog::applyStyle() {
    UiZoom::setStyle(this, QStringLiteral(R"(
        #filePreviewPanel {
            background: #ffffff;
            border-radius: 16px;
        }
        #filePreviewHeader {
            background: #ffffff;
            border-bottom: 1px solid #ededed;
        }
        #filePreviewTitle {
            color: #171717;
            font-size: @body;
            font-weight: 700;
        }
        /* HTML 正文字号由文档自身负责。 */
        #filePreviewContent {
            background: #ffffff;
            border: 1px solid #ededed;
            border-radius: 12px;
            color: #171717;
            padding: 16px;
        }
        #filePreviewMarkdownView {
            background: #ffffff;
            border: 1px solid #ededed;
            border-radius: 12px;
        }
        #filePreviewClose {
            background: qlineargradient(x1:0, y1:0, x2:1, y2:1,
                                        stop:0 #404040, stop:1 #171717);
            border: 0;
            border-radius: 10px;
            color: #ffffff;
            font-size: @detail;
            font-weight: 700;
            padding: 10px 22px;
        }
        #filePreviewClose:hover {
            background: #171717;
        }
    )"));
}

// 作用：按预览内容的实际尺寸计算初始窗口大小。
QSize FilePreviewDialog::contentAwareInitialSize() {
    // 按正文与可用工作区计算初始尺寸，超出部分由预览控件滚动。
    ensurePolished();
    if (layout()) layout()->activate();

    QScreen* screen = QApplication::primaryScreen();
    if (parentWidget()) {
        const QPoint parentCenter = parentWidget()->mapToGlobal(parentWidget()->rect().center());
        if (QScreen* parentScreen = QApplication::screenAt(parentCenter)) screen = parentScreen;
    }
    const QSize available = screen ? screen->availableGeometry().size() : QSize(1440, 900);
    const int maximumWidth = qMax(
        1,
        qMin(UiZoom::s(1280), qFloor(available.width() * 0.90)));
    const int maximumHeight = qMax(1, qFloor(available.height() * 0.90));
    const int minimumWidth = qMin(UiZoom::s(480), maximumWidth);
    const int minimumHeight = qMin(UiZoom::s(360), maximumHeight);
    setMinimumSize(minimumWidth, minimumHeight);

    int preferredWidth = UiZoom::s(620);
    if (content_) {
        const QFontMetrics metrics(content_->document()->defaultFont());
        int longestLineWidth = 0;
        const QStringList lines = content_->toPlainText().split(QLatin1Char('\n'));
        for (const QString& line : lines) {
            longestLineWidth = qMax(longestLineWidth, metrics.horizontalAdvance(line));
        }
        const int naturalWidth = longestLineWidth + UiZoom::s(150);
        const int parentCeiling = parentWidget()
            ? qMax(minimumWidth, parentWidget()->width() * 2 / 3)
            : UiZoom::s(900);
        preferredWidth = qMin(naturalWidth, parentCeiling);
    } else {
        preferredWidth = qMin(UiZoom::s(1020), maximumWidth);
    }
    const int targetWidth = qBound(minimumWidth, preferredWidth, maximumWidth);

    // 用已经 polish 的真实控件测 chrome，而不是把标题、按钮、QSS padding 写死。
    // probe 文档避免为了量高度去改变真实预览控件的 page size。
    QWidget* view = content_ ? static_cast<QWidget*>(content_)
                             : static_cast<QWidget*>(markdownView_);
    const int chromeWidth = qMax(UiZoom::s(96), width() - view->width());
    const int chromeHeight = qMax(UiZoom::s(150), height() - view->height());
    const int documentWidth = qMax(1, targetWidth - chromeWidth);
    int documentHeight = 0;
    if (content_) {
        PreviewRasterDocument probe;
        probe.setDefaultFont(content_->document()->defaultFont());
        probe.setHtml(content_->toHtml());
        probe.setTextWidth(documentWidth);
        documentHeight = qCeil(probe.documentLayout()->documentSize().height());
    } else {
        const MarkdownDocument document = MarkdownDocument::parse(markdownSource_);
        MarkdownLayout probe;
        const MarkdownTheme& theme = markdownView_->theme();
        probe.layout(document, theme,
                     qMax(1, documentWidth - 2 * theme.viewMargin));
        documentHeight = qCeil(probe.height() + 2 * theme.viewMargin);
    }
    const int preferredHeight = documentHeight + chromeHeight;
    const int targetHeight = qBound(minimumHeight, preferredHeight, maximumHeight);
    return QSize(targetWidth, targetHeight);
}

void FilePreviewDialog::updateElidedTitle() {
    if (!title_) return;
    const int available = title_->width();
    if (available <= 0) return;
    // 中间省略：文件名的扩展名往往比中段更重要，末尾省略会把 .md 吃掉。
    title_->setText(title_->fontMetrics().elidedText(fullTitle_, Qt::ElideMiddle, available));
}

namespace {

// 判定带在面板边线内侧留出的宽度。太窄了用户得像穿针一样瞄，太宽了会把
// 靠边的正常点击也吃掉。
//
// 这个内侧带必须自己就够用，不能指望面板外那圈透明区：窗口开了
// WA_TranslucentBackground，在 Windows 上是分层窗口，**完全透明的像素会被系统
// 判为点击穿透**，那圈里的按下根本到不了我们手上。外圈的处理留着（有的平台
// 收得到，收到就是白赚），但可用性只能押在这条内侧带上。
constexpr int kResizeInnerBand = 16;

Qt::CursorShape cursorForEdges(Qt::Edges edges) {
    const bool left = edges & Qt::LeftEdge;
    const bool right = edges & Qt::RightEdge;
    const bool top = edges & Qt::TopEdge;
    const bool bottom = edges & Qt::BottomEdge;
    if ((left && top) || (right && bottom)) return Qt::SizeFDiagCursor;
    if ((right && top) || (left && bottom)) return Qt::SizeBDiagCursor;
    if (left || right) return Qt::SizeHorCursor;
    if (top || bottom) return Qt::SizeVerCursor;
    return Qt::ArrowCursor;
}

}  // namespace

Qt::Edges FilePreviewDialog::resizeEdgesAt(const QPoint& pos) const {
    if (!rect().contains(pos)) return {};
    // 用面板的边线而不是对话框的：对话框外圈是透明阴影区，用户瞄的是
    // 看得见的那条白色边。
    const QRect panel = panel_ ? panel_->geometry() : rect();
    const int band = UiZoom::s(kResizeInnerBand);
    Qt::Edges edges;
    if (pos.x() <= panel.left() + band) edges |= Qt::LeftEdge;
    if (pos.x() >= panel.right() - band) edges |= Qt::RightEdge;
    if (pos.y() <= panel.top() + band) edges |= Qt::TopEdge;
    if (pos.y() >= panel.bottom() - band) edges |= Qt::BottomEdge;
    return edges;
}

bool FilePreviewDialog::beginResize(const QPoint& globalPos, const QPoint& localPos) {
    const Qt::Edges edges = resizeEdgesAt(localPos);
    if (!edges) return false;
    resizeEdges_ = edges;
    resizeStartGeometry_ = geometry();
    resizeStartGlobal_ = globalPos;
    return true;
}

void FilePreviewDialog::updateResize(const QPoint& globalPos) {
    const QPoint delta = globalPos - resizeStartGlobal_;
    QRect target = resizeStartGeometry_;
    const QSize floor = minimumSize();
    // QRect 的 right()/bottom() 是闭区间，所以夹取时要 -1/+1。
    // 右/下两边其实 Qt 的 setGeometry 自己就会按 minimumSize 夹住尺寸；
    // 必须我们自己夹的是左/上：只夹尺寸的话，窗口会一边保持最小尺寸、
    // 一边让 topLeft 跟着鼠标继续滑走，整个窗口就飘出去了。
    if (resizeEdges_ & Qt::LeftEdge) {
        target.setLeft(qMin(target.left() + delta.x(), target.right() - floor.width() + 1));
    }
    if (resizeEdges_ & Qt::RightEdge) {
        target.setRight(qMax(target.right() + delta.x(), target.left() + floor.width() - 1));
    }
    if (resizeEdges_ & Qt::TopEdge) {
        target.setTop(qMin(target.top() + delta.y(), target.bottom() - floor.height() + 1));
    }
    if (resizeEdges_ & Qt::BottomEdge) {
        target.setBottom(qMax(target.bottom() + delta.y(), target.top() + floor.height() - 1));
    }
    setGeometry(target);
}

void FilePreviewDialog::applyResizeCursor(const QPoint& localPos) {
    const Qt::CursorShape shape = cursorForEdges(resizeEdgesAt(localPos));
    if (shape == Qt::ArrowCursor) {
        unsetCursor();
        return;
    }
    setCursor(shape);
}

// 面板盖住了对话框的绝大部分，靠内那几像素的判定带落在它身上，
// 所以这些事件得转回来按对话框坐标处理。
bool FilePreviewDialog::handlePanelMouseEvent(QEvent* event) {
    if (!panel_) return false;
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseMove
        && type != QEvent::MouseButtonRelease) {
        return false;
    }
    auto* mouse = static_cast<QMouseEvent*>(event);
    const QPoint local = panel_->mapTo(this, mouse->pos());
    if (type == QEvent::MouseButtonPress) {
        return mouse->button() == Qt::LeftButton && beginResize(mouse->globalPos(), local);
    }
    if (type == QEvent::MouseMove) {
        if (resizeEdges_ && (mouse->buttons() & Qt::LeftButton)) {
            updateResize(mouse->globalPos());
            return true;
        }
        applyResizeCursor(local);
        return false;
    }
    if (resizeEdges_) {
        resizeEdges_ = {};
        unsetCursor();
        return true;
    }
    return false;
}

void FilePreviewDialog::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && beginResize(event->globalPos(), event->pos())) {
        event->accept();
        return;
    }
    QDialog::mousePressEvent(event);
}

void FilePreviewDialog::mouseMoveEvent(QMouseEvent* event) {
    if (resizeEdges_ && (event->buttons() & Qt::LeftButton)) {
        updateResize(event->globalPos());
        event->accept();
        return;
    }
    applyResizeCursor(event->pos());
    QDialog::mouseMoveEvent(event);
}

void FilePreviewDialog::mouseReleaseEvent(QMouseEvent* event) {
    if (resizeEdges_) {
        resizeEdges_ = {};
        unsetCursor();
        event->accept();
        return;
    }
    QDialog::mouseReleaseEvent(event);
}

void FilePreviewDialog::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);
    updateElidedTitle();
}

bool FilePreviewDialog::eventFilter(QObject* watched, QEvent* event) {
    if (watched->objectName() == QLatin1String("filePreviewGrip")) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                resizeEdges_ = Qt::RightEdge | Qt::BottomEdge;
                resizeStartGeometry_ = geometry();
                resizeStartGlobal_ = mouse->globalPos();
                return true;
            }
        } else if (event->type() == QEvent::MouseMove) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (resizeEdges_ && (mouse->buttons() & Qt::LeftButton)) {
                updateResize(mouse->globalPos());
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease && resizeEdges_) {
            resizeEdges_ = {};
            return true;
        }
    }
    if (watched == title_ && event->type() == QEvent::Resize) {
        updateElidedTitle();
        return false;
    }
    if (watched == panel_ && handlePanelMouseEvent(event)) return true;
    if (watched == header_) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                dragging_ = true;
                dragOffset_ = mouse->globalPos() - frameGeometry().topLeft();
                return true;
            }
        } else if (event->type() == QEvent::MouseMove) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (dragging_ && (mouse->buttons() & Qt::LeftButton)) {
                move(mouse->globalPos() - dragOffset_);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            dragging_ = false;
        }
    }
    return QDialog::eventFilter(watched, event);
}
