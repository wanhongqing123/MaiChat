#include "ui/ConversationMessageView.h"

#include <QAction>
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QTimer>
#include <QUrl>

#include "agent/RemoteIMToolCardWidget.h"
#include "markdown/MarkdownLabel.h"
#include "ui/AppMessageDialog.h"
#include "ui/ConversationMessageActions.h"
#include "ui/DesktopRasterImage.h"
#include "ui/MessageContextMenu.h"
#include "ui/MessageImageLoader.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include "widgets/ActionPopup.h"

using namespace ConversationMessageFile;
namespace {
QString deliveryStatusIndicator(RemoteIMMessageStatus status) {
    switch (status) {
        case RemoteIMMessageStatus::Pending:
        case RemoteIMMessageStatus::Sent:
        case RemoteIMMessageStatus::Received: return QString();
        case RemoteIMMessageStatus::Failed: return QStringLiteral("!");
    }
    return QString();
}

class ClickableImageLabel final : public QLabel {
public:
    explicit ClickableImageLabel(QString imagePath, std::function<void(const QString&, QWidget*)> onClick,
                                 QWidget* parent = nullptr)
        : QLabel(parent), imagePath_(std::move(imagePath)), onClick_(std::move(onClick)) {
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onClick_) {
            onClick_(imagePath_, this);
            event->accept();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }

private:
    QString imagePath_;
    std::function<void(const QString&, QWidget*)> onClick_;
};

class ElidedLabel : public QLabel {
public:
    using QLabel::QLabel;

    void setFullText(const QString& text) {
        fullText_ = text;
        applyElide();
    }

    QSize minimumSizeHint() const override {
        // 不让完整文本决定最小宽度，否则气泡会被一条长引用撑爆。
        return QSize(0, QLabel::minimumSizeHint().height());
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        applyElide();
    }

private:
    QString fullText_;

    void applyElide() {
        if (fullText_.isEmpty()) return;
        const int available = qMax(0, width());
        QLabel::setText(available <= 0 ? fullText_ : fontMetrics().elidedText(fullText_, Qt::ElideRight, available));
    }
};

class ClickableWidget final : public QWidget {
public:
    ClickableWidget(QWidget* parent, std::function<void()> onClick) : QWidget(parent), onClick_(std::move(onClick)) {}

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        // 只认「按下和松开都在块内」的左键，和按钮的判定一致：
        // 从块里按下拖出去再松手不该触发跳转。
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()) && onClick_) {
            onClick_();
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    std::function<void()> onClick_;
};

class ConversationMarkdownText final : public MarkdownLabel {
public:
    explicit ConversationMarkdownText(QWidget* parent = nullptr) : MarkdownLabel(parent) {
        setObjectName(QStringLiteral("messageMarkdownView"));
        setTheme(MarkdownTheme::standard(UiZoom::markdownScale(), UiZoom::fontFamilies().first()));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        // 链接点开走系统浏览器，和原来 setOpenExternalLinks(true) 一样。
        connect(this, &MarkdownLabel::linkActivated, this, [this](const QString& href) {
            if (isInteractionCurrent()) QDesktopServices::openUrl(QUrl(href));
        });

        copyOriginalDataAction_ = new QAction(QStringLiteral("复制原始数据"), this);
        copyOriginalDataAction_->setObjectName(QStringLiteral("copyOriginalDataAction"));
        connect(copyOriginalDataAction_, &QAction::triggered, this, [this]() {
            if (isInteractionCurrent()) QApplication::clipboard()->setText(markdown());
        });
    }

    void setMessageMarkdown(const QString& markdown, const QString& timestamp = {}) {
        setProperty("messageTimestamp", timestamp);
        // 时间戳接在正文最后一行的末尾，不另起一行——另起一行的话，
        // 一条「好」这样的单行消息会凭空多出一整行高。
        setTrailingNote(timestamp.isEmpty() ? QString() : QStringLiteral("  \u00b7 ") + timestamp,
                        UiPalette::resolveColor(QColor(QStringLiteral("#171717"))),
                        UiZoom::textPixels(UiZoom::TextRole::Metadata));
        setMarkdown(markdown);
        updateContentHeight();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        MarkdownLabel::resizeEvent(event);
        updateContentHeight();
    }

    // 替换原生英文右键菜单（Copy/Copy Link Location/Select All），
    // 与附件共用 ActionPopup 的顺序、图标和生命周期。
    void contextMenuEvent(QContextMenuEvent* event) override {
        if (!isInteractionCurrent()) {
            event->ignore();
            return;
        }
        ActionPopup popup(this);
        const QString anchor = linkAt(event->pos());
        ConversationMessageActions::Callbacks actions;
        actions.isCurrent = [this] { return isInteractionCurrent(); };
        actions.reply = replyHandler_;
        actions.forward = forwardHandler_;
        actions.copy = [this] {
            if (hasSelection())
                copySelection();
            else
                QApplication::clipboard()->setText(plainText());
        };
        actions.copySource = [this] { QApplication::clipboard()->setText(markdown()); };
        if (!anchor.isEmpty()) actions.copyLink = [anchor] { QApplication::clipboard()->setText(anchor); };
        actions.selectAll = [this] { selectAll(); };
        ConversationMessageActions::populate(popup, this, actions);
        popup.exec(event->globalPos());
    }

public:
    // 「回复」由宿主注入：正文控件本身不知道自己属于哪个消息源，
    // 把消息塞进来会让它依赖整个消息模型，不如只收一个回调。
    void setReplyHandler(std::function<void()> handler) {
        replyHandler_ = std::move(handler);
    }
    void setForwardHandler(std::function<void()> handler) {
        forwardHandler_ = std::move(handler);
    }

private:
    QAction* copyOriginalDataAction_ = nullptr;
    std::function<void()> replyHandler_;
    std::function<void()> forwardHandler_;

    void updateContentHeight() {
        // 按**自己的宽度**量。原来这里有个 120 的下限（从 QTextBrowser
        // 那版抄来的）， 后果是部件还没拿到真实宽度时先按 120
        // 量一次，拿到之后再排一次—— 每条消息白排一次版。MarkdownLabel
        // 自己有下限，这里不用再兜。
        const int wanted = qMax(UiZoom::s(20), heightForWidth(width()));
        if (height() == wanted && minimumHeight() == wanted) return;
        setFixedHeight(wanted);
        updateGeometry();
    }
};

}  // namespace

bool ConversationMessageFile::isHtmlFile(const RemoteIMFileAttachment& attachment) {
    const QString mimeType = attachment.mimeType.toLower();
    const QString fileName = attachment.fileName.toLower();
    return mimeType.contains(QStringLiteral("html")) || fileName.endsWith(QStringLiteral(".html")) ||
           fileName.endsWith(QStringLiteral(".htm"));
}

bool ConversationMessageFile::isGitDiffFile(const RemoteIMFileAttachment& attachment) {
    const QString fileName = attachment.fileName.toLower();
    const QRegularExpression pattern(QStringLiteral("-([0-9a-f]{64})\\.html$"));
    return isHtmlFile(attachment) && fileName.startsWith(QStringLiteral("remote-im-diff-")) &&
           pattern.match(fileName).hasMatch();
}

bool ConversationMessageFile::isMarkdownFile(const RemoteIMFileAttachment& attachment) {
    const QString mimeType = attachment.mimeType.toLower();
    const QString fileName = attachment.fileName.toLower();
    return mimeType.contains(QStringLiteral("markdown")) || fileName.endsWith(QStringLiteral(".md")) ||
           fileName.endsWith(QStringLiteral(".markdown"));
}

bool ConversationMessageFile::isPdfFile(const RemoteIMFileAttachment& attachment) {
    return attachment.mimeType.compare(QStringLiteral("application/pdf"), Qt::CaseInsensitive) == 0 ||
           attachment.fileName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive);
}

bool ConversationMessageFile::isVideoFile(const RemoteIMFileAttachment& attachment) {
    const QString mimeType = attachment.mimeType.toLower();
    const QString fileName = attachment.fileName.toLower();
    return mimeType.startsWith(QStringLiteral("video/")) || fileName.endsWith(QStringLiteral(".mp4")) ||
           fileName.endsWith(QStringLiteral(".mov"));
}

bool ConversationMessageFile::isPreviewableDocument(const RemoteIMFileAttachment& attachment) {
    return isHtmlFile(attachment) || isMarkdownFile(attachment) || isPdfFile(attachment);
}

QString ConversationMessageFile::fileSizeText(qint64 bytes) {
    if (bytes <= 0) return QString();
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
    if (bytes < qint64(1024) * 1024 * 1024) {
        return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
    }
    return QStringLiteral("%1 GB").arg(QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2));
}

QWidget* ConversationMessageView::createQuoteBlock(const RemoteIMMessage& message, QWidget* parent) {
    if (!message.hasQuote || message.quote.digest.isEmpty()) return nullptr;

    const QString quoteMsgId = message.quote.msgId;
    // 只有拿得到原始 SDK 消息 ID 时才做成可点的。没有 ID 的引用块照常显示，
    // 但既不给手型光标也不装点击处理——点了没反应比不可点更让人困惑。
    QWidget* block = quoteMsgId.isEmpty() ? new QWidget(parent) : new ClickableWidget(parent, [this, quoteMsgId] {
        // Dispatch after the source widget event; the row lifetime fences
        // the callback if a page switch destroys this message meanwhile.
        QTimer::singleShot(0, this, [this, quoteMsgId] {
            if (isCurrent() && actions_.openQuote) actions_.openQuote(quoteMsgId);
        });
    });
    block->setObjectName(QStringLiteral("messageQuoteBlock"));
    auto* layout = new QHBoxLayout(block);
    layout->setContentsMargins(UiZoom::s(9), UiZoom::s(6), UiZoom::s(9), UiZoom::s(6));
    layout->setSpacing(UiZoom::s(8));

    auto* bar = new QLabel(block);
    bar->setObjectName(QStringLiteral("messageQuoteBar"));
    bar->setFixedWidth(UiZoom::s(3));
    layout->addWidget(bar);

    const QString sender = message.quote.senderId.trimmed();
    auto* text = new ElidedLabel(block);
    text->setObjectName(QStringLiteral("messageQuoteText"));
    text->setFullText(sender.isEmpty() ? message.quote.digest : sender + QStringLiteral("：") + message.quote.digest);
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

ConversationMessageView::ConversationMessageView(Presentation presentation, Actions actions, QWidget* parent)
    : QWidget(parent), presentation_(std::move(presentation)), actions_(std::move(actions)) {
    const RemoteIMMessage& message = presentation_.message;
    if (presentation_.logicalMessageId.isEmpty()) presentation_.logicalMessageId = message.id;
    setProperty("logicalMessageId", presentation_.logicalMessageId);
    setProperty("messageFragmentId", message.id);
    const bool outgoing = message.direction == RemoteIMMessageDirection::Outgoing;
    const bool expandedTextBubble =
        message.hasToolCard || message.hasApprovalRequest ||
        (!message.hasImage && !message.hasFile && !message.hasVideo && !message.hasVoice &&
         (!outgoing || message.text.size() >= 50 || message.text.contains(QLatin1Char('\n'))));
    const bool fullWidthBody = !outgoing || message.hasToolCard;
    auto* row = this;
    row->setObjectName(outgoing ? QStringLiteral("messageRowOutgoing") : QStringLiteral("messageRowIncoming"));
    row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* rowLayout = new QBoxLayout(fullWidthBody ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(UiZoom::s(fullWidthBody ? 4 : 10));

    auto* bubble = new QWidget(row);
    bubble_ = bubble;
    bubble->setObjectName(outgoing && !message.hasToolCard ? QStringLiteral("messageBubbleOutgoing")
                                                           : QStringLiteral("messageBubbleIncoming"));
    bubble->setProperty("fullWidthBody", fullWidthBody);
    bubble->setProperty("expandedTextBubble", expandedTextBubble);
    // 普通发送正文按真实排版收窄；字数和换行并不代表它一定需要占满整行。
    // 带引用或交互卡片的气泡继续由其完整子布局决定尺寸。
    bubble->setProperty("compactTextBubble", outgoing && !message.hasToolCard && !message.hasQuote &&
                                                 !message.hasApprovalRequest && !message.hasImage && !message.hasFile &&
                                                 !message.hasVideo && !message.hasVoice);
    applyBubbleWidth(bubble, presentation_.availableWidth, expandedTextBubble);
    bubble->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    // 取消消息外框；发送仍用浅蓝底区分，接收正文融入聊天背景。
    UiZoom::setStyle(bubble, outgoing && !message.hasToolCard
                                 ? QStringLiteral("#messageBubbleOutgoing{background:#f0f0f0;border:0;"
                                                  "border-radius:12px;}")
                                 : QStringLiteral("#messageBubbleIncoming{background:transparent;border:0;}"));

    auto* bubbleLayout = new QVBoxLayout(bubble);
    const int verticalPadding = UiZoom::s(8);
    // The Markdown line box includes leading below the visible text. Share
    // that space between both sides of an ordinary outgoing text bubble.
    const int opticalInset = bubble->property("compactTextBubble").toBool()
                                 ? qMin(verticalPadding, qRound(UiZoom::textPixels(UiZoom::TextRole::Body) *
                                                                TypographyTokens::kLineGapRatio / 2))
                                 : 0;
    bubbleLayout->setContentsMargins(fullWidthBody ? 0 : UiZoom::s(14), verticalPadding + opticalInset, UiZoom::s(14),
                                     verticalPadding - opticalInset);
    bubbleLayout->setSpacing(7);

    // 引用块在正文之上，和聊天软件的惯例一致：先看到「在回复什么」，再看到回复内容。
    if (QWidget* quoteBlock = createQuoteBlock(message, bubble)) {
        bubbleLayout->addWidget(quoteBlock);
    }

    const bool inlineDate = !message.hasImage && !message.hasFile && !message.hasVideo && !message.hasVoice &&
                            !message.hasApprovalRequest && !message.hasToolCard;

    // 工具卡及媒体/文本分支只负责气泡主体；时间、投递状态和审批控件在主体之后统一组装。
    // 附件路径可能暂时没有实体文件，视图要保留可恢复的占位与打开反馈。
    auto* contentRow = new QHBoxLayout();
    contentRow->setContentsMargins(0, 0, 0, 0);
    contentRow->setSpacing(10);
    QLabel* deliveryStatusLabel = nullptr;

    if (message.hasToolCard) {
        auto* card = new RemoteIMToolCardWidget(message.id, bubble);
        card->setCard(presentation_.toolCard);
        card->setExpanded(presentation_.toolExpanded);
        card->expansionChanged = [this](bool expanded) {
            presentation_.toolExpanded = expanded;
            if (isCurrent() && actions_.toolExpansionChanged) actions_.toolExpansionChanged(expanded);
        };
        contentRow->addWidget(card, 1);
    } else if (message.hasImage) {
        {
            auto* imageLabel = new ClickableImageLabel(
                message.image.localPath,
                [this](const QString& path, QWidget* source) { openImagePreview(path, source); }, bubble);
            imageLabel->setObjectName(QStringLiteral("messageImageLabel"));
            // 高分屏（DPR>1）按物理分辨率解码并声明
            // DPR，否则缩略图被绘制层二次放大而发虚； 控件尺寸用逻辑值（物理尺寸 /
            // DPR）。
            const qreal thumbDpr = imageLabel->devicePixelRatioF();
            const QSize targetPixels = (QSizeF(UiZoom::s(280), UiZoom::s(200)) * thumbDpr).toSize();
            // 接收缩略图的可见像素贴齐正文左沿；占位尺寸与发送消息原排布保持稳定。
            imageLabel->setAlignment((outgoing ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter);
            // 先按目标尺寸占位，避免解码回来时气泡高度突变把列表顶得乱跳。
            imageLabel->setMinimumSize((QSizeF(targetPixels) / thumbDpr).toSize());
            // 共享图片加载器后台解码，GUI线程仅将结果贴回同一个QLabel。
            MessageImageLoader::instance().loadInto(message.image.localPath, targetPixels, imageLabel,
                                                    [imageLabel, thumbDpr] {
                                                        imageLabel->setText(QStringLiteral("图片暂不可预览"));
                                                        imageLabel->setMinimumSize(QSize(0, 0));
                                                        Q_UNUSED(thumbDpr);
                                                    });
            imageLabel->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(imageLabel, &QWidget::customContextMenuRequested, this, [this, imageLabel](const QPoint& position) {
                showMediaMenu(imageLabel, position, MediaKind::Image);
            });
            contentRow->addWidget(imageLabel);
        }
    } else if (message.hasVoice) {
        // 语音气泡：时长 + 点击用系统播放器打开。腾讯 IM 的语音多是 AMR/SILK，
        // Qt Multimedia 在 Windows 上不一定解得了，交给系统关联程序更可靠。
        auto* voiceButton = new QPushButton(bubble);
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
        connect(voiceButton, &QPushButton::clicked, this, [this, path = message.voice.localPath]() {
            if (!isCurrent()) return;
            if (path.trimmed().isEmpty() || !QFile::exists(path)) {
                AppMessageDialog::show(window(), AppMessageDialog::Kind::Warning, QStringLiteral("无法播放"),
                                       QStringLiteral("语音尚未下载完成或本地缓存已被清理。"));
                return;
            }
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        voiceButton->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(voiceButton, &QWidget::customContextMenuRequested, this, [this, voiceButton](const QPoint& position) {
            showMediaMenu(voiceButton, position, MediaKind::Voice);
        });
        contentRow->addWidget(voiceButton);
    } else if (message.hasVideo) {
        // 视频气泡：封面 + 中心播放角标，点击开播。封面拿不到（老消息、或生成失败）
        // 时退化成深色底 + 角标，仍然可点——不能因为没有封面就让视频打不开。
        auto* videoButton = new QPushButton(bubble);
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
        auto paintPlayBadge = [](QPixmap& target) {
            QPainter painter(&target);
            painter.setRenderHint(QPainter::Antialiasing, true);
            const QSizeF logicalSize = QSizeF(target.size()) / target.devicePixelRatioF();
            const QPointF center(logicalSize.width() / 2.0, logicalSize.height() / 2.0);
            const double radius = qMin(logicalSize.width(), logicalSize.height()) * 0.16;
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
        if (!message.video.localPath.trimmed().isEmpty())
            MessageImageLoader::instance().load(message.video.localPath, targetPixels, videoButton, showFrame,
                                                loadCover, true);
        else
            loadCover();
        videoButton->setFixedSize(coverWidth, coverHeight);
        UiPalette::setStyleSheet(videoButton, QStringLiteral("QPushButton#messageVideoButton { border: none; "
                                                             "padding: 0; background: transparent; }"));
        const QString durationText = message.video.durationSeconds > 0
                                         ? QStringLiteral("%1:%2")
                                               .arg(message.video.durationSeconds / 60, 2, 10, QLatin1Char('0'))
                                               .arg(message.video.durationSeconds % 60, 2, 10, QLatin1Char('0'))
                                         : QString();
        const QString sizeText = fileSizeText(message.video.sizeBytes);
        QStringList parts;
        if (!durationText.isEmpty()) parts << durationText;
        if (!sizeText.isEmpty()) parts << sizeText;
        videoButton->setToolTip(parts.isEmpty()
                                    ? QStringLiteral("点击播放")
                                    : QStringLiteral("点击播放 · %1").arg(parts.join(QStringLiteral(" · "))));
        connect(videoButton, &QPushButton::clicked, this,
                [this, attachment = message.video]() { openVideoPreview(attachment); });
        videoButton->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(videoButton, &QWidget::customContextMenuRequested, this, [this, videoButton](const QPoint& position) {
            showMediaMenu(videoButton, position, MediaKind::Video);
        });
        contentRow->addWidget(videoButton);
        if (!parts.isEmpty()) {
            auto* metaLabel = new QLabel(parts.join(QStringLiteral(" · ")), bubble);
            UiZoom::setStyle(metaLabel, QStringLiteral("color: #737373; font-size: @metadata;"));
            contentRow->addWidget(metaLabel);
        }
    } else if (message.hasFile) {
        // 文件气泡优先使用用户可读名称，并按文档、差异、视频或普通文件选择打开行为。
        // 预览不可用时保留另存为入口，不把尚未下载的缓存路径当成可复制文件。
        auto* fileButton = new QPushButton(bubble);
        fileButton->setObjectName(QStringLiteral("messageFileButton"));
        fileButton->setCursor(Qt::PointingHandCursor);
        const QString displayName =
            message.file.fileName.isEmpty() ? QFileInfo(message.file.localPath).fileName() : message.file.fileName;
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
            subtitle =
                size.isEmpty() ? QStringLiteral("视频，点击另存为") : QStringLiteral("视频 · %1，点击另存为").arg(size);
        } else {
            // 普通文件：无内嵌预览，点击直接另存为；有大小时一并展示。
            const QString size = fileSizeText(message.file.sizeBytes);
            subtitle =
                size.isEmpty() ? QStringLiteral("文件，点击另存为") : QStringLiteral("文件 · %1，点击另存为").arg(size);
        }
        fileButton->setText(QStringLiteral("%1 %2\n%3")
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
        connect(fileButton, &QPushButton::clicked, this, [this, attachment = message.file]() {
            if (isPreviewableDocument(attachment)) {
                openFilePreview(attachment);
            } else {
                saveFileAttachmentToLocal(attachment);
            }
        });
        fileButton->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(fileButton, &QWidget::customContextMenuRequested, this,
                [this, fileButton](const QPoint& position) { showMediaMenu(fileButton, position, MediaKind::File); });
        contentRow->addWidget(fileButton);
    } else {
        // 纯文本由 Markdown 视图统一排版；回复和转发仍引用这条消息的稳定标识。
        auto* markdownView = new ConversationMarkdownText(bubble);
        markdownView->setInteractionGuard([this] { return isCurrent(); });
        text_ = markdownView;
        if (actions_.reply) markdownView->setReplyHandler([this, quoted = message] { beginReplyTo(quoted); });
        if (actions_.forward)
            markdownView->setForwardHandler([this, forwarded = message] { openForwardDialog(forwarded); });
        markdownView->setMessageMarkdown(message.text, inlineDate ? presentation_.timestamp : QString());
        contentRow->addWidget(markdownView, 1);
    }

    const QString status = outgoing ? deliveryStatusIndicator(message.status) : QString();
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
        )")
                                                  .arg(receiptColor));
    }
    bubbleLayout->addLayout(contentRow);

    if (!outgoing && message.hasApprovalRequest && message.approvalRequest.isValid()) {
        // 审批按钮读取消息模型的最新决定状态；网络回调后重新按模型刷新本行。
        // 已处理、正在发送和可点击必须互斥，避免重复提交审批。
        const QString token = message.approvalRequest.token;
        const ApprovalState approvalState = presentation_.approval;
        if (approvalState != ApprovalState::Available) {
            const bool sent = approvalState == ApprovalState::Sent;
            const bool autoDeclined = approvalState == ApprovalState::AutoDeclined;
            const bool resolved = approvalState == ApprovalState::Resolved;
            auto* sentLabel = new QLabel(autoDeclined ? QStringLiteral("✕ 审批已因新消息自动拒绝")
                                         : resolved   ? QStringLiteral("✓ 审批已处理")
                                         : sent       ? QStringLiteral("✓ 审批选择已发送")
                                                      : QStringLiteral("审批选择正在发送…"),
                                         bubble);
            sentLabel->setObjectName(QStringLiteral("approvalSentLabel"));
            UiZoom::setStyle(sentLabel, QStringLiteral("QLabel#approvalSentLabel{color:%1;font-size: @detail;"
                                                       "font-weight:700;"
                                                       "padding:7px 2px;background:transparent;}")
                                            .arg(autoDeclined ? QStringLiteral("#737373")
                                                 : resolved   ? QStringLiteral("#737373")
                                                              : QStringLiteral("#737373")));
            bubbleLayout->addWidget(sentLabel);
        } else {
            auto* divider = new QFrame(bubble);
            divider->setFrameShape(QFrame::HLine);
            UiPalette::setStyleSheet(divider, QStringLiteral("color:#d4d4d4;background:#d4d4d4;max-height:1px;"));
            bubbleLayout->addWidget(divider);

            auto* actions = new QHBoxLayout();
            actions->setContentsMargins(0, 0, 0, 0);
            actions->setSpacing(UiZoom::s(8));
            for (RemoteIMApprovalAction action : message.approvalRequest.actions) {
                auto* button = new QPushButton(remoteIMApprovalActionTitle(action), bubble);
                const bool reject = action == RemoteIMApprovalAction::Reject;
                const bool persistent = action == RemoteIMApprovalAction::ApprovePrefix;
                button->setObjectName(action == RemoteIMApprovalAction::ApproveOnce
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
                                        : QStringLiteral("QPushButton{background:%1;border:1px solid "
                                                         "%1;border-radius:9px;"
                                                         "color:white;font-size: @detail;font-weight:700;padding:"
                                                         "7px 10px;}"
                                                         "QPushButton:hover{background:%2;border-color:%2;}")
                                              .arg(persistent ? QStringLiteral("#737373") : QStringLiteral("#171717"),
                                                   persistent ? QStringLiteral("#525252") : QStringLiteral("#171717")));
                connect(button, &QPushButton::clicked, this, [this, action] {
                    if (isCurrent() && actions_.approve) actions_.approve(action);
                });
                actions->addWidget(button);
            }
            bubbleLayout->addLayout(actions);
        }
    }

    // 图片/文件带配文时：配文与附件同属一条气泡，上下位置按发送时的排版走。
    // 占位文字（[图片消息]/[文件消息] …）不是真正配文，不再重复展示。
    if ((message.hasImage || message.hasFile) && !message.text.trimmed().isEmpty() &&
        !message.text.startsWith(QStringLiteral("[图片消息] ")) &&
        !message.text.startsWith(QStringLiteral("[文件消息] "))) {
        auto* captionView = new ConversationMarkdownText(bubble);
        captionView->setInteractionGuard([this] { return isCurrent(); });
        text_ = captionView;
        if (actions_.reply) captionView->setReplyHandler([this, quoted = message] { beginReplyTo(quoted); });
        if (actions_.forward)
            captionView->setForwardHandler([this, forwarded = message] { openForwardDialog(forwarded); });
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

    auto* bubbleRow = new QHBoxLayout();
    bubbleRow->setContentsMargins(0, 0, 0, 0);
    bubbleRow->setSpacing(UiZoom::s(8));
    bubbleRow->setAlignment(outgoing ? Qt::AlignRight : Qt::AlignLeft);
    bubbleRow->addWidget(bubble);
    int trailingWidth = deliveryStatusLabel ? UiZoom::s(24) : 0;
    if (!inlineDate && !presentation_.timestamp.isEmpty()) {
        // 附件/语音/审批的时间也属于气泡内部，在内容下方右对齐。
        // 不挤占气泡外的横向空间，图片配文和视频卡片使用同一条路径。
        auto* date = new QLabel(QStringLiteral("· ") + presentation_.timestamp, row);
        date->setObjectName(QStringLiteral("messageTimeLabel"));
        date->setProperty("messageTimestamp", presentation_.timestamp);
        bubbleLayout->addWidget(date, 0, Qt::AlignRight);
    }
    if (deliveryStatusLabel) bubbleRow->addWidget(deliveryStatusLabel, 0, Qt::AlignVCenter);
    // 尾部时间和投递标识完成实测后再确定气泡宽度；
    // 宽度不能提前凭文件类型估算，否则长文本和附件容易挤占可视区。
    bubble->setProperty("trailingMetadataWidth", trailingWidth);
    applyBubbleWidth(bubble, presentation_.availableWidth, expandedTextBubble);
    if (outgoing) rowLayout->addStretch(1);
    rowLayout->addLayout(bubbleRow);
}

void ConversationMessageView::applyBubbleWidth(QWidget* bubble, int availableWidth, bool expanded) {
    if (!bubble) return;
    int maximumWidth = availableWidth;
    maximumWidth = qMax(0, maximumWidth - bubble->property("trailingMetadataWidth").toInt());
    if (!bubble->property("fullWidthBody").toBool()) maximumWidth = qMin(maximumWidth, 1280);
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

const QString& ConversationMessageView::logicalMessageId() const {
    return presentation_.logicalMessageId;
}
void ConversationMessageView::updateToolCard(const QJsonObject& card) {
    presentation_.toolCard = card;
    if (auto* widget = findChild<RemoteIMToolCardWidget*>()) widget->setCard(card);
}
void ConversationMessageView::updateText(const QString& source) {
    presentation_.message.text = source;
    // A source may add a caption after its attachment is already visible.
    // Insert that text into the same bubble, leaving the media/quote/time alive.
    if (!text_ && (presentation_.message.hasImage || presentation_.message.hasFile) && !source.trimmed().isEmpty() &&
        !source.startsWith(QStringLiteral("[图片消息] ")) && !source.startsWith(QStringLiteral("[文件消息] "))) {
        auto* caption = new ConversationMarkdownText(bubble_);
        caption->setInteractionGuard([this] { return isCurrent(); });
        if (actions_.reply) caption->setReplyHandler(actions_.reply);
        if (actions_.forward) caption->setForwardHandler(actions_.forward);
        caption->setMessageMarkdown(source);
        auto* column = qobject_cast<QVBoxLayout*>(bubble_->layout());
        const int beforeDate = column->count() - (presentation_.timestamp.isEmpty() ? 0 : 1);
        column->insertWidget(presentation_.message.captionAbove ? 0 : qMax(0, beforeDate), caption);
        text_ = caption;
    }
    if (text_) {
        text_->updateMarkdown(source);
        text_->setFixedHeight(qMax(UiZoom::s(20), text_->heightForWidth(text_->width())));
    }
    setAvailableWidth(presentation_.availableWidth);
}
void ConversationMessageView::setAvailableWidth(int width) {
    presentation_.availableWidth = width;
    applyBubbleWidth(bubble_, width, bubble_->property("expandedTextBubble").toBool());
}
void ConversationMessageView::beginReplyTo(const RemoteIMMessage&) {
    if (isCurrent() && actions_.reply) actions_.reply();
}
void ConversationMessageView::openForwardDialog(const RemoteIMMessage&) {
    if (isCurrent() && actions_.forward) actions_.forward();
}
void ConversationMessageView::openImagePreview(const QString& path, QWidget* source) {
    if (isCurrent() && actions_.previewImage) actions_.previewImage(path, source);
}
void ConversationMessageView::openVideoPreview(const RemoteIMVideoAttachment& file) {
    if (isCurrent() && actions_.previewVideo) actions_.previewVideo(file);
}
void ConversationMessageView::openFilePreview(const RemoteIMFileAttachment& file) {
    if (isCurrent() && actions_.previewFile) actions_.previewFile(file);
}
void ConversationMessageView::saveFileAttachmentToLocal(const RemoteIMFileAttachment& file) {
    if (isCurrent() && actions_.saveFile) actions_.saveFile(file);
}

void ConversationMessageView::showMediaMenu(QWidget* source, const QPoint& position, MediaKind kind) {
    if (!isCurrent()) return;
    ActionPopup popup(source);
    ConversationMessageActions::Callbacks menu;
    menu.isCurrent = actions_.isCurrent;
    menu.reply = actions_.reply;
    menu.forward = actions_.forward;
    const auto& message = presentation_.message;
    if (kind == MediaKind::Image) {
        menu.copy = [this, path = message.image.localPath] {
            ConversationMessageActions::copyImage(path, this, actions_.isCurrent);
        };
        if (actions_.previewImage)
            menu.preview = [this, source, path = message.image.localPath] { openImagePreview(path, source); };
        if (actions_.saveFile)
            menu.save = [this, image = message.image] {
                saveFileAttachmentToLocal(
                    {image.localPath, QFileInfo(image.localPath).fileName(), {}, image.sizeBytes});
            };
    } else if (kind == MediaKind::Video) {
        if (actions_.previewVideo) menu.preview = [this, video = message.video] { openVideoPreview(video); };
    } else if (kind == MediaKind::File) {
        menu.copy = [this, path = message.file.localPath] {
            ConversationMessageActions::copyFile(path, this, actions_.isCurrent);
        };
        if (actions_.previewFile && isPreviewableDocument(message.file))
            menu.preview = [this, file = message.file] { openFilePreview(file); };
        if (actions_.saveFile) menu.save = [this, file = message.file] { saveFileAttachmentToLocal(file); };
    }
    ConversationMessageActions::populate(popup, source, menu);
    popup.exec(source->mapToGlobal(position));
}

bool ConversationMessageView::isCurrent() const {
    return actions_.isCurrent && actions_.isCurrent();
}
