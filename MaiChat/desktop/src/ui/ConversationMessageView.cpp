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
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QHideEvent>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QtMath>
#include <utility>

#include "agent/RemoteIMToolCardWidget.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"
#include "ui/AppMessageDialog.h"
#include "ui/ConversationMessageActions.h"
#include "ui/DesktopRasterImage.h"
#include "ui/DesktopAudioPlayback.h"
#include "ui/MessageContextMenu.h"
#include "ui/MessageImageLoader.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include "widgets/ActionPopup.h"

using namespace ConversationMessageFile;
namespace {
QWidget* makePermissionCard(QWidget* parent) {
    auto* card = new QFrame(parent);
    card->setObjectName("permissionCard");
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    UiZoom::setStyle(card, QStringLiteral(
        "QFrame#permissionCard{background:#ffffff;border:1px solid #dedede;border-radius:14px;}"));
    auto* column = new QVBoxLayout(card);
    column->setContentsMargins(UiZoom::s(14), UiZoom::s(10), UiZoom::s(14), UiZoom::s(8));
    column->setSpacing(UiZoom::s(9));
    return card;
}

// Keep every scope visible even when localized choices cannot share one row.
// Changing direction preserves the controls, focus and decision leases.
void fitPermissionActions(QWidget* card, int width) {
    if (!card || width <= 0) return;
    auto* actions = card->findChild<QBoxLayout*>("permissionActions");
    if (!actions) return;
    int needed = 0, widest = 0;
    for (int i = 0; i < actions->count(); ++i) {
        auto* button = actions->itemAt(i)->widget();
        const int natural = qMax(UiZoom::s(68), button->sizeHint().width());
        needed += natural + actions->spacing();
        widest = qMax(widest, natural);
    }
    const bool stack = needed > width - UiZoom::s(60);
    actions->setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    for (int i = 0; i < actions->count(); ++i)
        actions->itemAt(i)->widget()->setMinimumWidth(stack ? widest : UiZoom::s(68));
}

// Shared by decoded IM attachments and the local, pre-dispatch image echo.
// Fit physical pixels into the same logical slot, including fractional DPI.
void showImageThumbnail(QLabel* label, const QPixmap& image, QSize slot) {
    const qreal fit = qMax(qreal(image.width()) / slot.width(), qreal(image.height()) / slot.height());
    auto thumbnail = image;
    thumbnail.setDevicePixelRatio(qMax(100, qCeil(fit * 100)) / 100.0);
    label->setPixmap(thumbnail);
}

// Captions use the same typed text/tail-note layout as ordinary messages.
// SDK placeholder labels are media state, never a second visible caption.
bool hasAttachmentCaption(const RemoteIMMessage& message) {
    return (message.hasImage || message.hasFile) && ConversationMessageView::acceptsAttachmentCaption(message.text);
}

bool usesInlineTimestamp(const RemoteIMMessage& message, bool hasTool, bool hasPermission) {
    return !hasTool && !hasPermission &&
           ((!message.hasImage && !message.hasFile && !message.hasVideo && !message.hasVoice) ||
            hasAttachmentCaption(message));
}

QString fileAttachmentText(const RemoteIMFileAttachment& attachment) {
    const QString displayName =
        attachment.fileName.isEmpty() ? QFileInfo(attachment.localPath).fileName() : attachment.fileName;
    QString subtitle;
    QString icon = QStringLiteral("📄");
    if (isHtmlFile(attachment)) {
        subtitle = QStringLiteral("HTML 文件，点击预览");
    } else if (isMarkdownFile(attachment)) {
        subtitle = QStringLiteral("Markdown 文件，点击预览");
    } else if (isVideoFile(attachment)) {
        icon = QStringLiteral("🎬");
        const QString size = fileSizeText(attachment.sizeBytes);
        subtitle =
            size.isEmpty() ? QStringLiteral("视频，点击另存为") : QStringLiteral("视频 · %1，点击另存为").arg(size);
    } else {
        // 普通文件：无内嵌预览，点击直接另存为；有大小时一并展示。
        const QString size = fileSizeText(attachment.sizeBytes);
        subtitle =
            size.isEmpty() ? QStringLiteral("文件，点击另存为") : QStringLiteral("文件 · %1，点击另存为").arg(size);
    }
    return QStringLiteral("%1 %2\n%3")
        .arg(icon)
        .arg(displayName.isEmpty() ? QStringLiteral("file") : displayName)
        .arg(subtitle);
}

class ClickableImageLabel final : public QLabel {
public:
    explicit ClickableImageLabel(QString imagePath, std::function<void(const QString&, QWidget*)> onClick,
                                 QWidget* parent = nullptr)
        : QLabel(parent), imagePath_(std::move(imagePath)), onClick_(std::move(onClick)) {
        setCursor(Qt::PointingHandCursor);
    }

    void setImagePath(const QString& path) {
        imagePath_ = path;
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
        connect(this, &MarkdownLabel::fileReferenceActivated, this,
                [this](const MarkdownFileReference& reference, const QPoint& position) {
                    if (!isInteractionCurrent()) return;
                    // A reference is data supplied by a message, not a local-file grant.
                    // Keep explicit copy actions on the same owned popup as message actions.
                    ActionPopup popup(this);
                    appendFileReferenceActions(popup, reference);
                    MessageContextMenu::applyStyle(popup);
                    popup.exec(position);
                });

        resetOriginalAction();
    }
    void setInteractionGuard(std::function<bool()> current) override {
        MarkdownLabel::setInteractionGuard(std::move(current));
        resetOriginalAction();
    }
    void setTimestamp(const QString& timestamp) {
        setProperty("messageTimestamp", timestamp);
        setTrailingNote(timestamp.isEmpty() ? QString() : QStringLiteral("  \u00b7 ") + timestamp,
                        UiPalette::resolveColor(QColor(QStringLiteral("#171717"))),
                        UiZoom::textPixels(UiZoom::TextRole::Metadata));
        updateContentHeight();
    }

    void setMessageMarkdown(const QString& markdown, const QString& timestamp = {}, int initialContentWidth = 0) {
        setProperty("messageTimestamp", timestamp);
        // 时间戳接在正文最后一行的末尾，不另起一行——另起一行的话，
        // 一条「好」这样的单行消息会凭空多出一整行高。
        setTrailingNote(timestamp.isEmpty() ? QString() : QStringLiteral("  \u00b7 ") + timestamp,
                        UiPalette::resolveColor(QColor(QStringLiteral("#171717"))),
                        UiZoom::textPixels(UiZoom::TextRole::Metadata));
        setMarkdown(markdown);
        // A fixed incoming column is known before this child joins its layout.
        // Seed that width after parsing but before measuring its first height;
        // QWidget's temporary default width would shape the whole document twice.
        if (initialContentWidth > 0) resize(initialContentWidth, height());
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
        actions.isCurrent = interactionGuardSnapshot();
        actions.reply = replyHandler_;
        actions.forward = forwardHandler_;
        actions.recall = recallHandler_;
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
        if (const auto reference = fileReferenceAt(event->pos())) appendFileReferenceActions(popup, *reference);
        popup.exec(event->globalPos());
    }

public:
    // 「回复」由宿主注入：正文控件本身不知道自己属于哪个消息源，
    // 把消息塞进来会让它依赖整个消息模型，不如只收一个回调。
    void setReplyHandler(std::function<void()> handler) {
        replyHandler_ = std::move(handler);
    }
    void setRecallHandler(std::function<void()> handler) { recallHandler_=std::move(handler); }
    void setForwardHandler(std::function<void()> handler) {
        forwardHandler_ = std::move(handler);
    }

private:
    void appendFileReferenceActions(ActionPopup& popup, const MarkdownFileReference& reference) {
        const auto current = interactionGuardSnapshot();
        const QString source = markdown();
        const auto add = [&](const QString& title, const char* name, const QString& value) {
            auto* action = popup.addAction(MessageContextMenu::icon(MessageContextMenu::Icon::Copy), title);
            action->setObjectName(QString::fromLatin1(name));
            connect(action, &QAction::triggered, this, [this, current, source, value] {
                if (current() && markdown() == source) QApplication::clipboard()->setText(value);
            });
        };
        add(QStringLiteral("复制文件引用"), "messageCopyFileReferenceAction", reference.reference);
        add(QStringLiteral("复制文件路径"), "messageCopyFilePathAction", reference.path);
    }

    void resetOriginalAction() {
        if (copyOriginalDataAction_) {
            copyOriginalDataAction_->setEnabled(false);
            copyOriginalDataAction_->setObjectName(QStringLiteral("expiredCopyOriginalDataAction"));
            copyOriginalDataAction_->deleteLater();
        }
        copyOriginalDataAction_ = new QAction(QStringLiteral("复制原始数据"), this);
        copyOriginalDataAction_->setObjectName(QStringLiteral("copyOriginalDataAction"));
        const auto current = interactionGuardSnapshot();
        connect(copyOriginalDataAction_, &QAction::triggered, this, [this, current] {
            if (current()) QApplication::clipboard()->setText(markdown());
        });
    }
    QAction* copyOriginalDataAction_ = nullptr;
    std::function<void()> replyHandler_;
    std::function<void()> forwardHandler_;
    std::function<void()> recallHandler_;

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

bool ConversationMessageView::acceptsAttachmentCaption(const QString& text) {
    return !text.trimmed().isEmpty() && !text.startsWith(QStringLiteral("[图片消息] ")) &&
           !text.startsWith(QStringLiteral("[文件消息] "));
}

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

QWidget* ConversationMessageView::createQuoteBlock(QWidget* parent) {
    if (!presentation_.quote || presentation_.quote->digest.isEmpty()) return nullptr;

    const auto& quote = *presentation_.quote;
    const QString quoteMsgId = quote.targetId;
    // 只有源提供真实目标 ID 时才做成可点的。没有 ID 的引用块照常显示，
    // 但既不给手型光标也不装点击处理——点了没反应比不可点更让人困惑。
    QWidget* block = quoteMsgId.isEmpty() ? new QWidget(parent) : new ClickableWidget(parent, [this, quoteMsgId] {
        const auto current = actionLease();
        const auto callback = actions_.openQuote;
        QTimer::singleShot(0, this, [current, callback, quoteMsgId] {
            if (current() && callback) callback(quoteMsgId);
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

    const QString sender = quote.sender.trimmed();
    auto* text = new ElidedLabel(block);
    text->setObjectName(QStringLiteral("messageQuoteText"));
    text->setTextFormat(Qt::PlainText);
    text->setFullText(sender.isEmpty() ? quote.digest : sender + QStringLiteral("：") + quote.digest);
    // 引用块是单行摘要，超出用省略号，绝不让它把气泡撑高。
    text->setWordWrap(false);
    text->setTextInteractionFlags(Qt::NoTextInteraction);
    text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(text, 1);

    if (!quoteMsgId.isEmpty()) {
        block->setCursor(Qt::PointingHandCursor);
        block->setProperty("quoteTargetId", quoteMsgId);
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

int ConversationMessageView::timelineHorizontalInset() {
    return UiZoom::s(28);
}

ConversationMessageView::ConversationMessageView(Presentation presentation, Actions actions, QWidget* parent)
    : QWidget(parent), presentation_(std::move(presentation)), actions_(std::move(actions)) {
    const RemoteIMMessage& message = presentation_.message;
    QElapsedTimer creationProfile;
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE")) creationProfile.start();
    const auto recordCreation = qScopeGuard([&] {
        if (creationProfile.isValid())
            qInfo("conversation_prepare phase=row tool=%d media=%d us=%lld",
                  int(presentation_.tool.has_value() || message.hasToolCard),
                  int(message.hasImage || message.hasVoice || message.hasVideo || message.hasFile),
                  creationProfile.nsecsElapsed() / 1000);
    });
    const QString mediaPath = message.hasImage   ? message.image.localPath
                              : message.hasVoice ? message.voice.localPath
                              : message.hasVideo ? message.video.localPath
                                                 : message.file.localPath;
    attachmentState_ = presentation_.attachmentState.value_or(mediaPath.trimmed().isEmpty() ? AttachmentState::Pending
                                                                                            : AttachmentState::Ready);

    if (presentation_.logicalMessageId.isEmpty()) presentation_.logicalMessageId = message.id;
    setProperty("logicalMessageId", presentation_.logicalMessageId);
    setProperty("messageFragmentId", message.id);
    if (!presentation_.toolRun.isEmpty()) presentation_.tool = presentation_.toolRun.first();
    const bool hasTool = presentation_.tool.has_value() || message.hasToolCard;
    const bool hasPermission = presentation_.permission && !presentation_.permission->targetId.isEmpty();
    const bool hasQuote = presentation_.quote && !presentation_.quote->digest.isEmpty();
    const bool outgoing = message.direction == RemoteIMMessageDirection::Outgoing;
    const bool expandedTextBubble =
        hasTool || hasPermission ||
        (!message.hasImage && !message.hasFile && !message.hasVideo && !message.hasVoice &&
         (!outgoing || message.text.size() >= 50 || message.text.contains(QLatin1Char('\n'))));
    const bool fullWidthBody = !outgoing || hasTool;
    auto* row = this;
    row->setObjectName(outgoing ? QStringLiteral("messageRowOutgoing") : QStringLiteral("messageRowIncoming"));
    row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* rowLayout = new QBoxLayout(fullWidthBody ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(UiZoom::s(fullWidthBody ? 4 : 10));

    auto* bubble = new QWidget(row);
    bubble_ = bubble;
    bubble->setObjectName(outgoing && !hasTool ? QStringLiteral("messageBubbleOutgoing")
                                               : QStringLiteral("messageBubbleIncoming"));
    bubble->setProperty("fullWidthBody", fullWidthBody);
    bubble->setProperty("expandedTextBubble", expandedTextBubble);
    // 普通发送正文按真实排版收窄；字数和换行并不代表它一定需要占满整行。
    // 带引用或交互卡片的气泡继续由其完整子布局决定尺寸。
    const bool plainBody = !hasTool && !hasQuote && !hasPermission && !message.hasImage &&
                           !message.hasFile && !message.hasVideo && !message.hasVoice;
    bubble->setProperty("compactTextBubble", outgoing && plainBody);
    applyBubbleWidth(bubble, presentation_.availableWidth, expandedTextBubble);
    // A wrapped tool can be taller than its natural hint. Fixed would cap
    // the bubble at that hint and center it inside the taller measured row.
    bubble->setSizePolicy(QSizePolicy::Preferred, hasTool ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    // 取消消息外框；发送仍用浅蓝底区分，接收正文融入聊天背景。
    UiZoom::setStyle(bubble, outgoing && !hasTool
                                 ? QStringLiteral("#messageBubbleOutgoing{background:#f0f0f0;border:0;"
                                                  "border-radius:12px;}")
                                 : QStringLiteral("#messageBubbleIncoming{background:transparent;border:0;}"));

    auto* bubbleLayout = new QVBoxLayout(bubble);
    const bool standalone = hasPermission && !hasTool && presentation_.logicalMessageId.isEmpty();
    // File changes supply their own border and vertical padding. Preserve
    // the normal inter-row gap without an extra rule and two bubble insets.
    const bool fileChange = presentation_.toolCard && studioFileCard(presentation_.toolCard->card);
    const int verticalPadding = fileChange ? 0 : UiZoom::s(standalone ? 1 : 8);
    // The Markdown line box includes leading below the visible text. Share
    // that space above and below both incoming and outgoing text.
    const int opticalInset = plainBody
                                 ? qMin(verticalPadding, qRound(UiZoom::textPixels(UiZoom::TextRole::Body) *
                                                                TypographyTokens::kLineGapRatio / 2))
                                 : 0;
    bubbleLayout->setContentsMargins(fullWidthBody ? 0 : UiZoom::s(14), verticalPadding + opticalInset, UiZoom::s(14),
                                     verticalPadding - opticalInset);
    bubbleLayout->setSpacing(7);

    // 引用块在正文之上，和聊天软件的惯例一致：先看到「在回复什么」，再看到回复内容。
    if (QWidget* quoteBlock = createQuoteBlock(bubble)) {
        bubbleLayout->addWidget(quoteBlock);
    }

    const bool inlineDate = usesInlineTimestamp(message, hasTool, hasPermission);

    inlineTimestamp_ = inlineDate;

    // 工具卡及媒体/文本分支只负责气泡主体；时间、投递状态和审批控件在主体之后统一组装。
    // 附件路径可能暂时没有实体文件，视图要保留可恢复的占位与打开反馈。
    auto* contentRow = new QHBoxLayout();
    contentRow->setContentsMargins(0, 0, 0, 0);
    contentRow->setSpacing(10);

    if (hasTool) {
        auto* card = new RemoteIMToolCardWidget(message.id, bubble);
        if (!presentation_.toolRun.isEmpty())
            card->setPresentations(presentation_.toolRun);
        else if (presentation_.tool)
            card->setPresentation(*presentation_.tool);
        else
            card->setPreparedCard(presentation_.toolCard);
        card->setInteractionGuard(actionLease());
        ConversationMessageActions::Callbacks menu;
        menu.isCurrent = actionLease();
        menu.reply = actions_.reply;
        menu.forward = actions_.forward;
        card->setMessageActions(menu);
        card->fieldRequested = [this](const ConversationToolFieldRequest& request) {
            const auto current = actionLease();
            const auto callback = actions_.loadToolField;
            if (current() && callback) callback(request);
        };
        card->setExpanded(presentation_.toolExpanded);
        card->memberExpansionChanged = [this](const QString& part, bool expanded) {
            if (isCurrent() && actions_.toolMemberExpansionChanged) actions_.toolMemberExpansionChanged(part, expanded);
        };
        card->expansionChanged = [this](bool expanded) {
            presentation_.toolExpanded = expanded;
            if (isCurrent() && actions_.toolExpansionChanged) actions_.toolExpansionChanged(expanded);
        };
        contentRow->addWidget(card, 1);
    } else if (message.hasImage) {
        {
            auto* imageLabel = new ClickableImageLabel(
                message.image.localPath,
                [this](const QString& path, QWidget* source) {
                    if (!localImagePreview().isNull() || activateAttachment()) openImagePreview(path, source);
                },
                bubble);
            imageLabel->setObjectName(QStringLiteral("messageImageLabel"));
            image_ = imageLabel;
            // 接收缩略图的可见像素贴齐正文左沿；占位尺寸与发送消息原排布保持稳定。
            imageLabel->setAlignment((outgoing ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter);
            imageLabel->setMinimumSize(UiZoom::s(280), UiZoom::s(200));
            imageLabel->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(imageLabel, &QWidget::customContextMenuRequested, this, [this, imageLabel](const QPoint& position) {
                showMediaMenu(imageLabel, position, MediaKind::Image);
            });
            contentRow->addWidget(imageLabel);
        }
    } else if (message.hasVoice) {
        // One inline backend for IM and Creator, including duration
        // and retained-session pause. No OS association or second player path.
        auto* voiceCard = new QWidget(bubble);
        auto* voiceLayout = new QVBoxLayout(voiceCard);
        voiceLayout->setContentsMargins(0, 0, 0, 0);
        voiceLayout->setSpacing(UiZoom::s(6));
        auto* voiceLine = new QHBoxLayout;
        auto* voiceButton = new QPushButton(voiceCard);
        voice_ = voiceButton;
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
        voiceDuration_ = new QLabel(voiceCard);
        voiceDuration_->setObjectName(QStringLiteral("messageVoiceDuration"));
        UiZoom::setStyle(voiceDuration_, QStringLiteral("color:#737373;font-size: @metadata;"));
        // Let a short recording keep its natural width on a wide desktop.
        // Captions or permissions can still use the full available row.
        voiceCard->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        if (!hasQuote && !hasPermission && !hasAttachmentCaption(message))
            bubble->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        voiceLine->addWidget(voiceButton);
        voiceLine->addWidget(voiceDuration_);
        voiceLayout->addLayout(voiceLine);
        voicePlayback_ = new DesktopAudioPlayback(voiceCard);
        voicePlayback_->setObjectName(QStringLiteral("messageAudioPlayback"));
        voiceOwnerTimer_ = new QTimer(voiceCard);
        voiceOwnerTimer_->setInterval(50);
        connect(voiceOwnerTimer_, &QTimer::timeout, this, [this] {
            if (!isCurrent()) pauseMedia();
        });
        connect(voicePlayback_, &DesktopAudioPlayback::stateChanged, this, [this] { refreshVoicePlayback(); });
        connect(voicePlayback_, &DesktopAudioPlayback::durationChanged, this, [this] { refreshVoicePlayback(); });
        connect(voicePlayback_, &DesktopAudioPlayback::errorOccurred, this, [this](const QString& error) {
            voice_->setToolTip(error);
            refreshVoicePlayback();
        });
        connect(voiceButton, &QPushButton::clicked, this, [this] {
            if (!activateAttachment()) return;
            if (voicePlayback_->state() == DesktopAudioPlayback::State::Playing ||
                voicePlayback_->state() == DesktopAudioPlayback::State::Starting)
                voicePlayback_->pause();
            else
                voicePlayback_->play();
        });
        voiceButton->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(voiceButton, &QWidget::customContextMenuRequested, this, [this, voiceButton](const QPoint& position) {
            showMediaMenu(voiceButton, position, MediaKind::Voice);
        });
        contentRow->addWidget(voiceCard, 0, outgoing ? Qt::AlignRight : Qt::AlignLeft);
    } else if (message.hasVideo) {
        // 视频气泡：封面 + 中心播放角标，点击开播。封面拿不到（老消息、或生成失败）
        // 时退化成深色底 + 角标，仍然可点——不能因为没有封面就让视频打不开。
        auto* videoButton = new QPushButton(bubble);
        video_ = videoButton;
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
        refreshVideoFrame_ = [this, videoButton, targetPixels, coverDpr, paintPlayBadge, cover] {
            videoButton->setIcon(QIcon(cover));
            const auto generation = attachmentEpoch_;
            const QPointer<ConversationMessageView> alive(this);
            const auto showFrame = [alive, generation, videoButton, targetPixels, coverDpr,
                                    paintPlayBadge](const QPixmap& loaded) {
                if (!alive || alive->attachmentEpoch_ != generation) return;
                QPixmap composed =
                    loaded.scaled(targetPixels, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                composed.setDevicePixelRatio(coverDpr);
                paintPlayBadge(composed);
                videoButton->setIcon(QIcon(composed));
            };
            const auto loadCover = [alive, generation, videoButton, targetPixels, showFrame] {
                if (!alive || alive->attachmentEpoch_ != generation) return;
                const QString path = alive->presentation_.message.video.coverPath;
                if (!path.trimmed().isEmpty())
                    MessageImageLoader::instance().load(path, targetPixels, videoButton, showFrame, {}, true);
            };
            const QString path = presentation_.message.video.localPath;
            if (attachmentState_ == AttachmentState::Ready && !path.trimmed().isEmpty())
                MessageImageLoader::instance().load(path, targetPixels, videoButton, showFrame, loadCover, true);
            else
                loadCover();
        };
        videoButton->setFixedSize(coverWidth, coverHeight);
        UiPalette::setStyleSheet(videoButton, QStringLiteral("QPushButton#messageVideoButton { border: none; "
                                                             "padding: 0; background: transparent; }"));
        connect(videoButton, &QPushButton::clicked, this, [this] {
            if (activateAttachment()) openVideoPreview(presentation_.message.video);
        });
        videoButton->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(videoButton, &QWidget::customContextMenuRequested, this, [this, videoButton](const QPoint& position) {
            showMediaMenu(videoButton, position, MediaKind::Video);
        });
        contentRow->addWidget(videoButton);
        videoMetadata_ = new QLabel(bubble);
        UiZoom::setStyle(videoMetadata_, QStringLiteral("color:#737373;font-size:@metadata;"));
        contentRow->addWidget(videoMetadata_);
    } else if (message.hasFile) {
        // 文件气泡优先使用用户可读名称，并按文档、差异、视频或普通文件选择打开行为。
        // 预览不可用时保留另存为入口，不把尚未下载的缓存路径当成可复制文件。
        auto* fileButton = new QPushButton(bubble);
        file_ = fileButton;
        fileButton->setObjectName(QStringLiteral("messageFileButton"));
        fileButton->setCursor(Qt::PointingHandCursor);
        fileButton->setText(fileAttachmentText(message.file));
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
        connect(fileButton, &QPushButton::clicked, this, [this]() {
            if (!activateAttachment()) return;
            const auto& attachment = presentation_.message.file;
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
    } else if (!hasPermission || !message.text.isEmpty() || !presentation_.logicalMessageId.isEmpty()) {
        // 独立审批没有消息正文。空 Markdown 行会挤掉下方操作按钮。
        // 纯文本由 Markdown 视图统一排版；回复和转发仍引用这条消息的稳定标识。
        if (!outgoing && !hasQuote && !hasPermission && inlineDate && !message.hasApprovalDecision &&
            !message.hasToolFrame && !message.text.contains(QStringLiteral("```")))
            plainTextLayout_ = contentRow;
        auto* markdownView = new ConversationMarkdownText(bubble);
        markdownView->setInteractionGuard(actionLease());
        text_ = markdownView;
        markdownView->setRecallHandler(actions_.recall);
        if (actions_.reply) markdownView->setReplyHandler([this, quoted = message] { beginReplyTo(quoted); });
        if (actions_.forward)
            markdownView->setForwardHandler([this, forwarded = message] { openForwardDialog(forwarded); });
        const QMargins padding = bubbleLayout->contentsMargins();
        const int initialTextWidth = fullWidthBody && expandedTextBubble && presentation_.availableWidth > 0
                                         ? qMax(1, bubble->minimumWidth() - padding.left() - padding.right()) : 0;
        markdownView->setMessageMarkdown(message.text, inlineDate ? presentation_.timestamp : QString(), initialTextWidth);
        contentRow->addWidget(markdownView, 1);
    }

    bubbleLayout->addLayout(contentRow);

    if (!outgoing && hasPermission) {
        permissionHost_ = makePermissionCard(bubble);
        bubbleLayout->addWidget(permissionHost_);
        rebuildPermissionControls();
    }

    // 图片/文件带配文时：配文与附件同属一条气泡，上下位置按发送时的排版走。
    // 占位文字（[图片消息]/[文件消息] …）不是真正配文，不再重复展示。
    if (hasAttachmentCaption(message)) {
        auto* captionView = new ConversationMarkdownText(bubble);
        captionView->setInteractionGuard(actionLease());
        text_ = captionView;
        if (actions_.reply) captionView->setReplyHandler([this, quoted = message] { beginReplyTo(quoted); });
        if (actions_.forward)
            captionView->setForwardHandler([this, forwarded = message] { openForwardDialog(forwarded); });
        captionView->setMessageMarkdown(message.text, inlineDate ? presentation_.timestamp : QString());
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

    auto* bubbleRow = bubbleRow_ = new QHBoxLayout();
    bubbleRow->setContentsMargins(0, 0, 0, 0);
    bubbleRow->setSpacing(UiZoom::s(8));
    bubbleRow->setAlignment(outgoing ? Qt::AlignRight : Qt::AlignLeft);
    // 收发语音都把时间放在气泡外左侧。创作中心可在绑定后才指定末段时间。
    if (voice_) {
        voiceTime_ = new QLabel(row);
        voiceTime_->setObjectName(QStringLiteral("messageTimeLabel"));
        voiceTime_->setTextFormat(Qt::PlainText);
        voiceTime_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        bubbleRow->addWidget(voiceTime_, 0, Qt::AlignVCenter);
        updateVoiceTime();
    }
    bubbleRow->addWidget(bubble);
    if (!voice_ && !inlineDate && !presentation_.timestamp.isEmpty()) {
        // 其他附件和审批的时间保留在气泡内部，在内容下方右对齐。
        // 不挤占气泡外的横向空间，图片配文和视频卡片使用同一条路径。
        auto* date = new QLabel(QStringLiteral("· ") + presentation_.timestamp, row);
        date->setObjectName(QStringLiteral("messageTimeLabel"));
        time_ = date;
        date->setProperty("messageTimestamp", presentation_.timestamp);
        bubbleLayout->addWidget(date, 0, Qt::AlignRight);
    }
    if (outgoing && message.status == RemoteIMMessageStatus::Failed)
        markDeliveryFailed();
    else
        applyBubbleWidth(bubble, presentation_.availableWidth, expandedTextBubble);
    if (outgoing && !hasTool) rowLayout->addStretch(1);
    rowLayout->addLayout(bubbleRow);
    refreshAttachment();
}

void ConversationMessageView::markDeliveryFailed() {
    if (!bubbleRow_ || presentation_.message.direction != RemoteIMMessageDirection::Outgoing ||
        findChild<QLabel*>("messageStatusLabel", Qt::FindDirectChildrenOnly)) return;
    presentation_.message.status = RemoteIMMessageStatus::Failed;
    auto* badge = new QLabel(QStringLiteral("!"), this);
    badge->setObjectName(QStringLiteral("messageStatusLabel"));
    badge->setAccessibleName(tr("发送失败"));
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedSize(UiZoom::s(16), UiZoom::s(16));
    UiZoom::setStyle(badge, QStringLiteral(
        "QLabel#messageStatusLabel { border: none; border-radius: 8px; background: #e53935;"
        " color: white; font-size: @metadata; font-weight: 700; padding: 0; }"));
    bubbleRow_->addWidget(badge, 0, Qt::AlignVCenter);
    bubble_->setProperty("trailingMetadataWidth", UiZoom::s(24));
    setAvailableWidth(presentation_.availableWidth);
    badge->show();
    updateGeometry();
}

void ConversationMessageView::applyBubbleWidth(QWidget* bubble, int availableWidth, bool expanded) {
    if (!bubble) return;
    int maximumWidth = availableWidth;
    maximumWidth = qMax(0, maximumWidth - bubble->property("trailingMetadataWidth").toInt()
                                          - bubble->property("voiceTimeWidth").toInt());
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
void ConversationMessageView::updateToolCard(std::shared_ptr<const RemoteIMToolCardPresentation> card) {
    if (presentation_.tool) return;  // a typed host fragment never becomes an SDK-card source
    presentation_.toolCard = card;
    if (auto* widget = findChild<RemoteIMToolCardWidget*>()) widget->setPreparedCard(std::move(card));
}
void ConversationMessageView::updateText(const QString& source) {
    if (presentation_.message.hasImage && presentation_.message.text == source) return;
    presentation_.message.text = source;
    // A newly resolved earlier photo may take over a batch's caption.
    // Keep this photo and its actions, without a blank or duplicate label.
    if (presentation_.message.hasImage && text_ && !hasAttachmentCaption(presentation_.message)) {
        text_->hide();
        text_->setObjectName(QStringLiteral("expiredMessageCaption"));
        text_->deleteLater();
        text_ = nullptr;
    }
    // A source may add a caption after its attachment is already visible.
    // Insert that text into the same bubble, leaving the media/quote/time alive.
    if (!text_ && hasAttachmentCaption(presentation_.message)) {
        auto* caption = new ConversationMarkdownText(bubble_);
        caption->setInteractionGuard(actionLease());
        if (actions_.reply) caption->setReplyHandler(actions_.reply);
        if (actions_.forward) caption->setForwardHandler(actions_.forward);
        caption->setMessageMarkdown(source);
        auto* column = qobject_cast<QVBoxLayout*>(bubble_->layout());
        const int beforeDate = time_ ? column->indexOf(time_) : column->count();
        column->insertWidget(presentation_.message.captionAbove ? 0 : qMax(0, beforeDate), caption);
        text_ = caption;
    }
    if (text_) {
        text_->updateMarkdown(source);
        text_->setFixedHeight(qMax(UiZoom::s(20), text_->heightForWidth(text_->width())));
    }
    // A late caption moves the time into the existing text view, without
    // replacing its attachment, source binding or action lease.
    const bool inlineTime = usesInlineTimestamp(presentation_.message,
        presentation_.tool.has_value() || presentation_.message.hasToolCard,
        presentation_.permission && !presentation_.permission->targetId.isEmpty());
    if (inlineTime != inlineTimestamp_) {
        const QString timestamp = presentation_.timestamp;
        setTimestamp({});
        inlineTimestamp_ = inlineTime;
        setTimestamp(timestamp);
    }
    setAvailableWidth(presentation_.availableWidth);
}
void ConversationMessageView::updateToolPresentation(const ConversationToolPresentation& tool) {
    if (!presentation_.toolRun.isEmpty()) {
        auto values = presentation_.toolRun;
        for (auto& value : values)
            if (value.messageId == tool.messageId && value.partId == tool.partId) {
                value = tool;
                updateToolRun(values);
                return;
            }
        return;
    }
    if (!presentation_.tool || presentation_.tool->messageId != tool.messageId ||
        presentation_.tool->partId != tool.partId) return;
    presentation_.tool = tool;
    if (auto* card = findChild<RemoteIMToolCardWidget*>()) card->setPresentation(tool);
}

bool ConversationMessageView::updateToolRun(const QVector<ConversationToolPresentation>& tools) {
    if (tools.isEmpty() || tools.first().messageId != presentation_.logicalMessageId ||
        tools.first().partId != presentation_.message.id) return false;
    auto* card = findChild<RemoteIMToolCardWidget*>();
    if (!card || !card->setPresentations(tools)) return false;
    presentation_.toolRun = tools;
    presentation_.tool = tools.first();
    return true;
}

QStringList ConversationMessageView::toolPartIds() const {
    QStringList ids;
    if (presentation_.toolRun.isEmpty()) {
        if (presentation_.tool) ids.append(presentation_.tool->partId);
    } else for (const auto& value : presentation_.toolRun) ids.append(value.partId);
    return ids;
}

bool ConversationMessageView::parkTextBody(QWidget* pool) {
    if (!plainTextLayout_ || !text_ || text_->height() <= 0 || text_->hasSelection() ||
        text_->hasFocus() || property("searchHit").toBool() || QApplication::activePopupWidget() ||
        QWidget::mouseGrabber() == text_) return false;
    auto* body = static_cast<ConversationMarkdownText*>(text_);
    const auto measured = body->height();
    plainTextLayout_->removeWidget(body);
    plainTextLayout_->addSpacerItem(new QSpacerItem(1, measured, QSizePolicy::Expanding, QSizePolicy::Fixed));
    text_ = nullptr;
    // Copied menu callbacks must expire before this object can represent a
    // different message. Pooled labels retain neither text nor host closures.
    ++actionsEpoch_;
    body->setInteractionGuard([] { return false; });
    body->setReplyHandler({});
    body->setForwardHandler({});
    body->hide();
    if (pool->children().size() >= 16) {
        body->deleteLater();
    } else {
        body->setMarkdown({});
        body->setParent(pool);
    }
    return true;
}

void ConversationMessageView::restoreTextBody(QWidget* pool) {
    if (!hasParkedText()) return;
    auto* body = dynamic_cast<ConversationMarkdownText*>(
        pool->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"), Qt::FindDirectChildrenOnly));
    if (body) body->setParent(bubble_);
    else body = new ConversationMarkdownText(bubble_);
    text_ = body;
    body->setInteractionGuard(actionLease());
    if (actions_.reply) body->setReplyHandler([this] { beginReplyTo(presentation_.message); });
    if (actions_.forward) body->setForwardHandler([this] { openForwardDialog(presentation_.message); });
    const auto margins = bubble_->layout()->contentsMargins();
    const int width = qMax(1, bubble_->width() - margins.left() - margins.right());
    body->setMessageMarkdown(presentation_.message.text, presentation_.timestamp, width);
    delete plainTextLayout_->takeAt(0);
    plainTextLayout_->addWidget(body, 1);
    body->show();
}

void ConversationMessageView::setAvailableWidth(int width) {
    presentation_.availableWidth = width;
    fitPermissionActions(permissionHost_, width);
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
    if (!isCurrent() || !actions_.previewVideo || videoPreparationPending_) return;
    const auto current = attachmentLease();
    const auto preview = actions_.previewVideo;
    const auto prepare = actions_.prepareVideoPlayback;
    if (!prepare) {
        // Ordinary IM has always previewed only the clicked attachment. Creator
        // supplies its real source playlist through the preparation callback.
        preview(VideoPlayback{file, {}, 0});
        return;
    }
    videoPreparationPending_ = true;
    const QPointer<ConversationMessageView> owner(this);
    const quint64 epoch = actionsEpoch_;
    const quint64 attachment = attachmentEpoch_;
    auto finished = std::make_shared<bool>(false);
    prepare([owner, current, preview, epoch, attachment, finished](VideoPlayback value, const QString& error) {
        if (*finished) return;
        *finished = true;
        if (!owner || owner->actionsEpoch_ != epoch || owner->attachmentEpoch_ != attachment) return;
        owner->videoPreparationPending_ = false;
        if (!current()) return;
        if (!error.isEmpty()) {
            if (owner->video_) owner->video_->setToolTip(error);
            return;
        }
        preview(value);
    });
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
    menu.isCurrent = actionLease();
    menu.reply = actions_.reply;
    menu.recall = actions_.recall;
    menu.forward = actions_.forward;
    const auto& message = presentation_.message;
    if (attachmentState_ != AttachmentState::Ready) {
        ConversationMessageActions::populate(popup, source, menu);
        popup.exec(source->mapToGlobal(position));
        return;
    }
    menu.isCurrent = attachmentLease();
    if (kind == MediaKind::Image) {
        menu.copy = [this, path = message.image.localPath, current = attachmentLease()] {
            ConversationMessageActions::copyImage(path, this, current);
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
        menu.copy = [this, path = message.file.localPath, current = attachmentLease()] {
            ConversationMessageActions::copyFile(path, this, current);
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

namespace {
// Send approvals show only the recipient and exact outgoing content. Never
// offer blind approval of truncated or otherwise ambiguous arguments.
enum class SendPreview { Other, Invalid, Ready };
SendPreview addSendPreview(const QString& raw, QPlainTextEdit* body, QVBoxLayout* column, QWidget* parent) {
    // The native Codex event has a localized approval heading on its own line.
    QString payload = raw;
    for (const auto& prefix : {QStringLiteral("工具审批\n"), QStringLiteral("Tool approval\n")}) {
        if (payload.startsWith(prefix)) payload.remove(0, prefix.size());
    }
    const auto split = payload.indexOf('\n');
    if (split < 0) return SendPreview::Other;
    const QString tool = payload.left(split).trimmed();
    const bool reply = tool == "maichat_reply_message";
    const bool media = tool == "maichat_send_media";
    const bool group = tool == "maichat_send_group_text";
    const bool broadcast = tool == "maichat_broadcast_text";
    if (!reply && !media && !group && !broadcast && tool != "maichat_send_text") return SendPreview::Other;
    const auto args = QJsonDocument::fromJson(payload.mid(split + 1).toUtf8()).object();
    const auto invalidId = [](const QString& id) {
        return id.isEmpty() || id.contains(QRegularExpression(QStringLiteral("[\\p{C}\\s]")));
    };
    auto peer = args[group ? "group_id" : "peer_id"].toString();
    QString preview;
    if (broadcast) {
        // Keep the complete recipient list in the scrollable area, never
        // elide recipients or let a long list push the buttons out of reach.
        QStringList recipients;
        for (const auto& value : args["peer_ids"].toArray()) {
            if (invalidId(value.toString())) return SendPreview::Invalid;
            recipients << value.toString();
        }
        if (recipients.isEmpty() || args.size()!=2 || !args["text"].isString()) return SendPreview::Invalid;
        peer = QStringLiteral("%1 位好友").arg(recipients.size());
        preview = recipients.join(QStringLiteral("、")) + QStringLiteral("\n\n") + args["text"].toString();
    } else if (invalidId(peer)) {
        return SendPreview::Invalid;
    } else if (group) {
        const auto name = args["group_name"].toString().simplified();
        if (args.size() != (name.isEmpty() ? 2 : 3) || !args["text"].isString()) return SendPreview::Invalid;
        if (!name.isEmpty()) peer = QStringLiteral("%1（%2）").arg(name, peer);
        preview = args["text"].toString();
    } else if (media) {
        if (args["file_path"].toString().isEmpty() || args["type"].toString().isEmpty() ||
            (args.contains("caption") && !args["caption"].isString()) ||
            args.size() != (args.contains("caption") ? 4 : 3)) return SendPreview::Invalid;
        preview = args["type"].toString() + QStringLiteral("  ·  ") + args["file_path"].toString();
        if (!args["caption"].toString().isEmpty()) preview += "\n" + args["caption"].toString();
    } else {
        if (!args["text"].isString() || args.size() != (reply ? 3 : 2) ||
            (reply && args["message_id"].toString().isEmpty())) return SendPreview::Invalid;
        if (reply) preview = QStringLiteral("回复消息 %1\n").arg(args["message_id"].toString());
        preview += args["text"].toString();
    }
    auto* header = new QWidget(parent);
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(UiZoom::s(10));
    auto* title = new QLabel(broadcast ? QStringLiteral("群发消息") : group ? QStringLiteral("发送群消息") :
                             media ? QStringLiteral("发送附件") :
                             reply ? QStringLiteral("回复消息") : QStringLiteral("发送消息"), header);
    UiZoom::setFont(title, UiZoom::TextRole::Body, title->font());
    UiZoom::setStyle(title, QStringLiteral("font-weight:600;"));
    auto* recipient = new QLabel(QStringLiteral("给  ") + peer, header);
    recipient->setObjectName(QStringLiteral("approvalRecipient"));
    recipient->setTextFormat(Qt::PlainText);
    recipient->setTextInteractionFlags(Qt::TextSelectableByMouse);
    recipient->setWordWrap(true);
    UiZoom::setFont(recipient, UiZoom::TextRole::Body, recipient->font());
    UiZoom::setStyle(recipient, QStringLiteral("color:#1667bb;"));
    row->addWidget(title);
    row->addWidget(recipient, 1);
    column->addWidget(header);
    body->setPlainText(preview);
    return SendPreview::Ready;
}
}  // namespace

void ConversationMessageView::rebuildPermissionControls() {
    if (!permissionHost_ || !presentation_.permission) return;
    auto* column = static_cast<QVBoxLayout*>(permissionHost_->layout());
    for (auto* child : permissionHost_->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
        child->setEnabled(false);
        child->hide();
        child->setObjectName(QStringLiteral("expiredPermissionControl"));
        child->deleteLater();
    }
    while (auto* item = column->takeAt(0)) {
        if (auto* childLayout = item->layout())
            delete childLayout;
        else
            delete item;
    }
    const ApprovalState approvalState = presentation_.permission->state;
    SendPreview preview = SendPreview::Other;
    if (!presentation_.permission->description.isEmpty()) {
        auto* details = new QPlainTextEdit(permissionHost_);
        details->setObjectName(QStringLiteral("approvalDescription"));
        details->setReadOnly(true);
        const QString& raw = presentation_.permission->description;
        preview = addSendPreview(raw, details, column, permissionHost_);
        if (preview == SendPreview::Other) {
            // The adapters put the operation on line one. Never interpret
            // commands or user-supplied labels as rich text.
            const auto split = raw.indexOf('\n');
            const bool titled = split > 0 && split <= 80 && split + 1 < raw.size();
            auto* heading = new QLabel(titled ? raw.left(split) : tr("操作审批"), permissionHost_);
            heading->setObjectName("approvalTitle");
            heading->setTextFormat(Qt::PlainText);
            heading->setWordWrap(true);
            heading->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
            UiZoom::setFont(heading, UiZoom::TextRole::Body, heading->font());
            UiZoom::setStyle(heading, QStringLiteral("color:#171717;font-weight:600;"));
            column->addWidget(heading);
            auto content = titled ? raw.mid(split + 1) : raw;
            // A connector can omit cwd or reason. Preserve command indentation.
            if (content.startsWith('\n')) content.remove(0, 1);
            if (content.endsWith('\n')) content.chop(1);
            details->setPlainText(content);
        }
        if (preview == SendPreview::Invalid)
            details->setPlainText(QStringLiteral("无法完整显示收件人或内容，请拒绝并重新发送。"));
        details->setFrameShape(QFrame::NoFrame);
        details->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        details->document()->setDocumentMargin(UiZoom::s(8));
        UiZoom::setFont(details, UiZoom::TextRole::Body, details->font());
        UiZoom::setStyle(details, QStringLiteral(
            "QPlainTextEdit{background:#f5f6f8;color:#171717;border:none;border-radius:9px;}"));
        // Long arguments remain selectable and scroll independently of the choices.
        const auto lines = details->document()->blockCount();
        const int limit = UiZoom::s(presentation_.logicalMessageId.isEmpty() ? 120 : 180);
        const int compact = details->fontMetrics().height() * lines + UiZoom::s(28);
        details->setMinimumHeight(UiZoom::s(44));
        details->setMaximumHeight(lines < 4 && details->toPlainText().size() < 96
            ? qBound(UiZoom::s(46), compact, limit) : limit);
        column->addWidget(details);
    }
    if (approvalState != ApprovalState::Available) {
        const bool sent = approvalState == ApprovalState::Sent;
        const bool autoDeclined = approvalState == ApprovalState::AutoDeclined;
        const bool resolved = approvalState == ApprovalState::Resolved;
        auto* sentLabel = new QLabel(autoDeclined ? QStringLiteral("✕ 审批已因新消息自动拒绝")
                                     : resolved   ? QStringLiteral("✓ 审批已处理")
                                     : sent       ? QStringLiteral("✓ 审批选择已发送")
                                                  : QStringLiteral("审批选择正在发送…"),
                                     permissionHost_);
        sentLabel->setObjectName(QStringLiteral("approvalSentLabel"));
        UiZoom::setStyle(sentLabel, QStringLiteral(
            "QLabel#approvalSentLabel{color:#656565;font-size: @detail;padding:3px 0;background:transparent;}"));
        column->addWidget(sentLabel, 0, Qt::AlignRight);
    } else {
        auto* actions = new QHBoxLayout();
        actions->setObjectName("permissionActions");
        actions->setContentsMargins(0, 0, 0, 0);
        actions->setSpacing(UiZoom::s(8));
        actions->setAlignment(Qt::AlignRight);
        for (const auto& choice : presentation_.permission->choices) {
            auto* button = new QPushButton(choice.title, permissionHost_);
            const bool reject = choice.kind == PermissionChoiceKind::Reject;
            button->setEnabled(!choice.key.isEmpty() && !choice.title.isEmpty() &&
                               (reject || preview != SendPreview::Invalid));
            const bool persistent = choice.kind == PermissionChoiceKind::Remember;
            button->setObjectName(choice.kind == PermissionChoiceKind::Approve
                                      ? QStringLiteral("approvalApproveOnceButton")
                                  : persistent ? QStringLiteral("approvalApprovePrefixButton")
                                               : QStringLiteral("approvalRejectButton"));
            button->setCursor(Qt::PointingHandCursor);
            // Only the one-off action gets a solid fill. Lasting grants stay
            // separate and never become the keyboard default.
            button->setAutoDefault(false);
            button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            button->setMinimumSize(UiZoom::s(68), UiZoom::s(32));
            const bool once = !reject && !persistent;
            UiZoom::setStyle(button, QStringLiteral(
                "QPushButton{background:%1;color:%2;border:1px solid %3;border-radius:9px;"
                "font-size: @detail;font-weight:600;padding:5px 15px;}"
                "QPushButton:hover{background:%4;}"
                "QPushButton:focus{border-color:#007aff;}"
                "QPushButton:pressed{background:%5;}"
                "QPushButton:disabled{background:#f4f4f4;color:#999999;border-color:#eeeeee;}")
                .arg(once ? "#171717" : persistent ? "#ededed" : "#ffffff",
                     once ? "#ffffff" : "#303030", once ? "#171717" : persistent ? "#ededed" : "#dedede",
                     once ? "#343434" : "#e7e7e7", once ? "#000000" : "#dcdcdc"));
            const PermissionDecision decision{presentation_.permission->targetId, choice.key};
            const auto current = actionLease();
            const auto callback = actions_.decidePermission;
            connect(button, &QPushButton::clicked, this, [this, current, callback, decision] {
                if (current() && presentation_.permission->state == ApprovalState::Available && callback)
                    callback(decision);
            });
            actions->addWidget(button, 0, Qt::AlignRight);
        }
        column->addLayout(actions);
        fitPermissionActions(permissionHost_, presentation_.availableWidth);
    }
}

void ConversationMessageView::pauseMedia() {
    if (voiceOwnerTimer_) voiceOwnerTimer_->stop();
    if (voicePlayback_ && (voicePlayback_->state() == DesktopAudioPlayback::State::Playing ||
                           voicePlayback_->state() == DesktopAudioPlayback::State::Starting))
        voicePlayback_->pause();
}

void ConversationMessageView::hideEvent(QHideEvent* event) {
    pauseMedia();
    QWidget::hideEvent(event);
}

void ConversationMessageView::refreshVoicePlayback() {
    if (!voicePlayback_ || !voice_) return;
    const auto state = voicePlayback_->state();
    const bool playing = state == DesktopAudioPlayback::State::Playing || state == DesktopAudioPlayback::State::Starting;
    if (playing) {
        if (!voiceOwnerTimer_->isActive()) voiceOwnerTimer_->start();
    } else voiceOwnerTimer_->stop();
    const bool ready = attachmentState_ == AttachmentState::Ready;
    if (ready) {
        voice_->setText(playing ? QStringLiteral("Ⅱ 暂停语音") : QStringLiteral("▶ 播放语音"));
        voice_->setAccessibleName(playing ? QStringLiteral("暂停音频") : QStringLiteral("播放音频"));
        if (state != DesktopAudioPlayback::State::Error) voice_->setToolTip({});
    }
    const qint64 duration = voicePlayback_->durationUs() > 0
                                ? voicePlayback_->durationUs() / 1000000
                                : qMax(0, presentation_.message.voice.durationSeconds);
    // Keep the duration and the row size stable across play and pause.
    voiceDuration_->setText(QStringLiteral("%1:%2").arg(duration / 60).arg(duration % 60, 2, 10, QLatin1Char('0')));
}

void ConversationMessageView::updateActions(Actions actions) {
    pauseMedia();
    bindActions(std::move(actions));
}

void ConversationMessageView::bindActions(Actions actions) {
    videoPreparationPending_ = false;
    ++actionsEpoch_;
    actions_ = std::move(actions);
    refreshVoicePlayback();
    if (text_) {
        text_->setInteractionGuard(actionLease());
        auto* body = static_cast<ConversationMarkdownText*>(text_);
        body->setReplyHandler(actions_.reply ? std::function<void()>([this] { beginReplyTo(presentation_.message); })
                                             : std::function<void()>{});
        body->setForwardHandler(actions_.forward
                                    ? std::function<void()>([this] { openForwardDialog(presentation_.message); })
                                    : std::function<void()>{});
    }
    if (auto* card = findChild<RemoteIMToolCardWidget*>()) {
        card->setInteractionGuard(actionLease());
        ConversationMessageActions::Callbacks menu;
        menu.isCurrent = actionLease();
        menu.reply = actions_.reply;
        menu.forward = actions_.forward;
        card->setMessageActions(menu);
    }
    rebuildPermissionControls();
}
std::function<bool()> ConversationMessageView::actionLease() const {
    const QPointer<ConversationMessageView> owner(const_cast<ConversationMessageView*>(this));
    const quint64 epoch = actionsEpoch_;
    const auto current = actions_.isCurrent;
    return [owner, epoch, current] { return owner && owner->actionsEpoch_ == epoch && current && current(); };
}
void ConversationMessageView::setDividerVisible(bool visible, int topInset) {
    if (presentation_.toolCard && studioFileCard(presentation_.toolCard->card)) visible = false;
    // Zoom can change the spacing while the same row remains a boundary.
    layout()->setContentsMargins(0, visible ? topInset : 0, 0, 0);
    if (property("showMessageDivider").isValid() && property("showMessageDivider").toBool() == visible) return;
    setProperty("showMessageDivider", visible);
    style()->unpolish(this);
    style()->polish(this);
    updateGeometry();
    update();
}

bool ConversationMessageView::presentToolGroup(AgentToolGroupWidget* summary, int count, bool expanded) {
    // IM and both Agent surfaces share one row layout. The real message owns
    // the divider and the disclosure even while its tool body is collapsed.
    if (summary) {
        auto* column = static_cast<QBoxLayout*>(layout());
        if (column->indexOf(summary) < 0) column->insertWidget(0, summary, 0, Qt::AlignLeft);
        summary->setExpanded(expanded);
        auto* button = summary->disclosureButton();
        button->setProperty("toolGroupCount", count);
        button->setProperty("toolGroupExpanded", expanded);
        button->setAccessibleName(button->text());
        button->setAccessibleDescription(expanded ? tr("工具组已展开") : tr("工具组已收起"));
        summary->show();
    }
    // IM can group a single command before the next event arrives.
    const bool showBody = count == 0 || expanded;
    bubble_->setVisible(showBody);
    if (auto* status = findChild<QLabel*>("messageStatusLabel", Qt::FindDirectChildrenOnly))
        status->setVisible(showBody);
    return summary || showBody;
}

void ConversationMessageView::bindTimelineDividers(MarkdownView& view) {
    if (view.property("sharedMessageDividersBound").toBool()) return;
    view.setProperty("sharedMessageDividersBound", true);
    const auto refresh = [&view] {
        QElapsedTimer profile;
        if (qEnvironmentVariableIsSet("MAICHAT_SESSION_SWITCH_PROFILE")) profile.start();
        int visited = 0;
        int changed = 0;
        ConversationMessageView* previous = nullptr;
        for (QWidget* widget : view.orderedWidgets()) {
            ++visited;
            auto* row = dynamic_cast<ConversationMessageView*>(widget);
            if (!row) continue;
            const bool divided = previous && previous->logicalMessageId() != row->logicalMessageId();
            changed += !row->property("showMessageDivider").isValid() || row->property("showMessageDivider").toBool() != divided;
            // Markdown timelines own their inter-item spacing separately from IM.
            row->setDividerVisible(divided, UiZoom::s(10));
            previous = row;
        }
        if (profile.isValid()) qInfo("conversation_prepare phase=boundaries widgets=%d changed=%d us=%lld",
                                   visited, changed, profile.nsecsElapsed() / 1000);
    };
    QObject::connect(&view, &MarkdownView::itemsChanged, &view, refresh);
    refresh();
}

void ConversationMessageView::updateVoiceTime() {
    const auto& time = presentation_.timestamp;
    voiceTime_->setText(time);
    voiceTime_->setProperty("messageTimestamp", time);
    voiceTime_->setVisible(!time.isEmpty());
    // 为外置时间及其间距留宽，清空时间时归还给播放控件。
    bubble_->setProperty("voiceTimeWidth", time.isEmpty() ? 0 : voiceTime_->sizeHint().width() + UiZoom::s(8));
}

void ConversationMessageView::setTimestamp(const QString& timestamp) {
    if (presentation_.timestamp == timestamp) return;
    presentation_.timestamp = timestamp;
    if (voiceTime_) {
        updateVoiceTime();
    } else if (inlineTimestamp_ && text_) {
        static_cast<ConversationMarkdownText*>(text_)->setTimestamp(timestamp);
    } else if (timestamp.isEmpty()) {
        if (time_) {
            time_->hide();
            time_->setObjectName(QStringLiteral("expiredMessageTimeLabel"));
            time_->deleteLater();
            time_ = nullptr;
        }
    } else {
        if (!time_) {
            time_ = new QLabel(bubble_);
            time_->setObjectName(QStringLiteral("messageTimeLabel"));
            static_cast<QVBoxLayout*>(bubble_->layout())->addWidget(time_, 0, Qt::AlignRight);
        }
        time_->setText(QStringLiteral("· ") + timestamp);
        time_->setProperty("messageTimestamp", timestamp);
    }
    // Creator assigns/moves the logical-tail timestamp after row creation.
    // Re-measure that same bubble: its previous compact width excluded this
    // note and would otherwise force a short reply's time onto another line.
    setAvailableWidth(presentation_.availableWidth);
    updateGeometry();
}
void ConversationMessageView::setPermissionState(ApprovalState state) {
    if (!presentation_.permission || presentation_.permission->state == state) return;
    presentation_.permission->state = state;
    rebuildPermissionControls();
}

bool ConversationMessageView::activateAttachment() {
    if (!isCurrent()) return false;
    if (attachmentState_ == AttachmentState::Ready) return true;
    if (attachmentState_ == AttachmentState::Failed && actions_.retryAttachment) actions_.retryAttachment();
    return false;
}

std::function<bool()> ConversationMessageView::attachmentLease() const {
    const QPointer<ConversationMessageView> owner(const_cast<ConversationMessageView*>(this));
    const quint64 epoch = attachmentEpoch_;
    const auto current = actionLease();
    return [owner, epoch, current] { return owner && owner->attachmentEpoch_ == epoch && current(); };
}

bool ConversationMessageView::updateAttachment(const RemoteIMMessage& value, AttachmentState state) {
    const auto& old = presentation_.message;
    if (value.id != old.id || value.hasImage != old.hasImage || value.hasVoice != old.hasVoice ||
        value.hasVideo != old.hasVideo || value.hasFile != old.hasFile || (!image_ && !voice_ && !video_ && !file_))
        return false;
    const bool same =
        old.image.localPath == value.image.localPath && old.image.width == value.image.width &&
        old.image.height == value.image.height && old.image.sizeBytes == value.image.sizeBytes &&
        old.voice.localPath == value.voice.localPath && old.voice.durationSeconds == value.voice.durationSeconds &&
        old.file.localPath == value.file.localPath && old.file.fileName == value.file.fileName &&
        old.file.mimeType == value.file.mimeType && old.file.sizeBytes == value.file.sizeBytes &&
        old.video.localPath == value.video.localPath && old.video.coverPath == value.video.coverPath &&
        old.video.fileName == value.video.fileName && old.video.durationSeconds == value.video.durationSeconds &&
        old.video.sizeBytes == value.video.sizeBytes;
    if (same && attachmentState_ == state) return true;
    auto& target = presentation_.message;
    // A prepared attachment supersedes any in-memory composer preview.
    presentation_.localImagePreview = {};
    target.image = value.image;
    target.voice = value.voice;
    target.video = value.video;
    target.file = value.file;
    attachmentState_ = state;
    presentation_.attachmentState = state;
    ++attachmentEpoch_;
    videoPreparationPending_ = false;
    refreshAttachment();
    updateGeometry();
    return true;
}

void ConversationMessageView::refreshAttachment() {
    if (!image_ && !voice_ && !video_ && !file_) return;
    const auto& message = presentation_.message;
    const QString path = image_   ? message.image.localPath
                         : voice_ ? message.voice.localPath
                         : video_ ? message.video.localPath
                                  : message.file.localPath;
    if (attachmentState_ == AttachmentState::Ready && (path.trimmed().isEmpty() || path.contains(QChar(0))))
        attachmentState_ = AttachmentState::Failed;
    presentation_.attachmentState = attachmentState_;
    const bool ready = attachmentState_ == AttachmentState::Ready;
    const bool failed = attachmentState_ == AttachmentState::Failed;
    const auto cursor = ready || (failed && bool(actions_.retryAttachment)) ? Qt::PointingHandCursor : Qt::ArrowCursor;
    if (image_) {
        auto* label = static_cast<ClickableImageLabel*>(image_);
        label->setImagePath(path);
        label->setCursor(cursor);
        label->setToolTip(failed && actions_.retryAttachment ? QStringLiteral("加载失败，点击重试") : QString());
        label->setProperty("attachmentState", ready    ? QStringLiteral("ready")
                                              : failed ? QStringLiteral("failed")
                                                       : QStringLiteral("pending"));
        label->setProperty("pendingImageKey", QStringLiteral("media-update-%1").arg(attachmentEpoch_));
        // Keep the original implicitly shared for click-to-preview. The row
        // still has no file, so path-based actions stay unavailable.
        if (!localImagePreview().isNull()) {
            label->setCursor(Qt::PointingHandCursor);
            const auto& image = localImagePreview();
            const QSize slot = label->minimumSize();
            const QSize pixels = (QSizeF(slot) * label->devicePixelRatioF()).toSize();
            const bool shrink = image.width() > pixels.width() || image.height() > pixels.height();
            auto pixmap = QPixmap::fromImage(shrink ? image.scaled(pixels, Qt::KeepAspectRatio) : image);
            showImageThumbnail(label, pixmap, slot);
            return;
        }
        label->setPixmap(QPixmap());
        label->setText(failed ? QStringLiteral("图片加载失败") : QStringLiteral("正在加载图片…"));
        if (ready) {
            const QPointer<ConversationMessageView> owner(this);
            const quint64 epoch = attachmentEpoch_;
            const QSize slot = label->minimumSize();
            const QSize pixels = (QSizeF(slot) * label->devicePixelRatioF()).toSize();
            MessageImageLoader::instance().load(
                path, pixels, label,
                [owner, epoch, label, slot](const QPixmap& image) {
                    if (!owner || owner->attachmentEpoch_ != epoch) return;
                    showImageThumbnail(label, image, slot);
                },
                [owner, epoch] {
                    if (!owner || owner->attachmentEpoch_ != epoch) return;
                    owner->attachmentState_ = AttachmentState::Failed;
                    owner->refreshAttachment();
                });
        }
    }
    if (voice_) {
        voice_->setCursor(cursor);
        const int seconds = qMax(1, message.voice.durationSeconds);
        voice_->setText(ready    ? QStringLiteral("🔊 语音 %1\"").arg(seconds)
                        : failed ? QStringLiteral("语音加载失败")
                                 : QStringLiteral("正在加载语音…"));
        voice_->setMinimumWidth(UiZoom::s(120 + qMin(seconds, 30) * 4));
        if (ready) {
            if (voicePlayback_->source() != path) voicePlayback_->setSource(path);
        } else {
            pauseMedia();
            voicePlayback_->setSource({});
        }
        refreshVoicePlayback();
    }
    if (file_) {
        file_->setCursor(cursor);
        file_->setText(ready
                           ? fileAttachmentText(message.file)
                           : QStringLiteral("📄 %1\n%2")
                                 .arg(message.file.fileName.isEmpty() ? QStringLiteral("附件") : message.file.fileName,
                                      failed ? QStringLiteral("附件加载失败") : QStringLiteral("正在加载附件…")));
    }
    if (video_) {
        video_->setCursor(cursor);
        video_->setProperty("pendingImageKey", QStringLiteral("media-update-%1").arg(attachmentEpoch_));
        if (refreshVideoFrame_) refreshVideoFrame_();
        QStringList parts;
        if (message.video.durationSeconds > 0)
            parts << QStringLiteral("%1:%2")
                         .arg(message.video.durationSeconds / 60, 2, 10, QLatin1Char('0'))
                         .arg(message.video.durationSeconds % 60, 2, 10, QLatin1Char('0'));
        const QString size = fileSizeText(message.video.sizeBytes);
        if (!size.isEmpty()) parts << size;
        if (!ready) parts << (failed ? QStringLiteral("视频加载失败") : QStringLiteral("正在加载视频…"));
        videoMetadata_->setText(parts.join(QStringLiteral(" · ")));
        videoMetadata_->setVisible(!parts.isEmpty());
        video_->setToolTip(ready ? (parts.isEmpty()
                                        ? QStringLiteral("点击播放")
                                        : QStringLiteral("点击播放 · %1").arg(parts.join(QStringLiteral(" · "))))
                                 : parts.join(QStringLiteral(" · ")));
    }
}

void ConversationMessageView::updatePermission(std::optional<Permission> permission) {
    if (permission && permission->targetId.isEmpty()) permission.reset();
    bool same = bool(permission) == bool(presentation_.permission);
    if (same && permission) {
        const auto& old = *presentation_.permission;
        same = old.targetId == permission->targetId && old.description == permission->description &&
               old.choices.size() == permission->choices.size();
        for (int index = 0; same && index < old.choices.size(); ++index)
            same = old.choices[index].kind == permission->choices[index].kind &&
                   old.choices[index].key == permission->choices[index].key &&
                   old.choices[index].title == permission->choices[index].title;
    }
    if (same) {
        if (permission) setPermissionState(permission->state);
        return;
    }
    presentation_.permission = std::move(permission);
    const auto& message = presentation_.message;
    const bool outgoing = message.direction == RemoteIMMessageDirection::Outgoing;
    const bool hasTool = presentation_.tool.has_value() || message.hasToolCard;
    const bool hasPermission = presentation_.permission.has_value();
    auto* column = static_cast<QVBoxLayout*>(bubble_->layout());
    if (hasPermission && !outgoing && !permissionHost_) {
        permissionHost_ = makePermissionCard(bubble_);
        int position = time_ ? column->indexOf(time_) : column->count();
        if (text_ && (message.hasImage || message.hasFile) && !message.captionAbove) position = column->indexOf(text_);
        column->insertWidget(qMax(0, position), permissionHost_);
    } else if (!hasPermission && permissionHost_) {
        permissionHost_->setEnabled(false);
        permissionHost_->hide();
        for (auto* child : permissionHost_->findChildren<QWidget*>())
            child->setObjectName(QStringLiteral("expiredPermissionControl"));
        column->removeWidget(permissionHost_);
        permissionHost_->deleteLater();
        permissionHost_ = nullptr;
    }
    const bool inlineTime = usesInlineTimestamp(message, hasTool, hasPermission);
    if (inlineTime != inlineTimestamp_) {
        const QString timestamp = presentation_.timestamp;
        setTimestamp({});
        inlineTimestamp_ = inlineTime;
        setTimestamp(timestamp);
    }
    const bool compact = outgoing && !hasTool && !presentation_.quote && !hasPermission && !message.hasImage &&
                         !message.hasFile && !message.hasVideo && !message.hasVoice;
    const bool expanded = hasTool || hasPermission ||
                          (!message.hasImage && !message.hasFile && !message.hasVideo && !message.hasVoice &&
                           (!outgoing || message.text.size() >= 50 || message.text.contains(QLatin1Char('\n'))));
    bubble_->setProperty("compactTextBubble", compact);
    bubble_->setProperty("expandedTextBubble", expanded);
    const int vertical = UiZoom::s(8);
    const int optical =
        compact
            ? qMin(vertical, qRound(UiZoom::textPixels(UiZoom::TextRole::Body) * TypographyTokens::kLineGapRatio / 2))
            : 0;
    column->setContentsMargins(bubble_->property("fullWidthBody").toBool() ? 0 : UiZoom::s(14), vertical + optical,
                               UiZoom::s(14), vertical - optical);
    // A late permission target expires old menu/decision leases, but does not
    // represent leaving this media owner or pause its existing audio.
    bindActions(actions_);
    setAvailableWidth(presentation_.availableWidth);
    updateGeometry();
}
