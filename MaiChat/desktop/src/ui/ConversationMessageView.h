#pragma once

#include <QJsonObject>
#include <QWidget>
#include <functional>

#include "model/RemoteIMMessage.h"

class MarkdownLabel;

// Canonical IM message row. Local/remote Creator adapters supply the same DTO
// and callbacks; the renderer knows no SDK, Core, session controller or storage.
// All methods run on the GUI thread. Prepare tool JSON/DTOs on source workers;
// media decoding uses MessageImageLoader. Width must be set before first paint.
class ConversationMessageView final : public QWidget {
public:
    enum class ApprovalState { Available, Sending, Sent, Resolved, AutoDeclined };
    struct Presentation {
        // message.id identifies the stable fragment; actions target logicalMessageId.
        // Adapters project these values without sending/persisting another IM message.
        RemoteIMMessage message;
        QString logicalMessageId;
        QString timestamp;
        QJsonObject toolCard;
        ApprovalState approval = ApprovalState::Available;
        bool toolExpanded = false;
        int availableWidth = 0;
    };
    struct Actions {
        // Retained pages may still exist after a source owner changes. Hosts
        // must revalidate their session/account generation when invoking actions.
        std::function<bool()> isCurrent;
        std::function<void()> reply;
        std::function<void()> forward;
        std::function<void(const QString&, QWidget*)> previewImage;
        std::function<void(const RemoteIMVideoAttachment&)> previewVideo;
        std::function<void(const RemoteIMFileAttachment&)> previewFile;
        std::function<void(const RemoteIMFileAttachment&)> saveFile;
        std::function<void(const QString&)> openQuote;
        std::function<void(RemoteIMApprovalAction)> approve;
        std::function<void(bool)> toolExpansionChanged;
    };
    explicit ConversationMessageView(Presentation presentation, Actions actions, QWidget* parent = nullptr);
    const QString& logicalMessageId() const;
    // Same stable row/part: update streaming text without rebuilding attachments,
    // quote/menu identities or the enclosing scroll container.
    void updateText(const QString& source);
    // Update the existing disclosure/detail widgets, keeping their expansion
    // and widget identities. No tool is executed from this projection.
    void updateToolCard(const QJsonObject& card);
    void setAvailableWidth(int width);
    static void applyBubbleWidth(QWidget* bubble, int availableWidth, bool expanded);

private:
    bool isCurrent() const;
    enum class MediaKind { Image, Voice, Video, File };
    void showMediaMenu(QWidget* source, const QPoint& position, MediaKind kind);
    QWidget* createQuoteBlock(const RemoteIMMessage& message, QWidget* parent);
    void beginReplyTo(const RemoteIMMessage&);
    void openForwardDialog(const RemoteIMMessage&);
    void openImagePreview(const QString& path, QWidget* source);
    void openVideoPreview(const RemoteIMVideoAttachment& attachment);
    void openFilePreview(const RemoteIMFileAttachment& attachment);
    void saveFileAttachmentToLocal(const RemoteIMFileAttachment& attachment);
    Presentation presentation_;
    Actions actions_;
    QWidget* bubble_ = nullptr;
    MarkdownLabel* text_ = nullptr;
};

// Classification is shared with host preview routing; it performs no I/O.
namespace ConversationMessageFile {
bool isHtmlFile(const RemoteIMFileAttachment& attachment);
bool isGitDiffFile(const RemoteIMFileAttachment& attachment);
bool isMarkdownFile(const RemoteIMFileAttachment& attachment);
bool isPdfFile(const RemoteIMFileAttachment& attachment);
bool isVideoFile(const RemoteIMFileAttachment& attachment);
bool isPreviewableDocument(const RemoteIMFileAttachment& attachment);
QString fileSizeText(qint64 bytes);
}  // namespace ConversationMessageFile
