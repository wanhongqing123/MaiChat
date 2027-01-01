#pragma once

#include <QImage>
#include <QJsonObject>
#include <QWidget>
#include <QStringList>
#include <functional>
#include <optional>

#include "model/RemoteIMMessage.h"
#include "ui/ConversationToolPresentation.h"

class QHBoxLayout;
class MarkdownLabel;
class MarkdownView;
class AgentToolGroupWidget;
class QLabel;
class QPushButton;
class QTimer;
class QHideEvent;
class VoiceMessageButton;

// Canonical IM message row. Local/remote Creator adapters supply the same DTO
// and callbacks; the renderer knows no SDK, Core, session controller or storage.
// All methods run on the GUI thread. Prepare tool JSON/DTOs on source workers;
// media decoding uses MessageImageLoader. Width must be set before first paint.
class ConversationMessageView final : public QWidget {
public:
    // Timeline hosts share the ordinary IM inset, including UI zoom.
    static int timelineHorizontalInset();
    // Adapters may only consume a text part if the row will render it.
    static bool acceptsAttachmentCaption(const QString& text);
    enum class ApprovalState { Available, Sending, Sent, Resolved, AutoDeclined };
    enum class AttachmentState { Pending, Ready, Failed };
    struct Quote {
        QString targetId;  // Opaque source target: a real Core message ID or real SDK quote ID.
        QString sender;
        QString digest;
    };
    enum class PermissionChoiceKind { Approve, Remember, Reject };
    struct PermissionChoice {
        PermissionChoiceKind kind = PermissionChoiceKind::Reject;
        QString key;  // The source's actual decision key; the view never parses a wire enum.
        QString title;
    };
    struct Permission {
        QString targetId;
        QList<PermissionChoice> choices;
        ApprovalState state = ApprovalState::Available;
        QString description;
    };
    struct PermissionDecision {
        QString targetId;
        QString choiceKey;
    };
    struct Presentation {
        // message.id identifies the stable fragment; actions target logicalMessageId.
        // Adapters project these values without sending/persisting another IM message.
        RemoteIMMessage message;
        // The transport-specific quote/approval members of message are ignored.
        // Source adapters fill the ordinary values below with real source IDs.
        QString logicalMessageId;
        QString timestamp;
        std::shared_ptr<const RemoteIMToolCardPresentation> toolCard;
        std::optional<ConversationToolPresentation> tool;
        QVector<ConversationToolPresentation> toolRun;
        std::optional<Quote> quote;
        std::optional<Permission> permission;
        std::optional<AttachmentState> attachmentState;
        bool toolExpanded = false;
        int availableWidth = 0;
        // Original pixels shared with the composer until the provisional row retires.
        QImage localImagePreview;
    };
    // Source workers prepare authorized local paths in source order. This is
    // an ordinary playback value, with no SDK IDs, tokens or download logic.
    struct VideoPlayback {
        RemoteIMVideoAttachment attachment;
        QStringList playlist;
        qint64 startPositionUs = 0;
    };
    using VideoPlaybackCompletion = std::function<void(VideoPlayback, const QString& error)>;
    struct Actions {
        // Retained pages may still exist after a source owner changes. Hosts
        // must revalidate their session/account generation when invoking actions.
        std::function<bool()> isCurrent;
        std::function<void()> reply;
        std::function<void()> forward;
        std::function<void()> recall;
        std::function<void(const QString&, QWidget*)> previewImage;
        std::function<void(const VideoPlayback&)> previewVideo;
        // Completion returns on GUI. The row rechecks its captured source and
        // attachment lease; leaving/rebinding cannot open a late old playlist.
        std::function<void(VideoPlaybackCompletion)> prepareVideoPlayback;
        std::function<void(const RemoteIMFileAttachment&)> previewFile;
        std::function<void(const RemoteIMFileAttachment&)> saveFile;
        std::function<void(const QString&)> openQuote;
        std::function<void(const PermissionDecision&)> decidePermission;
        std::function<void(bool)> toolExpansionChanged;
        std::function<void(const QString& partId, bool)> toolMemberExpansionChanged;
        std::function<void(const ConversationToolFieldRequest&)> loadToolField;
        std::function<void()> retryAttachment;
    };
    // Ordinary host action injection, never a content/widget factory. Source
    // preparation owns any bounded Core read/download and completes on GUI.
    // The host retains a row actionLease through preparation and contact picking.
    using ForwardPreparer = std::function<void(std::function<void(RemoteIMMessage, const QString&)>)>;
    using HostBinder = std::function<void(ConversationMessageView*, Actions, ForwardPreparer)>;
    explicit ConversationMessageView(Presentation presentation, Actions actions, QWidget* parent = nullptr);
    const QString& logicalMessageId() const;
    // Read the visible caption at action time, after any streaming updates.
    QString quoteText() const {
        const auto& message = presentation_.message;
        if (message.hasImage && message.text.trimmed().isEmpty()) return QStringLiteral("[图片]");
        return message.text;
    }
    const QImage& localImagePreview() const { return presentation_.localImagePreview; }
    // Same stable row/part: update streaming text without rebuilding attachments,
    // quote/menu identities or the enclosing scroll container.
    void updateText(const QString& source);
    // Update the existing disclosure/detail widgets, keeping their expansion
    // and widget identities. No tool is executed from this projection.
    void updateToolCard(std::shared_ptr<const RemoteIMToolCardPresentation> card);
    void updateToolPresentation(const ConversationToolPresentation& tool);
    bool updateToolRun(const QVector<ConversationToolPresentation>& tools);
    QStringList toolPartIds() const;
    void setAvailableWidth(int width);
    // Reveal the ordinary IM failure badge without replacing a provisional row.
    void markDeliveryFailed();
    // Only plain incoming IM text is eligible. The stable outer row keeps
    // its measured slot, message ID, divider, and source-owned actions.
    bool parkTextBody(QWidget* pool);
    void restoreTextBody(QWidget* pool);
    bool hasParkedText() const { return plainTextLayout_ && !text_; }
    // Rebind retained A→B→A pages without rebuilding content. Leases previously
    // copied by menus/deferred work permanently expire, even if the same source
    // identity becomes current again. New interactions use the new binding.
    // Call on activation/binding changes, not on every streamed content delta.
    void updateActions(Actions actions);
    std::function<bool()> actionLease() const;
    void setTimestamp(const QString& timestamp);
    // One line/inset implementation for IM and both Creator adapters. A
    // logical source message may have several rows; only its first is divided.
    void setDividerVisible(bool visible, int topInset);
    // Only the first rendered member receives the summary. The host owns
    // scrolling and uses the return value to include or omit this whole row.
    bool presentToolGroup(AgentToolGroupWidget* summary, int count, bool expanded);
    static void bindTimelineDividers(MarkdownView& view);
    void setPermissionState(ApprovalState state);
    // Live requests may arrive after the tool/body row. Attach, replace or remove
    // only the ordinary permission region; real target/choice changes expire old
    // action leases without rebuilding any content/quote/time/media widgets.
    void updatePermission(std::optional<Permission> permission);
    // Same source fragment and attachment kind only. The host owns authenticated
    // download, local-path authorization and owner fencing; no tokens/URLs or
    // download work enter this component. Children/time/actions stay in place.
    bool updateAttachment(const RemoteIMMessage& value, AttachmentState state);
    static void applyBubbleWidth(QWidget* bubble, int availableWidth, bool expanded);
    // Retained pages keep position, never audible playback or implicit resume.
    void pauseMedia();

protected:
    void hideEvent(QHideEvent* event) override;

private:
    bool isCurrent() const;
    enum class MediaKind { Image, Voice, Video, File };
    void showMediaMenu(QWidget* source, const QPoint& position, MediaKind kind);
    QWidget* createQuoteBlock(QWidget* parent);
    void rebuildPermissionControls();
    void refreshAttachment();
    void refreshVoicePlayback();
    void updateVoiceTime();
    void bindActions(Actions actions);
    bool activateAttachment();
    std::function<bool()> attachmentLease() const;
    void beginReplyTo(const RemoteIMMessage&);
    void openForwardDialog(const RemoteIMMessage&);
    void openImagePreview(const QString& path, QWidget* source);
    void openVideoPreview(const RemoteIMVideoAttachment& attachment);
    void openFilePreview(const RemoteIMFileAttachment& attachment);
    void saveFileAttachmentToLocal(const RemoteIMFileAttachment& attachment);
    Presentation presentation_;
    Actions actions_;
    QWidget* bubble_ = nullptr;
    QHBoxLayout* bubbleRow_ = nullptr;
    MarkdownLabel* text_ = nullptr;
    QHBoxLayout* plainTextLayout_ = nullptr;
    QWidget* permissionHost_ = nullptr;
    QLabel* time_ = nullptr;
    bool inlineTimestamp_ = false;
    quint64 actionsEpoch_ = 1;
    quint64 attachmentEpoch_ = 1;
    AttachmentState attachmentState_ = AttachmentState::Pending;
    QLabel* image_ = nullptr;
    VoiceMessageButton* voice_ = nullptr;
    QLabel* voiceTime_ = nullptr;
    QTimer* voiceOwnerTimer_ = nullptr;
    bool videoPreparationPending_ = false;
    QPushButton* video_ = nullptr;
    QPushButton* file_ = nullptr;
    QLabel* videoMetadata_ = nullptr;
    std::function<void()> refreshVideoFrame_;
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
