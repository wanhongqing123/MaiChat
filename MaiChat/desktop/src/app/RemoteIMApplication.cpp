// 文件作用：桌面端应用启动和窗口装配；RemoteIMApplication 负责应用生命周期和全局服务装配，本文件给出其实现。
// 主要入口：selfProfile、createContactGroup、renameContactGroup、deleteContactGroup。
// 直接依赖：app/VideoCoverImage.h、im/VideoFileMetadata.h、remote/RemoteDesktopSignal.h；实现与这些接口协作。
#include "model/ConversationAttachment.h"
#include "app/RemoteIMApplication.h"
#include "im/ConversationSender.h"
#include "im/DesktopIMClient.h"
#include "im/IMModelConversion.h"
#include "MaiRemoteToolEvents.h"
#include "ui/DesktopRasterImage.h"

#include <QSet>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTimer>
#include <QThreadPool>
#include <QUuid>
#include <QVariant>
#include <memory>

#include <QDir>
#include <QBuffer>
#include <QColorSpace>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QPainter>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>
#include <stdexcept>
#include <utility>
#include <algorithm>
#include <limits>

#include "app/VideoCoverImage.h"
#include "im/VideoFileMetadata.h"
#include "remote/RemoteDesktopSignal.h"
#include "MaiAvatarClient.h"
#include "MaiSystemProxy.h"
#include "model/ContactGroups.h"

namespace {

constexpr int kMachineVideoPreparationBudgetMs = 5000;

QString toolAccountScope(quint64 sdkAppId, const QString& owner) {
    return QString::fromUtf8(QJsonDocument(QJsonArray{QString::number(sdkAppId), owner})
        .toJson(QJsonDocument::Compact));
}

std::atomic<int>& machineVideoPreparationAdmissions() {
    static auto* count = new std::atomic<int>(0);
    return *count;
}

QThreadPool* machineVideoPreparationPool() {
    // Process-lifetime bounded service; QObject/window destruction must never
    // join a native shell thumbnail call. Jobs own values/cancel/deadline only.
    static QThreadPool* pool = [] {
        auto* value = new QThreadPool;
        value->setMaxThreadCount(2);
        value->setObjectName(QStringLiteral("sessionImVideoPreparationPool"));
        QCoreApplication::instance()->setProperty("sessionImVideoPreparationPool", QVariant::fromValue<QObject*>(value));
        return value;
    }();
    return pool;
}

struct MachineVideoOutcome {
    RemoteIMVideoPayload payload;
    QString error;
};

MachineVideoOutcome prepareMachineVideo(const QString& path, const QString& coverDirectory,
                                        const std::shared_ptr<std::atomic<bool>>& canceled,
                                        const QDeadlineTimer& deadline) {
    MachineVideoOutcome result;
    if (canceled->load() || deadline.hasExpired()) return result;
    const QFileInfo file(path);
    if (!file.isFile() || !file.isReadable() || file.size() <= 0 || file.size() > 1024ll * 1024 * 1024 ||
        !isSupportedVideoFile(path)) {
        result.error = QStringLiteral("当前 IM 无法发送这种会话视频格式或大小");
        return result;
    }
    VideoFileMetadata metadata = readVideoFileMetadata(path);
    if (metadata.durationSeconds <= 0) metadata.durationSeconds = 1;
    if (canceled->load() || deadline.hasExpired()) return result;
    const VideoCoverImage cover = createVideoCoverImage(path, metadata, coverDirectory);
    if (canceled->load() || deadline.hasExpired()) return result;
    if (!cover.valid) { result.error = QStringLiteral("视频封面生成失败，无法发送会话视频"); return result; }
    result.payload.videoPath = file.absoluteFilePath();
    result.payload.videoType = metadata.containerType;
    result.payload.videoSizeBytes = file.size();
    result.payload.durationSeconds = metadata.durationSeconds;
    result.payload.coverPath = cover.path;
    result.payload.coverType = cover.type;
    result.payload.coverSizeBytes = cover.sizeBytes;
    result.payload.coverWidth = cover.width;
    result.payload.coverHeight = cover.height;
    return result;
}

struct AvatarUploadOutcome {
    QString url;
    QString error;
};

struct AvatarProxy {
    std::string url;
};

// 只适配系统代理；共享上传核心在工作线程逐跳调用，失败时拒绝请求，不隐式直连。
int resolveAvatarProxy(const char* location, void* context, MaiDownloadProxy* result) {
    if (!location || !context || !result) return 0;
    auto* storage = static_cast<AvatarProxy*>(context);
    const auto proxy = maiSystemProxyForUrl(location);
    if (proxy.mode != MaiSystemProxyMode::Direct && proxy.mode != MaiSystemProxyMode::Http &&
        proxy.mode != MaiSystemProxyMode::Socks5)
        return 0;
    storage->url = proxy.url;
    result->url_utf8 = storage->url.c_str();
    // curl 从 URL 解码代理凭据；空指针避免覆盖 URL 内已有凭据。
    result->username_utf8 = nullptr;
    result->password_utf8 = nullptr;
    return 1;
}

AvatarUploadOutcome uploadAvatar(const QString& path, const RemoteIMApplication::AvatarAccess& access,
                                 const QByteArray& caPem, const std::shared_ptr<MaiAvatarCancel>& canceled) {
    const QByteArray bytes = RemoteIMApplication::prepareAvatarJpeg(path);
    if (bytes.isEmpty()) return {{}, QStringLiteral("invalid_image")};
    const QByteArray base = access.mediaBaseUrl.toUtf8();
    const QByteArray token = access.accountToken.toUtf8();
    const QByteArray account = access.accountId.toUtf8();
    MaiAvatarOptions options{};
    options.media_base_url_utf8 = base.constData();
    options.account_token_utf8 = token.constData();
    options.account_id_utf8 = account.constData();
    options.ca_pem = caPem.isEmpty() ? nullptr : caPem.constData();
    options.ca_pem_length = static_cast<size_t>(caPem.size());
    options.connect_timeout_ms = 10000;
    options.transfer_timeout_ms = 60000;
    AvatarProxy proxy;
    options.proxy_resolver = resolveAvatarProxy;
    options.proxy_context = &proxy;
    MaiAvatarResult response{};
    mai_avatar_upload(&options, reinterpret_cast<const unsigned char *>(bytes.constData()),
                      static_cast<size_t>(bytes.size()), "image/jpeg", canceled.get(), &response);
    AvatarUploadOutcome result;
    if (response.status == MAI_AVATAR_OK && response.avatar_url_utf8)
        result.url = QString::fromUtf8(response.avatar_url_utf8);
    else
        result.error = response.status == MAI_AVATAR_CANCELED ? QStringLiteral("canceled")
                                                              : QStringLiteral("upload_failed");
    mai_avatar_result_free(&response);
    return result;
}

// 列表预览、后台预读和实际展示窗口互相独立。分页始终使用原始数据库游标。
constexpr int kConversationPreviewSize = 1;
constexpr int kMessagesPageSize = 40;
constexpr int kGroupPageSize = 20;
constexpr int kPreparationSize = 150;
constexpr int kRecentHistoryLimit = 4;
constexpr quint64 kPreparationBytes = 8 * 1024 * 1024;

bool groupMessageLess(const RemoteIMGroupMessage& lhs, const RemoteIMGroupMessage& rhs) {
    if (lhs.createdAtMillis != rhs.createdAtMillis) return lhs.createdAtMillis < rhs.createdAtMillis;
    const bool leftHasSequence = lhs.sequence > 0;
    const bool rightHasSequence = rhs.sequence > 0;
    if (leftHasSequence != rightHasSequence) return !leftHasSequence;
    if (lhs.sequence != rhs.sequence) return lhs.sequence < rhs.sequence;
    return lhs.id < rhs.id;
}

QString peerOf(const RemoteIMMessage& message) {
    return message.direction == RemoteIMMessageDirection::Outgoing ? message.toUserId : message.fromUserId;
}

QString forwardedCaption(const RemoteIMMessage& message) {
    const QString text = message.text.trimmed();
    if (text.startsWith(QStringLiteral("[图片消息]"))
            || text.startsWith(QStringLiteral("[文件消息]"))
            || text.startsWith(QStringLiteral("[视频消息]"))
            || text.startsWith(QStringLiteral("[语音消息]"))) {
        return QString();
    }
    return text;
}

}  // namespace

QByteArray RemoteIMApplication::prepareAvatarJpeg(const QString &path) {
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly) || source.size() <= 0 ||
        source.size() > 20LL * 1024 * 1024)
        return {};
    QByteArray input = source.read(20LL * 1024 * 1024 + 1);
    if (input.isEmpty() || input.size() > 20LL * 1024 * 1024) return {};
    // Keep the avatar's original 100MP source policy; thumbnail dimensions
    // constrain output only and do not silently inherit the generic 64MP default.
    MaiImageReadOptions options{};
    options.max_encoded_bytes = 20LL * 1024 * 1024;
    options.max_source_pixels = 100LL * 1000 * 1000;
    options.max_output_width = options.max_output_height = 2048;
    QImage decoded = desktopReadRasterBytes(input, options).image;
    if (decoded.isNull()) return {};
    if (decoded.colorSpace().isValid()) decoded.convertToColorSpace(QColorSpace::SRgb);
    QImage image(QSize(512, 512), QImage::Format_RGB32);
    image.setColorSpace(QColorSpace::SRgb);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        // 先裁切再缩放，极宽/极高图片也不会产生庞大的中间放大图。
        const int side = qMin(decoded.width(), decoded.height());
        const QRect crop((decoded.width() - side) / 2, (decoded.height() - side) / 2, side, side);
        painter.drawImage(image.rect(), decoded, crop);
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPEG", 88) || bytes.isEmpty() ||
        bytes.size() > 2000000)
        return {};
    return bytes;
}

// The same reducer is accessed only by the existing single persistence lane.
// Accepted jobs retain it independently of the QObject/UI lifetime.
class RemoteIMToolPersistenceState {
public:
    MaiRemoteToolEvents reducer;
    QString scope;
    std::shared_ptr<std::atomic_bool> needsRestore = std::make_shared<std::atomic_bool>(true);
};

struct RemoteIMToolWorkResult {
    struct Update { RemoteIMMessage message; QString peer; bool live = false; bool inserted = false; };
    QList<Update> updates;
};

namespace {
LocalMessagePersistenceResult persistRemoteToolCard(RemoteIMToolPersistenceState& state, LocalMessageDatabase* writer,
    const QString& scope, const RemoteIMMessage& source, const MaiRemoteToolEvents::Result& merged,
    bool live, RemoteIMToolWorkResult& result) {
    if (!merged.cardJson || merged.cardKey.empty())
        return {false, false, QStringLiteral("tool_card_missing")};
    RemoteIMMessage card;
    card.id = QString::fromStdString(merged.cardKey);
    card.fromUserId = source.fromUserId;
    card.toUserId = source.toUserId;
    card.direction = source.direction;
    card.status = RemoteIMMessageStatus::Received;
    card.origin = RemoteIMMessageOrigin::Machine;
    card.hasToolCard = true;
    card.toolCardJson = QString::fromStdString(*merged.cardJson);
    card.toolCardPresentation = prepareRemoteIMToolCardPresentation(card.toolCardJson);
    if (!card.toolCardPresentation) return {false, false, QStringLiteral("tool_card_invalid_presentation")};
    const auto& data = card.toolCardPresentation->card;
    card.text = QStringLiteral("[工具] ") + data.value(QStringLiteral("title")).toString();
    card.createdAtMillis = source.createdAtMillis > 0 ? source.createdAtMillis :
        static_cast<qint64>(data.value(QStringLiteral("createdAtMs")).toDouble());
    const QString peer = peerOf(source);
    const auto frame = QJsonDocument::fromJson(source.toolFrameJson.toUtf8()).object();
    // Confirm the contact before the canonical transaction can remove its raw
    // transfer. A contact failure must retain those committed fragments so the
    // next restore/replay can still produce a visible card.
    if (writer && !writer->upsertContact({peer, peer})) {
        state.needsRestore->store(true);
        return {false, false, QStringLiteral("tool_contact_persistence_failed")};
    }
    const auto receipt = writer ? writer->upsertToolCard(scope, peer,
        frame.value(QStringLiteral("transferId")).toString(), card) :
        LocalMessagePersistenceResult{true, merged.isNewCard, {}};
    if (!receipt.ok || !receipt.applied) {
        state.needsRestore->store(true);
        return receipt;
    }
    result.updates.append({card, peer, live, receipt.inserted});
    return receipt;
}

LocalMessagePersistenceResult restoreRemoteToolState(RemoteIMToolPersistenceState& state, LocalMessageDatabase* writer,
    const QString& scope, const QString& owner, RemoteIMToolWorkResult& result) {
    if (state.scope == scope && !state.needsRestore->load()) return {true, false, {}};
    state.reducer.clear();
    state.scope.clear();
    state.needsRestore->store(true);
    if (writer) {
        const auto rows = writer->loadToolRestore(scope);
        if (!rows.ok) return {false, false, rows.error};
        for (const auto& message : rows.cards) {
            const auto restored = state.reducer.restoreCard(scope.toStdString(), peerOf(message).toStdString(),
                                                            message.toolCardJson.toStdString());
            if (restored.status == MaiRemoteToolEvents::Status::Invalid ||
                restored.status == MaiRemoteToolEvents::Status::LimitExceeded)
                return {false, false, QStringLiteral("tool_card_restore_invalid")};
        }
        for (const auto& message : rows.frames) {
            if (message.toUserId != owner || message.fromUserId == owner) continue;
            const auto merged = state.reducer.processFrame(scope.toStdString(), peerOf(message).toStdString(),
                message.toolFrameJson.toStdString(), QDateTime::currentMSecsSinceEpoch());
            if (merged.status == MaiRemoteToolEvents::Status::Updated && merged.cardJson) {
                const auto saved = persistRemoteToolCard(state, writer, scope, message, merged, false, result);
                if (!saved.ok || !saved.applied) return saved;
            }
        }
    }
    state.scope = scope;
    state.needsRestore->store(false);
    return {true, false, {}};
}
} // namespace

RemoteIMContact RemoteIMApplication::selfProfile() const {
    if (selfProfile_.userId == state_.ownerUserId()) return selfProfile_;
    return RemoteIMContact{state_.ownerUserId(), state_.ownerUserId()};
}

RemoteIMApplication::RemoteIMApplication(QString ownerUserId,
                                         std::unique_ptr<RemoteIMClient> client,
                                         std::unique_ptr<LocalMessageDatabase> database,
                                         QObject* parent, DesktopIMBindings bindings)
    : QObject(parent), state_(std::move(ownerUserId)), client_(std::move(client)), database_(std::move(database)),
      toolPersistence_(std::make_shared<RemoteIMToolPersistenceState>()) {
    if (!client_) {
        throw std::invalid_argument("RemoteIMClient is required");
    }
    client_->setParent(this);
    // The host supplies lifecycle and persistence, never a provider name.
    nativeChat_ = bool(bindings.post);
    nativePost_ = bindings.post;
    DesktopIMSink sink;
    sink.generation = [this] { return connectionGeneration_; };
    sink.ready = [this] { return connectionReady(); };
    sink.hasStore = [this] { return bool(database_); };
    sink.owner = [this] { return state_.ownerUserId(); };
    sink.incoming = [this](const RemoteIMMessage& row, DesktopIMSink::Commit done) {
        ingestMessages({row}, true, {}, std::move(done));
    };
    sink.group = [this](const RemoteIMGroupMessage& row, DesktopIMSink::Commit done) {
        if (std::none_of(groups_.cbegin(), groups_.cend(), [&](const auto& g) { return g.groupId == row.groupId; })) {
            refreshGroups();
            return done(false);
        }
        ingestGroupMessages({row}, true, std::move(done));
    };
    sink.custom = [this](const QString& peer, const QByteArray& data, DesktopIMSink::Commit done) {
        if (!connectionReady() || !customReceiver_ || !isAcceptedFriend(peer)) return done(false);
        customReceiver_(peer, data, std::move(done));
    };
    sink.recall = [this](const QString& id,const QString& group, DesktopIMSink::Commit done) {
        applyRecall(id,group,std::move(done));
    };
    sink.directory = [this](const QList<RemoteIMGroup>& groups) {
        for (const auto& group : groups) mergeGroup(group);
        emit groupsChanged();
    };
    sink.unread = [this](const QString& groupId, int count) {
        if (selectedGroupId_ == groupId) return;
        groupUnreadFromConversation_.insert(groupId);
        groupUnreadCounts_[groupId] = qMax(0, count);
        emit groupsChanged();
    };
    im_ = std::make_unique<DesktopIMClient>(*client_, std::move(bindings), std::move(sink), events_);
    connect(this, &QObject::destroyed, [generation = messageQueryGeneration_] {
        generation->fetch_add(1);
    });
    messageQueryPool_ = new QThreadPool(this);
    messageQueryPool_->setMaxThreadCount(2);
    messagePersistencePool_ = new QThreadPool(this);
    messagePersistencePool_->setObjectName(QStringLiteral("messagePersistencePool"));
    messagePersistencePool_->setMaxThreadCount(1);
    // Accepting on the other device changes the account record before TIM
    // necessarily reports it. Background checks must not rebuild unchanged UI.
    auto* friendRefresh = new QTimer(this);
    friendRefresh->setObjectName("acceptedFriendRefresh");
    friendRefresh->setInterval(30000);
    connect(this, &RemoteIMApplication::connectionChanged, friendRefresh, [friendRefresh](bool connected) {
        if (connected) friendRefresh->start();
        else friendRefresh->stop();
    });
    connect(friendRefresh, &QTimer::timeout, this, [this] {
        if (connectionReady() && accountFriendOperations_.list) refreshFriendList(true);
    });
    typingHeartbeat_ = new QTimer(this);
    typingHeartbeat_->setInterval(3000);
    typingIdle_ = new QTimer(this);
    typingIdle_->setSingleShot(true);
    typingIdle_->setInterval(4000);
    connect(typingIdle_, &QTimer::timeout, this, [this] { setHumanTypingActive(false); });
    connect(typingHeartbeat_, &QTimer::timeout, this, [this] {
        if (typingPeerId_.isEmpty() || typingActivityId_.isEmpty()) return;
        client_->sendActivity(typingPeerId_,
                              RemoteIMActivitySignal{typingActivityId_,
                                                     RemoteIMActivityKind::HumanTyping,
                                                     true, 12000, ++typingSequence_}, {});
    });
    bindClientSignals();
    // Defer capture until account providers and the window are installed. The
    // original database was prepared before handoff; SELECT/open/decoding use
    // only the independent reader on the existing bounded history pool.
    if (database_) QTimer::singleShot(0, this, &RemoteIMApplication::requestLocalMetadata);
}

void RemoteIMApplication::requestLocalMetadata() {
    if (!database_) return;
    if (localMetadataInFlight_) {
        localMetadataRefreshPending_ = true;
        localMetadataRefreshQuery_ = messageQueryGeneration_->load();
        localMetadataRefreshConnection_ = connectionGeneration_;
        return;
    }
    localMetadataInFlight_ = true;
    const auto generation = connectionGeneration_;
    const auto query = messageQueryGeneration_->load();
    const auto profile = currentAccountProfile();
    const auto peerEpochs = historyPeerEpochs_;
    const auto groupEpochs = groupHistoryEpochs_;
    const QString scope = database_->toolScope();
    auto source = database_;
    auto* watcher = new QFutureWatcher<LocalMessageStartupRows>(this);
    connect(watcher, &QFutureWatcher<LocalMessageStartupRows>::finished, this,
        [this, watcher, generation, query, profile, peerEpochs, groupEpochs] {
            const auto rows = watcher->result();
            watcher->deleteLater();
            localMetadataInFlight_ = false;
            const auto current = currentAccountProfile();
            const bool valid = generation == connectionGeneration_ && query == messageQueryGeneration_->load() &&
                current.loggedIn == profile.loggedIn && current.accountId == profile.accountId &&
                current.imUserId == profile.imUserId;
            const bool repeat = std::exchange(localMetadataRefreshPending_, false) &&
                localMetadataRefreshQuery_ == messageQueryGeneration_->load() &&
                localMetadataRefreshConnection_ == connectionGeneration_;
            const auto repeatQuery = localMetadataRefreshQuery_;
            const auto repeatConnection = localMetadataRefreshConnection_;
            const QPointer<RemoteIMApplication> self(this);
            if (valid && rows.errorCode.isEmpty()) {
                QStringList contactGroups = state_.contactGroups();
                for (const auto& name : rows.contactGroups)
                    if (!contactGroupEdits_.contains(name) && !contactGroups.contains(name)) contactGroups.append(name);
                state_.setContactGroups(contactGroups);
                QSet<QString> knownContacts;
                for (const auto& contact : state_.contacts()) knownContacts.insert(contact.userId);
                for (const auto& contact : rows.contacts) {
                    if (deletedContactIds_.contains(contact.userId)) continue;
                    // SDK/account profile data arriving during preparation wins.
                    if (!knownContacts.contains(contact.userId)) state_.upsertContact(contact);
                    if (!contactGroupPeerEdits_.contains(contact.userId))
                        state_.setContactGroup(contact.userId, contact.groupName);
                }
                QList<RemoteIMMessage> previews;
                for (const auto& message : rows.previews) {
                    const QString peer = peerOf(message);
                    if (historyPeerEpochs_.value(peer) != peerEpochs.value(peer) ||
                        recentHistoryLoadedPeers_.contains(peer) || pendingPrivateDeliveries_.contains(message.id)) continue;
                    bool exists = false;
                    state_.forEachMessageWith(peer, [&](const auto& old) { if (old.id == message.id) exists = true; });
                    if (!exists) previews.append(message);
                }
                state_.appendDatabaseHistoryPage(previews);
                for (auto it = rows.hasEarlier.cbegin(); it != rows.hasEarlier.cend(); ++it)
                    if (historyPeerEpochs_.value(it.key()) == peerEpochs.value(it.key()) &&
                        !recentHistoryLoadedPeers_.contains(it.key())) hasEarlierMessages_[it.key()] = it.value();
                for (const auto& group : rows.groups) {
                    if (groupHistoryEpochs_.value(group.groupId) != groupEpochs.value(group.groupId) ||
                        (joinedGroupIdsReady_ && !joinedGroupIds_.contains(group.groupId) && !group.pendingActivation))
                        continue;
                    if (std::none_of(groups_.cbegin(), groups_.cend(), [&](const auto& old) {
                            return old.groupId == group.groupId;
                        })) groups_.append(group);
                }
                localMetadataReady_ = true;
                emit stateChanged();
                if (!self || generation != connectionGeneration_ || query != messageQueryGeneration_->load()) return;
                emit groupsChanged();
                if (!self || generation != connectionGeneration_ || query != messageQueryGeneration_->load()) return;
                if (!selectedGroupId_.isEmpty()) loadRecentGroupHistory(selectedGroupId_);
                for (const auto& group : rows.groups)
                    if (groupHistoryEpochs_.value(group.groupId) == groupEpochs.value(group.groupId) &&
                        (!joinedGroupIdsReady_ || joinedGroupIds_.contains(group.groupId) || group.pendingActivation))
                        scheduleGroupPreparation(group.groupId);
                for (const auto& group : groups_) scheduleGroupPreparation(group.groupId);
                if (!state_.selectedPeerId().isEmpty()) loadRecentPeerHistory(state_.selectedPeerId());
                scheduleRecentPeerPreparation();
            } else if (valid) {
                emit errorMessage(QStringLiteral("本地聊天列表未能加载，请检查文件访问权限后重试。"));
                if (!self) return;
            }
            if (repeat && !disconnecting_) QTimer::singleShot(0, this, [this, repeatQuery, repeatConnection] {
                if (repeatQuery == messageQueryGeneration_->load() && repeatConnection == connectionGeneration_)
                    requestLocalMetadata();
            });
        });
    // A clear/contact change may have been accepted before the deferred startup
    // request. Reading after this shared ordered barrier avoids restoring its
    // pre-commit rows under a newly captured peer epoch.
    queuePersistence([](LocalMessageDatabase&) { return LocalMessagePersistenceResult{true, false, {}}; },
        [this, watcher, source = std::move(source), scope](const LocalMessagePersistenceResult&) {
            watcher->setFuture(QtConcurrent::run(messageQueryPool_, [source, scope] {
                auto reader = source->createSearchReader();
                if (!reader) {
                    LocalMessageStartupRows result;
                    result.errorCode = QStringLiteral("startup_metadata_unavailable");
                    return result;
                }
                return reader->startupRows(scope, kConversationPreviewSize, std::make_shared<std::atomic_bool>(false),
                                           QDeadlineTimer(5000));
            }));
        }, {});
}

struct RemoteIMApplication::MetadataReceipt {
    RemoteDiagnostics::AccountTag account;
    quint64 generation = 0;
    quint64 queryGeneration = 0;
    quint64 peerEpoch = 0;
    quint64 rawSequence = 0;
    quint64 rawGeneration = 0;
    bool persisted = false;
    bool enrichmentQueued = false;
    std::optional<RemoteIMMessage> ready;
    std::shared_ptr<std::atomic_bool> insertionClaim;
    QString id, sender, recipient;
};

struct RemoteIMApplication::IMHistoryFence {
    IMHistorySource source;
    quint64 sequence = 0;
    std::shared_ptr<std::atomic_bool> canceled;
    IMHistoryFenceCompletion completion;
    QPointer<QTimer> timer;
    QDeadlineTimer deadline{30000};
    bool done = false;
};

std::optional<RemoteIMApplication::IMHistorySource> RemoteIMApplication::imHistorySource(
    const QString& peer, QString* error) const {
    const auto account = client_->currentAccount();
    const auto reject = [error](const QString& value) -> std::optional<IMHistorySource> {
        if (error) *error = value;
        return std::nullopt;
    };
    if (!connectionReady() || !account.isValid() || account.ownerUserId != state_.ownerUserId() ||
        !acceptedFriendsReady() || peer.isEmpty() || peer == account.ownerUserId || !isAcceptedFriend(peer))
        return reject(QStringLiteral("当前账号或好友资料尚未准备好，不能导入历史。"));
    const QString path = database_ ? database_->historyDatabasePath() : QString();
    if (path.isEmpty()) return reject(QStringLiteral("当前账号的本地消息库不可用，无法完整导入聊天历史。"));
    if (error) error->clear();
    RemoteIMClient::LiveMetadataBoundary boundary;
    client_->withLiveMetadataBoundary([&](auto value) { boundary = value; });
    return IMHistorySource{path, account, connectionGeneration_, boundary.generation, messageQueryGeneration_->load()};
}

void RemoteIMApplication::awaitIMHistoryMetadataFence(const IMHistorySource& source,
    std::shared_ptr<std::atomic_bool> canceled, IMHistoryFenceCompletion completion) {
    auto fence = std::make_shared<IMHistoryFence>();
    fence->source = source;
    client_->withLiveMetadataBoundary([&](auto boundary) { fence->sequence = boundary.sequence; });
    fence->canceled = canceled ? std::move(canceled) : std::make_shared<std::atomic_bool>(false);
    fence->completion = std::move(completion);
    auto* timer = new QTimer(this);
    fence->timer = timer;
    timer->setObjectName(QStringLiteral("sessionImHistoryMetadataFence"));
    timer->setInterval(25);
    connect(timer, &QTimer::timeout, this, &RemoteIMApplication::drainIMHistoryFences);
    historyFences_.append(fence);
    timer->start();
    // Provisional routing is already published. Even an empty immediate fence
    // yields once so reentrant live metadata keeps its original binding epoch.
    QTimer::singleShot(0, this, &RemoteIMApplication::drainIMHistoryFences);
}

void RemoteIMApplication::drainIMHistoryFences() {
    const auto fences = historyFences_;
    QPointer<RemoteIMApplication> lifetime(this);
    for (const auto& fence : fences) {
        if (fence->done) continue;
        QString error;
        RemoteIMClient::LiveMetadataBoundary boundary;
        client_->withLiveMetadataBoundary([&](auto value) { boundary = value; });
        if (fence->canceled->load()) error = QStringLiteral("历史导入已取消。");
        else if (!connectionReady() || client_->currentAccount() != fence->source.account ||
            connectionGeneration_ != fence->source.connectionGeneration ||
            messageQueryGeneration_->load() != fence->source.queryGeneration ||
            boundary.generation != fence->source.rawGeneration || !database_ ||
            database_->historyDatabasePath() != fence->source.databasePath)
            error = QStringLiteral("账号或本地消息库已改变，历史导入已取消。");
        else if (!metadataPersistenceError_.isEmpty()) error = QStringLiteral("原始消息未能完整保存到本地，历史导入没有完成。");
        else if (fence->deadline.hasExpired()) error = QStringLiteral("等待原始消息保存超时，历史导入没有完成。");
        else if (metadataCompletedSequence_ < fence->sequence) continue;
        fence->done = true;
        if (fence->timer) { fence->timer->stop(); fence->timer->deleteLater(); }
        historyFences_.removeOne(fence);
        auto complete = std::move(fence->completion);
        if (complete) complete(error.isEmpty(), error);
        if (!lifetime) return;
    }
}

void RemoteIMApplication::announceIMMetadata(quint64 ingress, const RemoteIMMessage& message,
    quint64 rawSequence, quint64 rawGeneration) {
    const auto account = client_->currentAccount();
    const quint64 generation = connectionGeneration_;
    RemoteIMClient::LiveMetadataBoundary boundary;
    client_->withLiveMetadataBoundary([&](auto value) { boundary = value; });
    if (!connectionReady() || !account.isValid() || account.ownerUserId != state_.ownerUserId() ||
        message.toUserId != account.ownerUserId || message.direction != RemoteIMMessageDirection::Incoming ||
        message.fromUserId == account.ownerUserId || (rawGeneration && rawGeneration != boundary.generation) ||
        RemoteDesktopSignals::isSignalText(message.text) || message.hasToolFrame || message.hasToolCard) return;
    if (metadataReceipts_.contains(ingress)) return;
    auto metadata = std::make_shared<MetadataReceipt>();
    metadata->account = account;
    metadata->generation = generation;
    metadata->queryGeneration = messageQueryGeneration_->load();
    metadata->peerEpoch = historyPeerEpochs_.value(message.fromUserId);
    metadata->rawSequence = rawSequence;
    metadata->rawGeneration = boundary.generation;
    metadata->id = message.id;
    metadata->sender = message.fromUserId;
    metadata->recipient = message.toUserId;
    auto& claim = metadataInsertionClaims_[message.id];
    if (!claim) claim = std::make_shared<std::atomic_bool>(false);
    metadata->insertionClaim = claim;
    metadataReceipts_.insert(ingress, metadata);
    announcedMessageEpochs_.insert(message.id, {message.fromUserId, metadata->peerEpoch});
    if (rawSequence) ++pendingMetadataBatches_[rawSequence];
    const QPointer<RemoteIMApplication> lifetime(this);
    emit sessionImMessageAnnounced(ingress, message, rawSequence, rawGeneration);
    if (!lifetime || !connectionReady() || generation != connectionGeneration_ || client_->currentAccount() != account) return;
    const auto completed = [this, ingress, metadata](const LocalMessagePersistenceResult& receipt) {
        const auto sameRawLane = [this, metadata] {
            RemoteIMClient::LiveMetadataBoundary current;
            client_->withLiveMetadataBoundary([&](auto value) { current = value; });
            return metadata->generation == connectionGeneration_ && client_->currentAccount() == metadata->account &&
                current.generation == metadata->rawGeneration;
        };
        // Durable counters belong to the accepted SDK/raw lane. A profile
        // replacement removes UI authority, not the result of its leased write.
        if (!sameRawLane()) return;
        if (metadata->rawSequence) {
            auto it = pendingMetadataBatches_.find(metadata->rawSequence);
            if (it != pendingMetadataBatches_.end() && --it.value() == 0) pendingMetadataBatches_.erase(it);
        }
        if (!receipt.ok) metadataPersistenceError_ = receipt.error;
        const QPointer<RemoteIMApplication> self(this);
        if (metadata->queryGeneration == messageQueryGeneration_->load() &&
            metadataReceipts_.value(ingress) == metadata &&
            historyPeerEpochs_.value(metadata->sender) == metadata->peerEpoch) {
            metadata->persisted = receipt.ok;
            emit sessionImMessagePersisted(ingress, receipt.ok, receipt.inserted, metadata->id, receipt.error);
            if (!self) return;
            if (receipt.ok) completeReadyIMMetadata(ingress, metadata);
            else {
                if (metadataReceipts_.value(ingress) == metadata) metadataReceipts_.remove(ingress);
                if (metadataInsertionClaims_.value(metadata->id) == metadata->insertionClaim)
                    metadataInsertionClaims_.remove(metadata->id);
            }
            if (!self || !sameRawLane()) return;
        }
        if (metadata->queryGeneration != messageQueryGeneration_->load()) {
            if (metadataReceipts_.value(ingress) == metadata) metadataReceipts_.remove(ingress);
            if (metadataInsertionClaims_.value(metadata->id) == metadata->insertionClaim)
                metadataInsertionClaims_.remove(metadata->id);
        }
        while (completedMetadataBatches_.contains(metadataCompletedSequence_ + 1) &&
               !pendingMetadataBatches_.contains(metadataCompletedSequence_ + 1)) {
            completedMetadataBatches_.remove(++metadataCompletedSequence_);
        }
        drainIMHistoryFences();
    };
    if (metadata->peerEpoch != historyPeerEpochs_.value(message.fromUserId)) {
        // An announcement observer may synchronously clear this peer and queue
        // its DELETE. Retire the old ingress without accepting a later INSERT;
        // its raw batch counter still has to reach the ordered marker. No
        // successful durable receipt is published for this canceled admission.
        if (metadataReceipts_.value(ingress) == metadata) metadataReceipts_.remove(ingress);
        if (metadataInsertionClaims_.value(message.id) == metadata->insertionClaim)
            metadataInsertionClaims_.remove(message.id);
        completed({true, false, {}, false});
        return;
    }
    if (!database_) {
        completed({false, false, QStringLiteral("Local message database is unavailable")});
        return;
    }
    queuePersistence([message, claim = metadata->insertionClaim](LocalMessageDatabase& writer) {
        const auto result = writer.persistMessageMetadata(message, message.fromUserId);
        if (result.ok && result.inserted) claim->store(true);
        return result;
    }, completed, {});
}

void RemoteIMApplication::readyIMMetadata(quint64 ingress, const RemoteIMMessage& message) {
    if (message.hasToolFrame || message.hasToolCard) return;
    const auto receipt = metadataReceipts_.value(ingress);
    if (!receipt || !connectionReady() || receipt->generation != connectionGeneration_ ||
        client_->currentAccount() != receipt->account || receipt->id != message.id ||
        receipt->sender != message.fromUserId || receipt->recipient != message.toUserId) return;
    if (receipt->queryGeneration != messageQueryGeneration_->load() ||
        receipt->peerEpoch != historyPeerEpochs_.value(message.fromUserId)) return;
    receipt->ready = message;
    completeReadyIMMetadata(ingress, receipt);
}

void RemoteIMApplication::completeReadyIMMetadata(quint64 ingress, const std::shared_ptr<MetadataReceipt>& receipt) {
    if (!receipt->persisted || !receipt->ready || receipt->enrichmentQueued ||
        metadataReceipts_.value(ingress) != receipt || receipt->generation != connectionGeneration_ ||
        receipt->queryGeneration != messageQueryGeneration_->load() ||
        receipt->peerEpoch != historyPeerEpochs_.value(receipt->sender) ||
        client_->currentAccount() != receipt->account) return;
    receipt->enrichmentQueued = true;
    const RemoteIMMessage message = *receipt->ready;
    queuePersistence([message](LocalMessageDatabase& writer) {
        return writer.enrichMessageAttachments(message, message.fromUserId);
    }, [this, ingress, receipt, message](const LocalMessagePersistenceResult& enriched) {
        if (metadataReceipts_.value(ingress) != receipt || receipt->generation != connectionGeneration_ ||
            receipt->queryGeneration != messageQueryGeneration_->load() ||
            receipt->peerEpoch != historyPeerEpochs_.value(receipt->sender) ||
            !connectionReady() || client_->currentAccount() != receipt->account) return;
        metadataReceipts_.remove(ingress);
        if (!enriched.ok) {
            metadataPersistenceError_ = enriched.error;
            receipt->insertionClaim->store(false);
            emit sessionImMessageFailed(ingress, QStringLiteral("收到的附件未能保存到原始消息记录，没有提交给创作中心。"));
            return;
        }
        emit sessionImMessageReady(ingress, message);
    }, {});
}

void RemoteIMApplication::failIMMetadata(quint64 ingress, const QString& error) {
    const auto receipt = metadataReceipts_.take(ingress);
    if (receipt) {
        receipt->insertionClaim->store(false);
        metadataInsertionClaims_.remove(receipt->id);
    }
    if (connectionReady()) emit sessionImMessageFailed(ingress, error);
}

void RemoteIMApplication::finishIMMetadataBatch(quint64 sequence, bool parsed, quint64 generation) {
    RemoteIMClient::LiveMetadataBoundary boundary;
    client_->withLiveMetadataBoundary([&](auto value) { boundary = value; });
    if (!connectionReady() || (generation && generation != boundary.generation)) return;
    const auto connection = connectionGeneration_;
    const auto account = client_->currentAccount();
    const auto rawGeneration = boundary.generation;
    // A parsed raw batch is not a durable prefix until all accepted rows ahead
    // of this marker have committed. Nested event loops may publish out of order;
    // per-sequence pending counts also guard the owner-side receipt boundary.
    queuePersistence([](LocalMessageDatabase&) { return LocalMessagePersistenceResult{true, false, {}}; },
        [this, sequence, parsed, connection, account, rawGeneration](const LocalMessagePersistenceResult& result) {
            RemoteIMClient::LiveMetadataBoundary current;
            client_->withLiveMetadataBoundary([&](auto value) { current = value; });
            if (connection != connectionGeneration_ || client_->currentAccount() != account ||
                current.generation != rawGeneration) return;
            if (!parsed || !result.ok) metadataPersistenceError_ = QStringLiteral("Raw IM metadata could not be saved");
            if (sequence > metadataCompletedSequence_) completedMetadataBatches_.insert(sequence);
            while (completedMetadataBatches_.contains(metadataCompletedSequence_ + 1) &&
                   !pendingMetadataBatches_.contains(metadataCompletedSequence_ + 1))
                completedMetadataBatches_.remove(++metadataCompletedSequence_);
            drainIMHistoryFences();
        }, {});
}

void RemoteIMApplication::queryLocalMessages(const LocalMessageSearchRequest& query,
        std::shared_ptr<std::atomic_bool> canceled, MessageSearchCompletion completion,
        QDeadlineTimer deadline) {
    if (!canceled) canceled = std::make_shared<std::atomic_bool>(false);
    auto reject = [&](const QString& error) {
        LocalMessageSearchResult result;
        result.errorCode = error;
        result.limit = query.limit;
        if (completion) completion(result);
    };
    auto stopped = [&] {
        if (canceled->load()) { reject(QStringLiteral("canceled")); return true; }
        if (deadline.hasExpired()) { reject(QStringLiteral("query_timeout")); return true; }
        return false;
    };
    if (stopped()) return;
    if (pendingMessageQueries_ >= 4) {
        LocalMessageSearchResult result;
        result.errorCode = QStringLiteral("query_busy");
        result.limit = query.limit;
        if (completion) completion(result);
        return;
    }
    const quint64 generation = connectionGeneration_;
    const quint64 queryGeneration = messageQueryGeneration_->load();
    const AccountProfile profile = currentAccountProfile();
    if (stopped()) return;
    if (messageQueryGeneration_->load() != queryGeneration) {
        reject(QStringLiteral("identity_changed"));
        return;
    }
    if (accountProfileProvider_ && !profile.loggedIn) {
        LocalMessageSearchResult result;
        result.errorCode = QStringLiteral("account_unavailable");
        result.limit = query.limit;
        if (completion) completion(result);
        return;
    }
    const QString searchSession = QString::number(generation) + QLatin1Char(':') +
        QString::number(queryGeneration) + QLatin1Char(':') +
        profile.accountId + QLatin1Char(':') + profile.imUserId;
    auto source = database_;
    if (!source) {
        LocalMessageSearchResult result;
        result.errorCode = QStringLiteral("local_storage_unavailable");
        result.limit = query.limit;
        if (completion) completion(result);
        return;
    }
    ++pendingMessageQueries_;
    struct SearchOperation {
        std::shared_ptr<std::atomic_bool> canceled;
        MessageSearchCompletion completion;
        QMetaObject::Connection destructionConnection;
    };
    auto operation = std::make_shared<SearchOperation>();
    operation->canceled = canceled;
    operation->completion = std::move(completion);
    const QPointer<RemoteIMApplication> self(this);
    operation->destructionConnection = connect(this, &QObject::destroyed, [operation] {
        operation->canceled->store(true);
        operation->completion = {};
    });
    auto* watcher = new QFutureWatcher<LocalMessageSearchResult>(this);
    connect(watcher, &QFutureWatcher<LocalMessageSearchResult>::finished, this,
        [self, watcher, operation, generation, queryGeneration, profile, deadline] {
            auto result = watcher->result();
            watcher->deleteLater();
            QObject::disconnect(operation->destructionConnection);
            if (!self) return;
            --self->pendingMessageQueries_;
            if (operation->canceled->load()) {
                result = {};
                result.errorCode = QStringLiteral("canceled");
            } else if (deadline.hasExpired()) {
                result = {};
                result.errorCode = QStringLiteral("query_timeout");
            } else if (self->messageQueryGeneration_->load() != queryGeneration ||
                       self->connectionGeneration_ != generation) {
                result = {};
                result.errorCode = QStringLiteral("identity_changed");
            } else {
                const AccountProfile current = self->currentAccountProfile();
                if (self->messageQueryGeneration_->load() != queryGeneration ||
                    current.loggedIn != profile.loggedIn || current.accountId != profile.accountId ||
                    current.imUserId != profile.imUserId) {
                    result = {};
                    result.errorCode = QStringLiteral("identity_changed");
                }
            }
            auto done = std::move(operation->completion);
            if (done) done(result);
        });
    watcher->setFuture(QtConcurrent::run(
        messageQueryPool_, [source = std::move(source), searchSession, query, canceled, deadline]() mutable {
            if (canceled->load() || deadline.hasExpired()) {
                LocalMessageSearchResult stopped;
                stopped.limit = query.limit;
                stopped.errorCode = canceled->load() ? QStringLiteral("canceled") : QStringLiteral("query_timeout");
                return stopped;
            }
            auto reader = source->createSearchReader(searchSession);
            if (!reader) {
                LocalMessageSearchResult unavailable;
                unavailable.limit = query.limit;
                unavailable.errorCode = QStringLiteral("local_storage_unavailable");
                return unavailable;
            }
            auto result = reader->search(query, canceled, deadline);
            reader.reset();  // Release the read lease before publishing completion.
            source.reset();
            return result;
        }));
}

QList<RemoteIMGroup> RemoteIMApplication::groups() const { return groups_; }

QList<RemoteIMGroupMessage> RemoteIMApplication::groupMessages(const QString& groupId) const {
    return groupMessages_.value(groupId.trimmed());
}

int RemoteIMApplication::groupUnreadCount(const QString& groupId) const {
    return groupUnreadCounts_.value(groupId.trimmed());
}

bool RemoteIMApplication::hasEarlierGroupMessages(const QString& groupId) const {
    return groupHasEarlierLocal_.value(groupId.trimmed()) || !nativeBefore_.value(groupId.trimmed()).isEmpty();
}

bool RemoteIMApplication::hasLoadedGroupHistory(const QString& groupId) const {
    return recentGroupHistoryLoaded_.contains(groupId.trimmed());
}

void RemoteIMApplication::ensureGroupHistory(const QString& groupId) {
    const QString id = groupId.trimmed();
    if (id.isEmpty() || recentGroupHistoryLoaded_.contains(id)) return;
    if (std::none_of(groups_.cbegin(), groups_.cend(), [&id](const RemoteIMGroup& group) {
            return group.groupId == id;
        })) return;
    loadRecentGroupHistory(id);
}

void RemoteIMApplication::mergeGroup(const RemoteIMGroup& group) {
    if (group.groupId.trimmed().isEmpty()) return;
    for (RemoteIMGroup& old : groups_) {
        if (old.groupId != group.groupId) continue;
        if (!group.name.isEmpty() && group.name != group.groupId) old.name = group.name;
        if (group.memberCount > 0) old.memberCount = group.memberCount;
        // A partial create stays recoverable until activation succeeds or the user sends text.
        old.pendingActivation = old.pendingActivation || group.pendingActivation;
        if (group.unreadCount >= 0 && selectedGroupId_ != group.groupId &&
            !groupUnreadFromConversation_.contains(group.groupId))
            groupUnreadCounts_[group.groupId] = group.unreadCount;
        queueGroupPersistence([value = old](LocalMessageDatabase& writer) {
            return LocalMessagePersistenceResult{writer.upsertGroup(value), false, {}};
        });
        return;
    }
    groups_.append(group);
    if (group.unreadCount >= 0 && selectedGroupId_ != group.groupId &&
        !groupUnreadFromConversation_.contains(group.groupId))
        groupUnreadCounts_[group.groupId] = group.unreadCount;
    queueGroupPersistence([group](LocalMessageDatabase& writer) {
        return LocalMessagePersistenceResult{writer.upsertGroup(group), false, {}};
    });
    if (database_ && localMetadataReady_ && !groupMessages_.contains(group.groupId)) {
        scheduleGroupPreparation(group.groupId);
        prepareNextHistory();
    }
    if (pendingGroupPreviews_.contains(group.groupId))
        ingestGroupMessages({pendingGroupPreviews_.take(group.groupId)}, false);
}

void RemoteIMApplication::selectGroup(const QString& groupId) {
    const QString id = groupId.trimmed();
    if (std::none_of(groups_.cbegin(), groups_.cend(), [&id](const RemoteIMGroup& g) {
            return g.groupId == id;
        })) return;
    setHumanTypingActive(false);
    selectedGroupId_ = id;
    if (supersedePreparation(pendingGroupHistory_, id)) discardGroupPreparation(id);
    loadRecentGroupHistory(id);
    if (nativeChat_) syncNativeGroup(id,false);
    groupUnreadCounts_.remove(id);
    im_->Groups().MarkGroupRead(id.toStdString());
    emit groupsChanged();
}

void RemoteIMApplication::clearSelectedGroup() {
    selectedGroupId_.clear();
}

void RemoteIMApplication::refreshGroups() {
    if (!connected_ || groupRefreshInFlight_) return;
    groupRefreshInFlight_ = true;
    const QPointer<RemoteIMApplication> self(this);
    const auto generation = connectionGeneration_;
    auto apply = [self, generation](bool ok, const QString& error,
                                 const QList<RemoteIMGroup>& joined) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, generation, ok, error, joined] {
            if (!self) return;
            self->groupRefreshInFlight_ = false;
            if (generation != self->connectionGeneration_) return;
            if (!ok) {
                emit self->errorMessage(error.isEmpty() ? QStringLiteral("群列表加载失败") : error);
                return;
            }
            QSet<QString> ids;
            self->joinedGroupIdsReady_ = true;
            for (const RemoteIMGroup& group : joined) {
                ids.insert(group.groupId);
                self->mergeGroup(group);
            }
            self->joinedGroupIds_ = ids;
            for (int index = self->groups_.size() - 1; index >= 0; --index) {
                const RemoteIMGroup& group = self->groups_[index];
                if (ids.contains(group.groupId) || group.pendingActivation) continue;
                if (self->selectedGroupId_ == group.groupId) self->selectedGroupId_.clear();
                // Switching the trial directory must not erase the other
                // provider's local group records.
                if (self->im_->Groups().OwnsDirectoryEntry(group.groupId.toStdString()))
                    self->queueGroupPersistence([id = group.groupId](LocalMessageDatabase& writer) {
                    return LocalMessagePersistenceResult{writer.removeGroup(id), false, {}};
                });
                ++self->groupHistoryEpochs_[group.groupId];
                self->nativeBefore_.remove(group.groupId);
                self->nativeLoading_.remove(group.groupId);
                self->discardGroupPreparation(group.groupId);
                self->groupMessages_.remove(group.groupId);
                self->groupHistoryCursors_.remove(group.groupId);
                self->recentGroupHistoryLoaded_.remove(group.groupId);
                self->groupHasEarlierLocal_.remove(group.groupId);
                self->pendingGroupPreviews_.remove(group.groupId);
                self->groupUnreadCounts_.remove(group.groupId);
                self->groupUnreadFromConversation_.remove(group.groupId);
                self->groups_.removeAt(index);
            }
            emit self->groupsChanged();
        }, Qt::AutoConnection);
    };
    im_->Groups().GetJoinedGroupList({
        [apply](const auto& groups) {
            QList<RemoteIMGroup> joined;
            for (const auto& group : groups)
                joined.append({QString::fromStdString(group.groupID), QString::fromStdString(group.name), int(group.memberCount), group.pendingActivation, group.unreadCount});
            apply(true, {}, joined);
        },
        [apply](auto, const auto&) { apply(false, tr("群列表加载失败"), {}); }
    });
}

void RemoteIMApplication::createGroup(const QString& name, const QStringList& memberIds,
                                       RemoteIMGroupCompletion completion) {
    if (!connected_) {
        if (completion) completion(false, QStringLiteral("IM 尚未连接"), {});
        return;
    }
    QSet<QString> members;
    const auto contacts = state_.contacts();
    for (const QString& raw : memberIds) {
        const QString id = raw.trimmed();
        if (id.isEmpty() || id == state_.ownerUserId() || members.contains(id) ||
            !isAcceptedFriend(id) ||
            std::none_of(contacts.cbegin(), contacts.cend(), [&id](const RemoteIMContact& contact) {
                return contact.userId == id;
            })) {
            if (completion) completion(false, QStringLiteral("群成员必须是已接受的好友，且不能重复或包含自己"), {});
            return;
        }
        members.insert(id);
    }
    if (members.isEmpty() || members.size() > 19 || name.trimmed().isEmpty() ||
        name.trimmed().toUtf8().size() > 100) {
        if (completion) completion(false, QStringLiteral("群名称需在 100 字节内，且须选择 1 至 19 位好友"), {});
        return;
    }
    const QPointer<RemoteIMApplication> self(this);
    const auto generation = connectionGeneration_;
    auto apply = [self, generation, completion = std::move(completion)](bool ok, const QString& error,
                                                  const RemoteIMGroup& result) mutable {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, generation, ok, error, result,
                                         completion = std::move(completion)]() mutable {
            if (!self || generation != self->connectionGeneration_) return;
            if (!result.groupId.isEmpty()) {
                RemoteIMGroup group = result;
                group.pendingActivation = !ok;
                self->mergeGroup(group);
                if (ok) self->selectGroup(group.groupId);
                emit self->groupsChanged();
            }
            if (completion) completion(ok, error, result);
        }, Qt::AutoConnection);
    };
    std::vector<std::string> ids;
    for (const auto& id : memberIds) ids.push_back(id.trimmed().toStdString());
    im_->Groups().CreateGroup(name.trimmed().toStdString(), ids,
        QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString(), {
        [apply](const IM::GroupInfo& group) mutable {
            apply(!group.pendingActivation, QString::fromStdString(group.activationError), {QString::fromStdString(group.groupID), QString::fromStdString(group.name), int(group.memberCount), group.pendingActivation, group.unreadCount});
        },
        [apply](auto, const auto&) mutable { apply(false, tr("建群失败，请先刷新群列表"), {}); }
    });
}

bool RemoteIMApplication::sendGroupText(const QString& groupId, const QString& text) {
    const QString id = groupId.trimmed();
    const QString content = text.trimmed();
    if (!connected_ || id.isEmpty() || content.isEmpty() ||
        std::none_of(groups_.cbegin(), groups_.cend(), [&id](const RemoteIMGroup& g) {
            return g.groupId == id;
        })) return false;
    RemoteIMGroupMessage message;
    message.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.groupId = id;
    message.senderId = state_.ownerUserId();
    message.text = content;
    message.createdAtMillis = QDateTime::currentMSecsSinceEpoch();
    message.fromSelf = true;
    message.pending = true;
    groupMessages_[id].append(message);
    queueGroupPersistence([message](LocalMessageDatabase& writer) { return writer.persistGroupMessage(message); });
    emit groupsChanged();
    const QPointer<RemoteIMApplication> self(this);
    ConversationSender(*im_).sendMessage(message, [self, id, localId = message.id](
        bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, id, localId, ok, error, receipt] {
            if (!self) return;
            auto& messages = self->groupMessages_[id];
            for (RemoteIMGroupMessage& existing : messages) {
                if (existing.id != localId) continue;
                existing.pending = false;
                existing.failed = !ok;
                if (ok && !receipt.remoteMessageId.isEmpty()) existing.id = receipt.remoteMessageId;
                if (ok && receipt.createdAtMillis > 0) existing.createdAtMillis = receipt.createdAtMillis;
                self->queueGroupPersistence([localId, value = existing, ok, receipt](LocalMessageDatabase& writer) {
                    const bool saved = writer.adoptGroupMessageId(localId,
                        ok ? receipt.remoteMessageId : QString(), value.createdAtMillis, value.sequence) &&
                        writer.updateGroupMessageStatus(value.id, false, !ok);
                    return LocalMessagePersistenceResult{saved, false, {}};
                });
                break;
            }
            if (ok && !receipt.remoteMessageId.isEmpty()) {
                // A self echo can arrive before the send receipt. If its server time differs
                // from our local clock, the provisional row may not have matched the echo.
                // Both rows then acquire the same SDK ID; retain the echo with its sequence.
                int keeper = -1;
                for (int index = 0; index < messages.size(); ++index) {
                    if (messages.at(index).id != receipt.remoteMessageId) continue;
                    if (keeper < 0) {
                        keeper = index;
                        continue;
                    }
                    if (messages.at(index).sequence > messages.at(keeper).sequence) {
                        messages.removeAt(keeper);
                        keeper = index - 1;
                    } else {
                        messages.removeAt(index);
                    }
                    --index;
                }
                std::stable_sort(messages.begin(), messages.end(), groupMessageLess);
            }
            if (ok) {
                for (RemoteIMGroup& group : self->groups_) {
                    if (group.groupId != id || !group.pendingActivation) continue;
                    group.pendingActivation = false;
                    self->queueGroupPersistence([group](LocalMessageDatabase& writer) {
                        return LocalMessagePersistenceResult{writer.upsertGroup(group), false, {}};
                    });
                    break;
                }
            } else {
                emit self->errorMessage(error.isEmpty() ? QStringLiteral("群消息发送失败") : error);
            }
            emit self->groupsChanged();
        }, Qt::AutoConnection);
    });
    return true;
}

void RemoteIMApplication::queueGroupPersistence(
    std::function<LocalMessagePersistenceResult(LocalMessageDatabase&)> write,
    std::function<void(const LocalMessagePersistenceResult&)> completion) {
    queuePersistence(std::move(write), std::move(completion), QStringLiteral("群消息未能保存到本地，请稍后重试。"));
}

void RemoteIMApplication::queuePrivateMutation(std::function<bool(LocalMessageDatabase&)> write,
    std::function<void(const LocalMessagePersistenceResult&)> completion,
    std::shared_ptr<std::atomic_bool> failureState) {
    if (!database_) {
        if (completion) completion({true, false, {}});
        return;
    }
    queuePersistence([write = std::move(write)](LocalMessageDatabase& writer) {
        const bool ok = write(writer);
        return LocalMessagePersistenceResult{ok, false, ok ? QString() : QStringLiteral("private_persistence_failed")};
    }, std::move(completion), QStringLiteral("聊天记录或联系人更改未能保存到本地，请检查存储空间后重试。"),
        std::move(failureState));
}

void RemoteIMApplication::persistContact(const RemoteIMContact& contact) {
    deletedContactIds_.remove(contact.userId);
    queuePrivateMutation([contact](LocalMessageDatabase& writer) { return writer.upsertContact(contact); });
}

void RemoteIMApplication::queuePersistence(
    std::function<LocalMessagePersistenceResult(LocalMessageDatabase&)> write,
    std::function<void(const LocalMessagePersistenceResult&)> completion, const QString& failureMessage,
    std::shared_ptr<std::atomic_bool> failureState) {
    if (!database_) {
        if (completion) completion({true, true, {}});
        return;
    }
    auto source = database_;
    const auto generation = connectionGeneration_;
    const auto query = messageQueryGeneration_->load();
    const auto profile = currentAccountProfile();
    auto* watcher = new QFutureWatcher<LocalMessagePersistenceResult>(this);
    connect(watcher, &QFutureWatcher<LocalMessagePersistenceResult>::finished, this,
            [this, watcher, generation, query, profile, failureMessage, failureState, completion = std::move(completion)] {
                const auto result = watcher->result();
                watcher->deleteLater();
                if (!result.ok && failureState) failureState->store(true);
                // Accepted writes finish in their original leased file even if
                // the view/account leaves. Only current failures enter its UI.
                const QPointer<RemoteIMApplication> lifetime(this);
                const auto current = currentAccountProfile();
                if (!result.ok && !failureMessage.isEmpty() && generation == connectionGeneration_ &&
                    query == messageQueryGeneration_->load() && current.loggedIn == profile.loggedIn &&
                    current.accountId == profile.accountId && current.imUserId == profile.imUserId)
                    emit errorMessage(failureMessage);
                if (lifetime && completion) completion(result);
            });
    watcher->setFuture(QtConcurrent::run(messagePersistencePool_,
        [source = std::move(source), write = std::move(write), failureState = std::move(failureState)] {
            auto writer = source->createWriteSession();
            const auto result = writer ? write(*writer) :
                LocalMessagePersistenceResult{false, false, QStringLiteral("message_storage_unavailable")};
            // Account for the whole job, including an open failure before the
            // write callback. Later successful ACK jobs cannot erase this error.
            if (!result.ok && failureState) failureState->store(true);
            return result;
        }));
}

void RemoteIMApplication::ingestGroupMessages(const QList<RemoteIMGroupMessage>& messages, bool live,
                                              std::function<void(bool)> completion,
                                              std::shared_ptr<std::atomic_bool> canceled) {
    QList<RemoteIMGroupMessage> accepted;
    QHash<QString, QString> previousIds;
    QHash<QString, quint64> epochs;
    QSet<QString> seen;
    for (const auto& message : messages) {
        if (message.id.isEmpty() || message.groupId.isEmpty() || message.text.trimmed().isEmpty()) continue;
        if (std::none_of(groups_.cbegin(), groups_.cend(), [&message](const RemoteIMGroup& group) {
                return group.groupId == message.groupId;
            })) {
            if (pendingGroupPreviews_.size() < 50 || pendingGroupPreviews_.contains(message.groupId))
                pendingGroupPreviews_[message.groupId] = message;
            refreshGroups();
            continue;
        }
        if (seen.contains(message.id)) continue;
        seen.insert(message.id);
        const auto& items = groupMessages_[message.groupId];
        if (std::any_of(items.cbegin(), items.cend(), [&message](const auto& old) { return old.id == message.id; }))
            continue;
        if (message.fromSelf) {
            const auto pending = std::find_if(items.cbegin(), items.cend(), [&message](const auto& old) {
                return old.pending && old.fromSelf && old.text == message.text &&
                       qAbs(old.createdAtMillis - message.createdAtMillis) < 5000;
            });
            if (pending != items.cend()) previousIds[message.id] = pending->id;
        }
        epochs[message.groupId] = groupHistoryEpochs_.value(message.groupId);
        accepted.append(message);
    }
    if (accepted.isEmpty()) {
        // Even duplicate-only SDK delivery must wait behind already accepted
        // ACK/metadata jobs before its caller advances the durable cursor.
        if (completion) queueGroupPersistence(
            [](LocalMessageDatabase&) { return LocalMessagePersistenceResult{true, false, {}}; },
            [completion = std::move(completion)](const auto& receipt) { completion(receipt.ok); });
        return;
    }
    const auto generation = connectionGeneration_;
    const auto query = messageQueryGeneration_->load();
    const auto profile = currentAccountProfile();
    auto fresh = std::make_shared<QSet<QString>>();
    const bool hasDatabase = bool(database_);
    queueGroupPersistence(
        [accepted, previousIds, fresh](LocalMessageDatabase& writer) {
            return writer.persistGroupMessages(accepted, previousIds, fresh.get());
        },
        [this, accepted, previousIds, fresh, hasDatabase, live, epochs, generation, query, profile,
         canceled, completion = std::move(completion)](const LocalMessagePersistenceResult& receipt) {
            const auto current = currentAccountProfile();
            if (!receipt.ok || (canceled && canceled->load()) || generation != connectionGeneration_ ||
                query != messageQueryGeneration_->load() ||
                current.loggedIn != profile.loggedIn || current.accountId != profile.accountId ||
                current.imUserId != profile.imUserId) {
                if (completion) completion(false);
                return;
            }
            bool changed = false;
            QSet<QString> markRead;
            std::vector<IM::ReceivedMessage> notifications;
            for (const auto& message : accepted) {
                if (groupHistoryEpochs_.value(message.groupId) != epochs.value(message.groupId) ||
                    std::none_of(groups_.cbegin(), groups_.cend(), [&message](const auto& group) {
                        return group.groupId == message.groupId;
                    })) continue;
                // A concurrent first-page read may already contain this newly
                // committed row. Unread ownership comes from the durable insert
                // receipt, not from whether that read happened to publish first.
                if (live && (!hasDatabase || fresh->contains(message.id)) && !message.fromSelf) {
                    notifications.push_back(IMModelConversion::received(message));
                    if (selectedGroupId_ == message.groupId) markRead.insert(message.groupId);
                    else groupUnreadCounts_[message.groupId] += 1;
                    changed = true;
                }
                auto& items = groupMessages_[message.groupId];
                auto delivered = std::find_if(items.begin(), items.end(), [&message](const auto& old) {
                    return old.id == message.id;
                });
                if (delivered != items.end()) {
                    // An ACK can publish the stable ID while this durable echo
                    // is in flight; retain the SDK sequence instead of dropping it.
                    if (message.sequence > delivered->sequence) {
                        *delivered = message;
                        std::stable_sort(items.begin(), items.end(), groupMessageLess);
                        changed = true;
                    }
                    continue;
                }
                const QString previous = previousIds.value(message.id);
                auto pending = std::find_if(items.begin(), items.end(), [&previous](const auto& old) {
                    return !previous.isEmpty() && old.id == previous;
                });
                if (pending != items.end()) *pending = message;
                else items.append(message);
                changed = true;
                std::stable_sort(items.begin(), items.end(), groupMessageLess);
            }
            const QPointer<RemoteIMApplication> lifetime(this);
            for (const QString& group : markRead) {
                im_->Groups().MarkGroupRead(group.toStdString());
                if (!lifetime) return;
            }
            if (changed) emit groupsChanged();
            for (const auto& event : notifications) {
                if (!lifetime || generation != connectionGeneration_) return;
                events_.OnRecvNewMessage(event);
            }
            if (lifetime && completion) completion(true);
        });
}

// The owner holds only a ticket. Its reader and rows are used serially on
// the existing query pool (one pending request per group), never by widgets.
struct RemoteIMApplication::PreparedGroup {
    QString account;
    bool loggedIn = false;
    QDeadlineTimer expiry{30000};
    std::shared_ptr<LocalMessageSearchReader> reader;
    std::optional<qint64> version;
    QList<RemoteIMGroupMessage> rows;
    bool more = false;

    std::optional<LocalGroupHistoryRows> earlier(const QPair<qint64, QString>& cursor) {
        if (!reader || !version || expiry.hasExpired() || reader->groupReadVersion() != version) return {};
        // Use database order, not sequence/display order. Never splice the
        // end of the prepared range onto a different authoritative page.
        const auto it = std::find_if(rows.cbegin(), rows.cend(), [&](const auto& row) {
            return row.createdAtMillis == cursor.first && row.id == cursor.second;
        });
        const int end = int(it - rows.cbegin());
        if (it == rows.cend() || (more && end <= kGroupPageSize)) return {};
        const int start = qMax(0, end - kGroupPageSize - 1);
        return LocalGroupHistoryRows{rows.mid(start, end - start), {}};
    }
};

void RemoteIMApplication::discardGroupPreparation(const QString& group) {
    historyPreparationGroups_.removeAll(group);
    // The last reference may close SQLite. Release it on I/O even when the
    // page expired unused, the account changed or the host is going away.
    if (auto entry = preparedGroups_.take(group))
        messageQueryPool_->start([entry = std::move(entry)]() mutable { entry.reset(); });
}

void RemoteIMApplication::resetHistoryPreparation() {
    historyPreparationPeers_.clear();
    historyPreparationGroups_.clear();
    for (const auto& id : preparedGroups_.keys()) discardGroupPreparation(id);
}

void RemoteIMApplication::scheduleGroupPreparation(const QString& group) {
    if (!database_ || disconnecting_ || recentGroupHistoryLoaded_.contains(group) ||
        pendingGroupHistory_.contains(group) || historyPreparationGroups_.contains(group) ||
        preparedGroups_.size() + historyPreparationGroups_.size() >= kRecentHistoryLimit) return;
    historyPreparationGroups_.append(group);
}

void RemoteIMApplication::loadRecentGroupHistory(const QString& groupId) {
    if (recentGroupHistoryLoaded_.contains(groupId) || pendingGroupHistory_.contains(groupId)) return;
    // In-memory hosts have no persistent history to prepare. Production clients
    // use the same bounded application reader whether connected or offline.
    if (!database_) {
        recentGroupHistoryLoaded_.insert(groupId);
        emit groupHistoryFinished(groupId, true);
        return;
    }
    groupHasEarlierLocal_[groupId] = true;  // unknown until the bounded first page completes
    loadEarlierGroupMessages(groupId, {});
}

void RemoteIMApplication::loadEarlierGroupMessages(const QString& groupId, HistoryPageCompletion completion,
                                                   std::shared_ptr<std::atomic_bool> canceled) {
    if (nativeChat_ && !groupHasEarlierLocal_.value(groupId) && !nativeBefore_.value(groupId).isEmpty()) {
        syncNativeGroup(groupId,true,std::move(completion),std::move(canceled));
        return;
    }
    readGroupHistory(groupId, std::move(completion), std::move(canceled), false);
}

void RemoteIMApplication::readGroupHistory(const QString& groupId, HistoryPageCompletion completion,
                                           std::shared_ptr<std::atomic_bool> canceled, bool prepare) {
    const QString group = groupId.trimmed();
    if (!canceled) canceled = std::make_shared<std::atomic_bool>(false);
    if (canceled->load()) {
        if (completion) completion(0, QStringLiteral("canceled"));
        return;
    }
    if (group.isEmpty() ||
        std::none_of(groups_.cbegin(), groups_.cend(), [&](const auto& item) { return item.groupId == group; })) {
        if (completion) completion(0, QStringLiteral("history_unavailable"));
        return;
    }
    if (pendingGroupHistory_.contains(group) || pendingHistoryCount() >= 4) {
        if (completion) completion(0, QStringLiteral("history_busy"));
        return;
    }
    const bool initial = !recentGroupHistoryLoaded_.contains(group);
    if (!database_ || (!initial && (!groupHasEarlierLocal_.value(group) || !groupHistoryCursors_.contains(group)))) {
        if (completion) completion(0, {});
        return;
    }
    const auto cursor = initial ? QPair<qint64, QString>{std::numeric_limits<qint64>::max(), QStringLiteral("~")}
                                : groupHistoryCursors_.value(group);
    const auto profile = currentAccountProfile();
    const auto generation = connectionGeneration_;
    const auto query = messageQueryGeneration_->load();
    const auto epoch = groupHistoryEpochs_.value(group);
    const QDeadlineTimer deadline(5000);
    auto source = database_;
    struct Operation {
        std::shared_ptr<std::atomic_bool> canceled;
        HistoryPageCompletion done;
        QMetaObject::Connection destroyed;
    };
    auto operation = std::make_shared<Operation>();
    operation->canceled = canceled;
    operation->done = std::move(completion);
    operation->destroyed = connect(this, &QObject::destroyed, [operation] {
        operation->canceled->store(true);
        operation->done = {};
    });
    historyPreparationGroups_.removeAll(group);
    if (const auto it = preparedGroups_.constFind(group); it != preparedGroups_.cend() &&
        ((*it)->account != profile.accountId || (*it)->loggedIn != profile.loggedIn || (*it)->expiry.hasExpired()))
        discardGroupPreparation(group);
    if (prepare && initial) {
        auto entry = std::make_shared<PreparedGroup>();
        entry->account = profile.accountId;
        entry->loggedIn = profile.loggedIn;
        preparedGroups_.insert(group, entry);
        QTimer::singleShot(30000, this, [this, group, ticket = std::weak_ptr<PreparedGroup>(entry)] {
            if (!ticket.expired() && ticket.lock() == preparedGroups_.value(group))
                discardGroupPreparation(group);
        });
    }
    if (prepare) ++historyPreparationInFlight_;
    pendingGroupHistory_.insert(group, prepare ? canceled : nullptr);
    const QPointer<RemoteIMApplication> self(this);
    auto* watcher = new QFutureWatcher<LocalGroupHistoryRows>(this);
    connect(watcher, &QFutureWatcher<LocalGroupHistoryRows>::finished, this,
            [this, self, watcher, operation, group, cursor, initial, profile, generation, query, epoch, deadline, prepare] {
                auto page = watcher->result();
                watcher->deleteLater();
                QObject::disconnect(operation->destroyed);
                if (prepare) {
                    --historyPreparationInFlight_;
                    if (operation->canceled->load()) {
                        --supersededHistoryReads_;
                        prepareNextHistory();
                        return; // The new foreground request owns the pending flag and signals.
                    }
                }
                pendingGroupHistory_.remove(group);
                const auto current = currentAccountProfile();
                if (operation->canceled->load())
                    page.errorCode = QStringLiteral("canceled");
                else if (deadline.hasExpired())
                    page.errorCode = QStringLiteral("history_timeout");
                else if (connectionGeneration_ != generation || messageQueryGeneration_->load() != query ||
                         groupHistoryEpochs_.value(group) != epoch ||
                         (!initial && groupHistoryCursors_.value(group) != cursor) ||
                         current.loggedIn != profile.loggedIn || current.accountId != profile.accountId ||
                         current.imUserId != profile.imUserId)
                    page.errorCode = QStringLiteral("identity_changed");
                if (!page.errorCode.isEmpty() || page.messages.size() <= kGroupPageSize)
                    discardGroupPreparation(group);
                int count = 0;
                if (page.errorCode.isEmpty()) {
                    const bool more = page.messages.size() > kGroupPageSize;
                    if (more) page.messages.removeFirst();
                    groupHasEarlierLocal_[group] = more;
                    recentGroupHistoryLoaded_.insert(group);
                    if (!page.messages.isEmpty())
                        groupHistoryCursors_[group] = {page.messages.first().createdAtMillis, page.messages.first().id};
                    auto& items = groupMessages_[group];
                    QSet<QString> ids;
                    for (const auto& item : items) ids.insert(item.id);
                    for (const auto& item : page.messages)
                        if (!ids.contains(item.id)) {
                            items.append(item);
                            ids.insert(item.id);
                        }
                    std::stable_sort(items.begin(), items.end(), groupMessageLess);
                    count = page.messages.size();
                    emit groupsChanged();
                    if (!self) return;
                }
                const QString selected = state_.selectedPeerId();
                if (!selected.isEmpty() && !recentHistoryLoadedPeers_.contains(selected) &&
                    !pendingHistoryPeers_.contains(selected) && !disconnecting_)
                    QTimer::singleShot(0, this, [this, selected] {
                        if (state_.selectedPeerId() == selected) loadRecentPeerHistory(selected);
                    });
                // Never let a persistent read failure schedule the very same
                // foreground read forever. A later user selection may retry.
                const QString selectedGroup = selectedGroupId_;
                if (!selectedGroup.isEmpty() && (selectedGroup != group || page.errorCode == "identity_changed") &&
                    !recentGroupHistoryLoaded_.contains(selectedGroup) &&
                    !pendingGroupHistory_.contains(selectedGroup) && !disconnecting_)
                    QTimer::singleShot(0, this, [this, selectedGroup] {
                        if (selectedGroupId_ == selectedGroup) loadRecentGroupHistory(selectedGroup);
                    });
                auto done = std::move(operation->done);
                if (done) done(count, page.errorCode);
                if (self && initial) emit self->groupHistoryFinished(group, page.errorCode.isEmpty());
                if (self) emit self->groupLocalHistoryFinished(group, page.errorCode.isEmpty());
                if (self) prepareNextHistory();
            });
    watcher->setFuture(
        QtConcurrent::run(messageQueryPool_, [source = std::move(source), group, cursor, canceled, deadline,
                                               entry = preparedGroups_.value(group), initial]() mutable {
            if (canceled->load()) return LocalGroupHistoryRows{{}, QStringLiteral("canceled")};
            if (deadline.hasExpired()) return LocalGroupHistoryRows{{}, QStringLiteral("history_timeout")};
            if (!initial && entry) {
                if (auto page = entry->earlier(cursor)) return std::move(*page);
                entry->reader.reset();
                entry->rows.clear();
            }
            auto reader = source->createSearchReader();
            if (!reader) return LocalGroupHistoryRows{{}, QStringLiteral("history_unavailable")};
            const auto before = initial && entry ? reader->groupReadVersion() : std::nullopt;
            auto page = reader->groupHistoryPage(group, cursor, kGroupPageSize + 1, canceled, deadline,
                before ? kPreparationSize + 1 : 0, kPreparationBytes);
            if (before && page.errorCode.isEmpty() && page.messages.size() > kGroupPageSize + 1) {
                if (reader->groupReadVersion() == before) {
                    entry->more = page.messages.size() > kPreparationSize;
                    entry->rows = page.messages.mid(qMax(qsizetype(0), page.messages.size() - kPreparationSize));
                    entry->reader = std::move(reader);
                    entry->version = before;
                }
                // Even a concurrently changed preparation can
                // return its ordinary initial page from the same SQL snapshot.
                page.messages = page.messages.mid(page.messages.size() - kGroupPageSize - 1);
            }
            reader.reset();
            source.reset();
            return page;
        }));
}

bool RemoteIMApplication::createContactGroup(const QString& name) {
    // Return admission from the cached list; storage failure is reported by the
    // ordinary error signal. Do not perform a uniqueness SELECT on the owner.
    if (database_ && !localMetadataReady_) return false;
    if (!state_.addContactGroup(name)) return false;
    const QString clean = ContactGroups::normalize(name);
    contactGroupEdits_.insert(clean);
    queuePrivateMutation([clean](LocalMessageDatabase& writer) { return writer.createContactGroup(clean); });
    emit stateChanged();
    return true;
}

bool RemoteIMApplication::renameContactGroup(const QString& from, const QString& to) {
    if (database_ && !localMetadataReady_) return false;
    if (!state_.renameContactGroup(from, to)) return false;
    contactGroupEdits_.insert(ContactGroups::normalize(from));
    contactGroupEdits_.insert(ContactGroups::normalize(to));
    queuePrivateMutation([from, to](LocalMessageDatabase& writer) { return writer.renameContactGroup(from, to); });
    emit stateChanged();
    return true;
}

void RemoteIMApplication::deleteContactGroup(const QString& name) {
    contactGroupEdits_.insert(ContactGroups::normalize(name));
    queuePrivateMutation([name](LocalMessageDatabase& writer) { return writer.deleteContactGroup(name); });
    state_.removeContactGroup(name);
    emit stateChanged();
}

void RemoteIMApplication::setContactGroup(const QString& userId, const QString& groupName) {
    contactGroupPeerEdits_.insert(userId);
    queuePrivateMutation([userId, groupName](LocalMessageDatabase& writer) { return writer.setContactGroup(userId, groupName); });
    state_.setContactGroup(userId, groupName);
    emit stateChanged();
}

RemoteIMApplication::~RemoteIMApplication() { resetHistoryPreparation(); }

const ChatState& RemoteIMApplication::chatState() const { return state_; }
ChatState& RemoteIMApplication::chatState() { return state_; }
RemoteIMClient& RemoteIMApplication::client() { return *client_; }
bool RemoteIMApplication::isConnected() const { return connected_; }
RemoteIMActivitySignal RemoteIMApplication::activityForPeer(const QString& peerId) const {
    return activityByPeer_.value(peerId.trimmed());
}

void RemoteIMApplication::rememberClosedActivity(const QString& identity) {
    if (!closedActivities_.contains(identity)) closedActivities_.append(identity);
    if (closedActivities_.size() > 256) closedActivities_.removeFirst();
}

void RemoteIMApplication::applyActivity(const QString& peerId,
                                        const RemoteIMActivitySignal& signal) {
    const QString cleanPeerId = peerId.trimmed();
    bool knownPeer = false;
    for (const auto& contact : state_.contacts()) {
        if (contact.userId == cleanPeerId) knownPeer = true;
    }
    if (!knownPeer || cleanPeerId == state_.ownerUserId()) return;
    const QString identity = cleanPeerId + QLatin1Char('|') + signal.activityId;
    if (closedActivities_.contains(identity)) return;
    if (signal.sequence <= activitySequences_.value(identity, -1)) return;
    if (activitySequences_.size() > 512) activitySequences_.clear();
    activitySequences_.insert(identity, signal.sequence);
    const auto old = activityByPeer_.value(cleanPeerId);
    if (!signal.active) {
        rememberClosedActivity(identity);
        if (old.activityId == signal.activityId) clearActivity(cleanPeerId);
        return;
    }
    if (!old.activityId.isEmpty() && old.activityId != signal.activityId) {
        rememberClosedActivity(cleanPeerId + QLatin1Char('|') + old.activityId);
    }
    if (QTimer* timer = activityExpiryTimers_.take(cleanPeerId)) { timer->stop(); timer->deleteLater(); }
    activityByPeer_.insert(cleanPeerId, signal);
    auto* expiry = new QTimer(this);
    expiry->setSingleShot(true);
    expiry->setInterval(qBound(1000, signal.ttlMs, 30000));
    connect(expiry, &QTimer::timeout, this, [this, cleanPeerId, expiry] {
        if (activityExpiryTimers_.value(cleanPeerId) != expiry) return;
        activityExpiryTimers_.remove(cleanPeerId);
        activityByPeer_.remove(cleanPeerId);
        emit activityChanged(cleanPeerId);
        expiry->deleteLater();
    });
    activityExpiryTimers_.insert(cleanPeerId, expiry);
    expiry->start();
    if (old.activityId != signal.activityId || old.kind != signal.kind) emit activityChanged(cleanPeerId);
}

void RemoteIMApplication::clearActivity(const QString& peerId) {
    const QString cleanPeerId = peerId.trimmed();
    if (QTimer* timer = activityExpiryTimers_.take(cleanPeerId)) { timer->stop(); timer->deleteLater(); }
    const auto old = activityByPeer_.take(cleanPeerId);
    if (!old.activityId.isEmpty()) {
        rememberClosedActivity(cleanPeerId + QLatin1Char('|') + old.activityId);
        emit activityChanged(cleanPeerId);
    }
}

void RemoteIMApplication::setHumanTypingActive(bool active) {
    const QString peerId = state_.selectedPeerId().trimmed();
    if (!active || peerId.isEmpty()) {
        typingHeartbeat_->stop();
        typingIdle_->stop();
        if (!typingPeerId_.isEmpty() && !typingActivityId_.isEmpty()) {
            client_->sendActivity(typingPeerId_,
                                  RemoteIMActivitySignal{typingActivityId_,
                                                         RemoteIMActivityKind::HumanTyping,
                                                         false, 1000, ++typingSequence_}, {});
        }
        typingPeerId_.clear();
        typingActivityId_.clear();
        return;
    }
    if (!connected_) return;
    if (typingHeartbeat_->isActive() && typingPeerId_ == peerId) {
        typingIdle_->start();
        return;
    }
    setHumanTypingActive(false);
    typingPeerId_ = peerId;
    typingSequence_ = 0;
    typingActivityId_ = QStringLiteral("typing:") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    client_->sendActivity(typingPeerId_,
                          RemoteIMActivitySignal{typingActivityId_,
                                                 RemoteIMActivityKind::HumanTyping,
                                                 true, 12000, ++typingSequence_}, {});
    typingHeartbeat_->start();
    typingIdle_->start();
}

bool RemoteIMApplication::hasEarlierMessages(const QString& peerId) const {
    return hasEarlierMessages_.value(peerId.trimmed(), false);
}

int RemoteIMApplication::pendingHistoryCount() const {
    return int(pendingHistoryPeers_.size() + pendingGroupHistory_.size()) + supersededHistoryReads_;
}

bool RemoteIMApplication::supersedePreparation(PendingHistory& pending, const QString& id) {
    const auto token = pending.value(id);
    if (!token || pendingHistoryCount() >= 4) return false;
    // Switch the logical owner to the small foreground page immediately.
    // Charge the retiring job against both caps until its worker returns.
    token->store(true);
    pending.remove(id);
    ++supersededHistoryReads_;
    return true;
}

void RemoteIMApplication::scheduleRecentPeerPreparation() {
    historyPreparationPeers_.clear();
    // Contacts arrive sorted by user ID. Rank the existing preview metadata,
    // retaining at most four candidates and stable order for equal timestamps.
    QList<qint64> newest;
    for (const auto& contact : state_.contacts()) {
        RemoteIMMessage latest;
        if (recentHistoryLoadedPeers_.contains(contact.userId) || pendingHistoryPeers_.contains(contact.userId) ||
            !state_.latestMessageWith(contact.userId, &latest)) continue;
        int position = 0;
        while (position < newest.size() && newest.at(position) >= latest.createdAtMillis) ++position;
        if (position >= kRecentHistoryLimit) continue;
        if (newest.size() == kRecentHistoryLimit) {
            newest.removeLast();
            historyPreparationPeers_.removeLast();
        }
        newest.insert(position, latest.createdAtMillis);
        historyPreparationPeers_.insert(position, contact.userId);
    }
    prepareNextHistory();
}

void RemoteIMApplication::prepareNextHistory() {
    // Reserve a real worker for foreground reads, not just a logical queue slot.
    // The pool normally has two threads; a one-thread pool disables optional
    // preparation instead of letting it block all foreground history work.
    const int backgroundLimit = qBound(0, messageQueryPool_->maxThreadCount() - 1, 2);
    if (!database_ || disconnecting_ || historyPreparationInFlight_ >= backgroundLimit ||
        pendingHistoryCount() >= 3) return;
    while (!historyPreparationGroups_.isEmpty()) {
        const auto group = historyPreparationGroups_.takeFirst();
        if (recentGroupHistoryLoaded_.contains(group) || pendingGroupHistory_.contains(group)) continue;
        readGroupHistory(group, {}, {}, true);
        prepareNextHistory();
        return;
    }
    while (!historyPreparationPeers_.isEmpty()) {
        const auto peer = historyPreparationPeers_.takeFirst();
        if (recentHistoryLoadedPeers_.contains(peer) || pendingHistoryPeers_.contains(peer)) continue;
        readPeerHistory(peer, {}, {}, kPreparationSize);
        prepareNextHistory();
        break;
    }
}

bool RemoteIMApplication::loadRecentPeerHistory(const QString& peer) {
    if (!recentHistoryLoadedPeers_.contains(peer) && !pendingHistoryPeers_.contains(peer))
        loadEarlierMessages(peer, {});
    // Loading is asynchronous; the completion publishes the authoritative page.
    return false;
}

void RemoteIMApplication::loadEarlierMessages(const QString& peerId, HistoryPageCompletion completion,
                                              std::shared_ptr<std::atomic_bool> canceled) {
    readPeerHistory(peerId, std::move(completion), std::move(canceled), kMessagesPageSize);
}

void RemoteIMApplication::readPeerHistory(const QString& peerId, HistoryPageCompletion completion,
                                         std::shared_ptr<std::atomic_bool> canceled, int pageSize) {
    const QString peer = peerId.trimmed();
    if (!canceled) canceled = std::make_shared<std::atomic_bool>(false);
    const bool initial = !recentHistoryLoadedPeers_.contains(peer);
    const auto cursor = historyPageCursors_.value(peer);
    if (peer.isEmpty() || !database_ || canceled->load()) {
        if (completion) completion(0, QStringLiteral("history_unavailable"));
        return;
    }
    if (pendingHistoryPeers_.contains(peer) || pendingHistoryCount() >= 4) {
        if (completion) completion(0, QStringLiteral("history_busy"));
        return;
    }
    if (!initial && (!hasEarlierMessages_.value(peer) || !historyPageCursors_.contains(peer))) {
        if (completion) completion(0, {});
        return;
    }
    auto source = database_;
    const QString scope = database_->toolScope();
    const auto profile = currentAccountProfile();
    const auto generation = connectionGeneration_;
    const auto queryGeneration = messageQueryGeneration_->load();
    const auto epoch = historyPeerEpochs_.value(peer);
    const QDeadlineTimer deadline(5000);
    struct Operation {
        std::shared_ptr<std::atomic_bool> canceled;
        HistoryPageCompletion done;
        QMetaObject::Connection destroyed;
    };
    auto operation = std::make_shared<Operation>();
    operation->canceled = canceled;
    operation->done = std::move(completion);
    operation->destroyed = connect(this, &QObject::destroyed, [operation] {
        operation->canceled->store(true);
        operation->done = {};
    });
    if (pageSize > kMessagesPageSize) ++historyPreparationInFlight_;
    pendingHistoryPeers_.insert(peer, pageSize > kMessagesPageSize ? canceled : nullptr);
    const QPointer<RemoteIMApplication> self(this);
    auto* watcher = new QFutureWatcher<LocalHistoryRows>(this);
    connect(
        watcher, &QFutureWatcher<LocalHistoryRows>::finished, this,
        [this, self, watcher, operation, peer, cursor, initial, profile, generation, queryGeneration, epoch, deadline, pageSize] {
            auto page = watcher->result();
            watcher->deleteLater();
            QObject::disconnect(operation->destroyed);
            if (pageSize > kMessagesPageSize) {
                --historyPreparationInFlight_;
                if (operation->canceled->load()) {
                    --supersededHistoryReads_;
                    prepareNextHistory();
                    return;
                }
            }
            pendingHistoryPeers_.remove(peer);
            if (operation->canceled->load())
                page.errorCode = QStringLiteral("canceled");
            else if (deadline.hasExpired())
                page.errorCode = QStringLiteral("history_timeout");
            else if (connectionGeneration_ != generation || messageQueryGeneration_->load() != queryGeneration ||
                     historyPeerEpochs_.value(peer) != epoch || (!initial && historyPageCursors_.value(peer) != cursor))
                page.errorCode = QStringLiteral("identity_changed");
            const auto current = currentAccountProfile();
            if (current.loggedIn != profile.loggedIn || current.accountId != profile.accountId ||
                current.imUserId != profile.imUserId)
                page.errorCode = QStringLiteral("identity_changed");
            int added = 0;
            if (page.errorCode.isEmpty()) {
                const bool more = page.hasEarlier;
                state_.appendDatabaseHistoryPage(page.messages);
                // Report cursor progress even when a roaming row was already in memory.
                added = page.messages.size();
                recentHistoryLoadedPeers_.insert(peer);
                if (!page.messages.isEmpty())
                    historyPageCursors_[peer] = {page.messages.first().createdAtMillis, page.messages.first().id};
                hasEarlierMessages_[peer] = more;
                emit stateChanged();
                if (!self) return;
            }
            if (page.errorCode == "identity_changed" && historyPeerEpochs_.value(peer) == epoch &&
                !recentHistoryLoadedPeers_.contains(peer) && state_.selectedPeerId() == peer && !disconnecting_) {
                QTimer::singleShot(0, this, [this, peer] { loadRecentPeerHistory(peer); });
            }
            if (pageSize > kMessagesPageSize && page.errorCode == "history_preparation_budget" &&
                state_.selectedPeerId() == peer && !recentHistoryLoadedPeers_.contains(peer)) {
                // Selection may have joined this in-flight background read.
                // Optional cache admission must not strand it at its preview;
                // fall back once to the ordinary page under the same identity.
                QTimer::singleShot(0, this, [this, peer, generation, queryGeneration, epoch] {
                    if (disconnecting_ || connectionGeneration_ != generation ||
                        messageQueryGeneration_->load() != queryGeneration ||
                        historyPeerEpochs_.value(peer) != epoch || state_.selectedPeerId() != peer)
                        return;
                    loadRecentPeerHistory(peer);
                });
            }
            // A rapid fifth selection can exceed the bounded queue. When an
            // older owner releases a slot, hydrate the current owner once;
            // never let a stale peer's read failure retry itself indefinitely.
            const QString selected = state_.selectedPeerId();
            if (!disconnecting_ && selected != peer && !selected.isEmpty() &&
                !recentHistoryLoadedPeers_.contains(selected) && !pendingHistoryPeers_.contains(selected)) {
                QTimer::singleShot(0, this, [this, selected] {
                    if (state_.selectedPeerId() == selected) loadRecentPeerHistory(selected);
                });
            }
            const QString selectedGroup = selectedGroupId_;
            if (!selectedGroup.isEmpty() && !recentGroupHistoryLoaded_.contains(selectedGroup) &&
                !pendingGroupHistory_.contains(selectedGroup) && !disconnecting_)
                QTimer::singleShot(0, this, [this, selectedGroup] {
                    if (selectedGroupId_ == selectedGroup) loadRecentGroupHistory(selectedGroup);
                });
            auto done = std::move(operation->done);
            if (done) done(added, page.errorCode);
            if (self) prepareNextHistory();
        });
    watcher->setFuture(QtConcurrent::run(
        messageQueryPool_, [source = std::move(source), owner = state_.ownerUserId(), peer, scope, initial, cursor, canceled, deadline, pageSize]() mutable {
            if (canceled->load()) return LocalHistoryRows{{}, QStringLiteral("canceled")};
            if (deadline.hasExpired()) return LocalHistoryRows{{}, QStringLiteral("history_timeout")};
            auto reader = source->createSearchReader();
            if (!reader) return LocalHistoryRows{{}, QStringLiteral("history_unavailable")};
            const auto before = initial ? std::nullopt : std::optional<QPair<qint64, QString>>(cursor);
            auto page = reader->historyPage(owner, peer, scope, before, pageSize, canceled, deadline,
                                            pageSize > kMessagesPageSize ? kPreparationBytes : 0);
            reader.reset();  // release the independent read handle on I/O
            source.reset();
            return page;
        }));
}

void RemoteIMApplication::connectToService(int sdkAppId, const QString& userSig) {
    const quint64 generation = ++connectionGeneration_;
    messageQueryGeneration_->fetch_add(1);
    connected_ = false;
    resetHistoryPreparation();
    resetToolState();
    const QString requestedToolScope = toolAccountScope(sdkAppId > 0 ? quint64(sdkAppId) : 0, state_.ownerUserId());
    if (displayedToolScope_ != requestedToolScope) {
        state_.removeToolCards();
        recentHistoryLoadedPeers_.clear();
        historyPageCursors_.clear();
        displayedToolScope_ = requestedToolScope;
    }
    if (database_) database_->setToolScope(requestedToolScope);
    acceptedFriendsLoaded_ = false;
    metadataReceipts_.clear();
    metadataInsertionClaims_.clear();
    announcedMessageEpochs_.clear();
    pendingMetadataBatches_.clear();
    metadataCompletedSequence_ = 0;
    completedMetadataBatches_.clear();
    metadataPersistenceError_.clear();
    const QPointer<RemoteIMApplication> self(this);
    emit connectionChanged(false);
    if (!self || self->connectionGeneration_ != generation || self->disconnecting_) return;
    drainIMHistoryFences();
    if (!self || self->connectionGeneration_ != generation || self->disconnecting_) return;
    if (nativeChat_) {
        // Ordinary MaiIM authenticates with the current account transport.
        // Do not wait for a Tencent session or feed it a native credential.
        im_->Connect(state_.ownerUserId().toStdString(), {
            [self,generation](bool) {
                if (!self || generation != self->connectionGeneration_ || self->disconnecting_) return;
                self->nativeRetry_ = 0;
                self->unreadRefresh_.invalidate();
                self->unreadCursors_.clear();
                self->connected_ = true;
                self->requestLocalMetadata();
                emit self->connectionChanged(true);
                if (!self || generation != self->connectionGeneration_) return;
                self->refreshGroups();
                if (!self || generation != self->connectionGeneration_) return;
                self->refreshFriendList();
                if (!self || generation != self->connectionGeneration_) return;
                self->refreshNativePreferences();
                if (self) self->watchNativeProfiles(generation);
            },
            [self,generation,sdkAppId](IM::SendError error,const std::string&) {
                if (!self || generation != self->connectionGeneration_ || self->disconnecting_) return;
                if (error != IM::SendError::Unavailable) {
                    emit self->errorMessage(tr("当前账号无法连接 MaiIM"));
                    return;
                }
                const int delay = 1000 << qMin(self->nativeRetry_, 4);
                ++self->nativeRetry_;
                QTimer::singleShot(delay,self,[self,generation,sdkAppId] {
                    if (self && self->connectionGeneration_ == generation && !self->disconnecting_)
                        self->connectToService(sdkAppId,{});
                });
            }});
        return;
    }
    client_->connectToService(sdkAppId, state_.ownerUserId(), userSig, [self, generation](bool ok, const QString& error) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, generation, ok, error] {
            if (!self || self->connectionGeneration_ != generation || self->disconnecting_) return;
            self->connected_ = ok;
            if (ok) {
                const auto scope = self->currentToolScope();
                self->restoreToolEvents(scope, [self, generation, scope](bool restored) {
                    // Error observers may delete, disconnect or reconnect even
                    // the same account. Only this successful restore may ready it.
                    if (!self || !restored || !self->isToolContextCurrent(generation, scope)) return;
                    self->requestLocalMetadata();
                    emit self->connectionChanged(true);
                    if (!self || !self->isToolContextCurrent(generation, scope)) return;
                    self->refreshGroups();
                    if (!self || !self->isToolContextCurrent(generation, scope)) return;
                    self->refreshFriendList();
                });
                return;
            }
            emit self->connectionChanged(false);
            if (self && self->connectionGeneration_ == generation)
                emit self->errorMessage(error.isEmpty() ? QStringLiteral("IM 连接失败") : error);
        }, Qt::AutoConnection);
    });
}

// SDK 退出实行单飞：签名轮换与会话撤销撞在同一时刻时，只向 SDK 发一次 logout。
// 回调切回 Qt 所属线程后更新连接状态，再交给调用方决定重连或退出。
void RemoteIMApplication::disconnectFromService(RemoteIMCompletion completion) {
    if (completion) disconnectCallbacks_.push_back(std::move(completion));
    if (disconnecting_) return;
    disconnecting_ = true;
    resetHistoryPreparation();
    resetToolState();
    ++connectionGeneration_;
    messageQueryGeneration_->fetch_add(1);
    const QPointer<RemoteIMApplication> self(this);
    acceptedFriendsLoaded_ = false;
    metadataReceipts_.clear();
    metadataInsertionClaims_.clear();
    announcedMessageEpochs_.clear();
    pendingMetadataBatches_.clear();
    drainIMHistoryFences();
    if (!self) return;
    if (nativeChat_) {
        // Invalidate the local generation immediately even if logout is offline.
        im_->Disconnect({});
        if (!self) return;
        connected_ = disconnecting_ = false;
        nativeRetry_ = 0;
        ++preferenceGeneration_;
        pinnedRooms_.clear(); mutedRooms_.clear(); onlinePeers_.clear();
        nativeBefore_.clear(); nativeLoading_.clear();
        auto callbacks = std::move(disconnectCallbacks_);
        disconnectCallbacks_.clear();
        emit connectionChanged(false);
        for (auto& callback : callbacks) callback(true,{});
        return;
    }
    client_->disconnectFromService([self](bool ok, const QString& error) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, ok, error] {
            if (!self) return;
            self->connected_ = false;
            self->disconnecting_ = false;
            emit self->connectionChanged(false);
            auto callbacks = std::move(self->disconnectCallbacks_);
            self->disconnectCallbacks_.clear();
            for (auto& callback : callbacks) callback(ok, error);
        }, Qt::AutoConnection);
    });
}

void RemoteIMApplication::addContact(const QString& userId, const QString& displayName) {
    state_.upsertContact(RemoteIMContact{userId, displayName});
    loadRecentPeerHistory(userId);
    state_.selectPeer(userId);
    persistContact(RemoteIMContact{userId, displayName});
    emit stateChanged();
}

void RemoteIMApplication::requestFriend(const QString& userId, const QString& displayName) {
    if (accountFriendOperations_.send) {
        Q_UNUSED(displayName);
        QPointer<RemoteIMApplication> self(this);
        accountFriendOperations_.send(userId.trimmed(), [self](bool ok, const QString& error) {
            if (!self) return;
            if (ok) emit self->friendRequestSent();
            else emit self->errorMessage(error.isEmpty() ?
                QStringLiteral("发送好友申请失败") : error);
        });
        return;
    }
    QString phone = userId.trimmed();
    phone.remove(QRegularExpression(QStringLiteral("[ -]")));
    static const QRegularExpression phonePattern(QStringLiteral("^(\\+86)?1[3-9][0-9]{9}$"));
    if (phonePattern.match(phone).hasMatch()) {
        if (!friendAccountResolver_) {
            emit errorMessage(QStringLiteral("当前账号无法通过手机号查找好友"));
            return;
        }
        QPointer<RemoteIMApplication> self(this);
        friendAccountResolver_(phone, [self, displayName](const QString& peerId,
                                                         const QString& error) {
            if (!self) return;
            QMetaObject::invokeMethod(self, [self, peerId, displayName, error] {
                if (!self) return;
                if (!error.isEmpty()) { emit self->errorMessage(error); return; }
                self->requestFriendById(peerId, displayName);
            }, Qt::AutoConnection);
        });
        return;
    }
    requestFriendById(userId.trimmed(), displayName);
}

void RemoteIMApplication::setFriendAccountResolver(FriendAccountResolver resolver) {
    friendAccountResolver_ = std::move(resolver);
}

void RemoteIMApplication::setAccountFriendOperations(AccountFriendOperations operations) {
    accountFriendOperations_ = std::move(operations);
    acceptedFriendsLoaded_ = false;
    refreshFriendList();
}

void RemoteIMApplication::setNicknameUpdater(
    std::function<void(const QString&, RemoteIMCompletion)> updater) {
    nicknameUpdater_ = std::move(updater);
}

void RemoteIMApplication::setAccountProfileProvider(std::function<AccountProfile()> provider) {
    messageQueryGeneration_->fetch_add(1);
    resetHistoryPreparation();
    accountProfileProvider_ = std::move(provider);
    // A profile replacement can retain the same SDK owner and file. Cancel its
    // captured fences now instead of waiting for an old callback we suppress.
    drainIMHistoryFences();
}

RemoteIMApplication::AccountProfile RemoteIMApplication::currentAccountProfile() const {
    AccountProfile result = accountProfileProvider_ ? accountProfileProvider_() : AccountProfile{};
    if (!result.loggedIn || result.accountId.isEmpty() || result.imUserId != state_.ownerUserId())
        return {};
    // SDK 自资料推送同时覆盖本机修改与其它设备修改；不从鉴权响应臆造 faceURL。
    result.avatarUrl = selfProfile_.avatarUrl;
    return result;
}

void RemoteIMApplication::setAvatarAccessProvider(std::function<AvatarAccess()> provider) {
    avatarAccessProvider_ = std::move(provider);
}

void RemoteIMApplication::updateAvatar(const QString &path,
                                       std::shared_ptr<std::atomic_bool> canceled,
                                       AvatarCompletion completion) {
    const AccountProfile profile = currentAccountProfile();
    const AvatarAccess access = avatarAccessProvider_ ? avatarAccessProvider_() : AvatarAccess{};
    if (!profile.loggedIn || !connected_ || access.accountId != profile.accountId ||
        access.imUserId != profile.imUserId || access.sessionIdentity.isEmpty() ||
        access.mediaBaseUrl.isEmpty() || access.accountToken.isEmpty()) {
        if (completion) completion({false, {}, QStringLiteral("not_authenticated")});
        return;
    }
    if (!canceled) canceled = std::make_shared<std::atomic_bool>(false);
    if (canceled->load()) {
        if (completion) completion({false, {}, QStringLiteral("canceled")});
        return;
    }
    // 一个账号宿主串行发布头像，避免两个已派发的 SDK 写入按相反顺序完成。
    if (avatarUpdateInFlight_) {
        if (completion) completion({false, {}, QStringLiteral("busy")});
        return;
    }
    avatarUpdateInFlight_ = true;
    struct Request {
        std::shared_ptr<MaiAvatarCancel> uploadCancel{mai_avatar_cancel_create(),
                                                      mai_avatar_cancel_destroy};
        std::shared_ptr<std::atomic_bool> canceled;
        AvatarCompletion completion;
        QMetaObject::Connection destructionConnection;
        QElapsedTimer elapsed;
        bool finished = false;
        bool sdkDispatched = false;
    };
    auto request = std::make_shared<Request>();
    request->canceled = std::move(canceled);
    request->completion = std::move(completion);
    request->elapsed.start();
    const quint64 connection = connectionGeneration_;
    const quint64 update = ++avatarUpdateGeneration_;
    const QPointer<RemoteIMApplication> self(this);
    auto *poll = new QTimer(this);
    const QPointer<QTimer> polling(poll);
    auto identityMatches = [self, access, connection, update] {
        if (!self || !self->connected_ || self->disconnecting_ ||
            self->connectionGeneration_ != connection || self->avatarUpdateGeneration_ != update ||
            !self->avatarAccessProvider_)
            return false;
        const AvatarAccess current = self->avatarAccessProvider_();
        return current.accountId == access.accountId && current.imUserId == access.imUserId &&
               current.sessionIdentity == access.sessionIdentity;
    };
    auto finish = [self, request, polling, update](const AvatarUpdateResult &result) {
        if (request->finished) return;
        request->finished = true;
        QObject::disconnect(request->destructionConnection);
        if (self && self->avatarUpdateGeneration_ == update) self->avatarUpdateInFlight_ = false;
        mai_avatar_cancel_request(request->uploadCancel.get());
        if (polling) {
            polling->stop();
            polling->deleteLater();
        }
        auto done = std::move(request->completion);
        if (done) done(result);
    };
    connect(poll, &QTimer::timeout, this, [request, identityMatches, finish] {
        if (!identityMatches()) finish({false, {}, QStringLiteral("identity_changed")});
        else if (request->canceled->load() && !request->sdkDispatched)
            finish({false, {}, QStringLiteral("canceled")});
        else if (request->elapsed.elapsed() >= 90000)
            finish({false, {}, QStringLiteral("timeout")});
    });
    poll->start(50);
    // 句柄活到工作线程结束；App 销毁也先取消，后台任务不能持有 Qt 宿主裸指针。
    request->destructionConnection = connect(this, &QObject::destroyed, [request] {
        request->finished = true;
        request->completion = {};
        mai_avatar_cancel_request(request->uploadCancel.get());
    });
    QFile certificates(QStringLiteral(":/maichat/auth/cacert.pem"));
    const QByteArray ca =
        certificates.open(QIODevice::ReadOnly) ? certificates.readAll() : QByteArray{};
    auto *watcher = new QFutureWatcher<AvatarUploadOutcome>(this);
    connect(watcher, &QFutureWatcher<AvatarUploadOutcome>::finished, this,
            [self, watcher, request, identityMatches, finish] {
                const AvatarUploadOutcome uploaded = watcher->result();
                watcher->deleteLater();
                if (!self || request->finished) return;
                if (!identityMatches()) {
                    finish({false, {}, QStringLiteral("identity_changed")});
                    return;
                }
                if (request->canceled->load()) {
                    finish({false, {}, QStringLiteral("canceled")});
                    return;
                }
                if (uploaded.url.isEmpty()) {
                    finish({false, {}, uploaded.error});
                    return;
                }
                // 最后一刻在 SDK 所属 GUI 线程再次检查原账号；上传成功不等于资料已发布。
                if (self->nativeChat_) {
                    request->sdkDispatched = true;
                    self->im_->Friends().SetSelfAvatar(uploaded.url.toStdString(), {
                        [self,request,identityMatches,finish,url=uploaded.url](bool) {
                            if (!self || request->finished) return;
                            if (!identityMatches()) { finish({false, {}, QStringLiteral("identity_changed")}); return; }
                            self->selfProfile_.avatarUrl = url;
                            emit self->selfProfileChanged();
                            if (self) finish({true,url,{}});
                        },
                        [self,request,finish](IM::SendError,const std::string&) {
                            if (self && !request->finished) finish({false, {}, QStringLiteral("profile_update_failed")});
                        }});
                    return;
                }
                self->client_->setSelfAvatar(
                    uploaded.url,
                    [self, request, identityMatches, finish, url = uploaded.url](bool ok,
                                                                                 const QString &) {
                        if (!self || request->finished) return;
                        QMetaObject::invokeMethod(
                            self,
                            [request, identityMatches, finish, url, ok] {
                                if (request->finished) return;
                                if (!identityMatches())
                                    finish({false, {}, QStringLiteral("identity_changed")});
                                else
                                    finish(ok ? AvatarUpdateResult{true, url, {}}
                                              : AvatarUpdateResult{
                                                    false,
                                                    {},
                                                    QStringLiteral("profile_update_failed")});
                            },
                            Qt::AutoConnection);
                    },
                    [request, identityMatches] {
                        if (request->finished || !identityMatches() ||
                            (!request->sdkDispatched && request->canceled->load()))
                            return false;
                        // SDK 派发后不能撤回远端资料修改；等待实际回执，避免成功后因取消改报失败。
                        request->sdkDispatched = true;
                        return true;
                    });
            });
    watcher->setFuture(QtConcurrent::run([path, access, ca, request] {
        return uploadAvatar(path, access, ca, request->uploadCancel);
    }));
}

bool RemoteIMApplication::updateNickname(const QString& nickname,
                                         RemoteIMCompletion completion) {
    if (!nicknameUpdater_) {
        if (completion) completion(false, QStringLiteral("MaiChat 账号资料不可用"));
        return false;
    }
    nicknameUpdater_(nickname, std::move(completion));
    return true;
}

void RemoteIMApplication::setPasswordChangeHandler(
    std::function<QJsonObject(const QJsonObject&)> handler) {
    passwordChangeHandler_ = std::move(handler);
}

QJsonObject RemoteIMApplication::requestPasswordChange(const QJsonObject& arguments) {
    return passwordChangeHandler_ ? passwordChangeHandler_(arguments) : QJsonObject{};
}

void RemoteIMApplication::requestFriendById(const QString& userId,
                                            const QString& displayName) {
    Q_UNUSED(displayName);
    QPointer<RemoteIMApplication> self(this);
    im_->Friends().AddFriend(userId.toStdString(), IMModelConversion::completed([self](bool ok, const QString& error) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, ok, error] {
            if (!self) return;
            if (!ok) {
                emit self->errorMessage(error.isEmpty() ? QStringLiteral("发送好友申请失败") : error);
                return;
            }
            emit self->friendRequestSent();
        }, Qt::AutoConnection);
    }));
}

void RemoteIMApplication::refreshFriendList(bool changesOnly) {
    if (accountFriendOperations_.list) {
        QPointer<RemoteIMApplication> self(this);
        const auto generation = connectionGeneration_;
        const auto revision = ++friendListRevision_;
        accountFriendOperations_.list([self, generation, revision, changesOnly](
                const QList<AccountFriend>& friends, const QString& error) {
            if (!self) return;
            QMetaObject::invokeMethod(self, [self, generation, revision, friends, error, changesOnly] {
                if (!self || self->connectionGeneration_ != generation || self->friendListRevision_ != revision) return;
                if (!error.isEmpty()) {
                    if (!changesOnly) emit self->errorMessage(QStringLiteral("好友列表加载失败：%1").arg(error));
                    return;
                }
                if (changesOnly && self->acceptedFriendsLoaded_ && friends.size() == self->acceptedFriendIds_.size()) {
                    bool unchanged = true;
                    for (const auto& peer : friends) {
                        if (peer.accountId.isEmpty() || peer.accountId != self->friendAccountByImId_.value(peer.imUserId)) {
                            unchanged = false;
                            break;
                        }
                    }
                    if (unchanged) return;
                }
                self->acceptedFriendsLoaded_ = true;
                self->acceptedFriendIds_.clear();
                self->friendAccountByImId_.clear();
                self->friendDisplayByImId_.clear();
                for (const AccountFriend& friendAccount : friends) {
                    if (friendAccount.imUserId.isEmpty() || friendAccount.accountId.isEmpty()) continue;
                    self->acceptedFriendIds_.insert(friendAccount.imUserId);
                    self->friendAccountByImId_.insert(friendAccount.imUserId,
                                                     friendAccount.accountId);
                    const QString displayName = friendAccount.nickname.trimmed().isEmpty() ?
                        friendAccount.accountId : friendAccount.nickname.trimmed();
                    self->friendDisplayByImId_.insert(friendAccount.imUserId, displayName);
                    bool exists = false;
                    RemoteIMContact current;
                    for (const RemoteIMContact& contact : self->state_.contacts()) {
                        if (contact.userId == friendAccount.imUserId) {
                            exists = true;
                            current = contact;
                            break;
                        }
                    }
                    if (!exists) current.userId = friendAccount.imUserId;
                    current.displayName = displayName;
                    self->state_.upsertContact(current);
                    self->state_.setContactDisplayName(current.userId, displayName);
                self->persistContact(current);
                }
                emit self->stateChanged();
                if (self) emit self->acceptedFriendsChanged();
                // Account 关系可能仍在异步投影到 TIM；按已发布的 accepted ID 独立查询资料，
                // 不能只查 TIM 好友列表，否则合法 pending 联系人没有头像刷新来源。
                if (self && self->connectionReady() && self->connectionGeneration_ == generation) {
                    QStringList profileIds = self->acceptedFriendIds_.values();
                    profileIds.sort();
                    if (self->nativeChat_) return;
                    self->client_->refreshUserProfiles(profileIds);
                    if (!self || !self->connectionReady() || self->connectionGeneration_ != generation) return;
                    self->im_->Friends().RefreshFriendList();
                }
            }, Qt::AutoConnection);
        });
        return;
    }
    im_->Friends().RefreshFriendList();
}

void RemoteIMApplication::friendRequests(RemoteIMFriendRequestsCompletion completion) {
    if (accountFriendOperations_.requests) {
        QPointer<RemoteIMApplication> self(this);
        accountFriendOperations_.requests([self, completion = std::move(completion)](
            const QList<AccountFriendRequest>& requests, const QString& error) {
            if (!self) return;
            QMetaObject::invokeMethod(self, [self, completion, requests, error] {
                if (!self) return;
                self->requestIdByImId_.clear();
                QList<RemoteIMFriendRequest> display;
                for (const AccountFriendRequest& request : requests) {
                    self->requestIdByImId_.insert(request.imUserId, request.id);
                    display.append(RemoteIMFriendRequest{request.imUserId,
                        request.nickname.trimmed().isEmpty() ? request.accountId :
                            request.nickname.trimmed(), {}, {}});
                }
                if (completion) completion(error.isEmpty(), error, display);
            }, Qt::AutoConnection);
        });
        return;
    }
    QPointer<RemoteIMApplication> self(this);
    auto done = [self, completion = std::move(completion)](
                                bool ok, const QString& error,
                                const QList<RemoteIMFriendRequest>& requests) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, completion, ok, error, requests] {
            if (self && completion) completion(ok, error, requests);
        }, Qt::AutoConnection);
    };
    im_->Friends().GetFriendApplicationList({
        [done](const std::vector<IM::FriendApplication>& applications) {
            QList<RemoteIMFriendRequest> rows;
            for (const auto& request : applications)
                rows.append({QString::fromStdString(request.userID), QString::fromStdString(request.displayName),
                             QString::fromStdString(request.avatarURL), QString::fromStdString(request.message)});
            done(true, {}, rows);
        },
        [done](IM::SendError, const std::string& error) { done(false, QString::fromStdString(error), {}); }
    });
}

void RemoteIMApplication::decideFriendRequest(const QString& userId, bool accept,
                                              RemoteIMCompletion completion) {
    if (accountFriendOperations_.decide) {
        const QString requestId = requestIdByImId_.value(userId);
        if (requestId.isEmpty()) {
            if (completion) completion(false, QStringLiteral("好友申请已失效，请刷新"));
            return;
        }
        QPointer<RemoteIMApplication> self(this);
        accountFriendOperations_.decide(requestId, accept,
            [self, userId, accept, completion = std::move(completion)](
                bool ok, const QString& error) {
            if (!self) return;
            if (ok) {
                self->requestIdByImId_.remove(userId);
                if (accept) self->refreshFriendList();
            }
            if (completion) completion(ok, error);
        });
        return;
    }
    QPointer<RemoteIMApplication> self(this);
    im_->Friends().DecideApplication(userId.toStdString(), accept, IMModelConversion::completed(
                                 [self, userId, accept, completion = std::move(completion)](
                                     bool ok, const QString& error) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, userId, accept, completion, ok, error] {
            if (!self) return;
            if (ok && accept) {
                self->state_.upsertContact(RemoteIMContact{userId, userId});
            self->persistContact(RemoteIMContact{userId, userId});
                emit self->stateChanged();
            }
            if (completion) completion(ok, error);
        }, Qt::AutoConnection);
    }));
}

void RemoteIMApplication::deleteContact(const QString& userId) {
    const QString cleanUserId = userId.trimmed();
    if (cleanUserId.isEmpty()) return;
    if (accountFriendOperations_.remove) {
        const QString accountId = friendAccountByImId_.value(cleanUserId);
        if (accountId.isEmpty()) {
            emit errorMessage(QStringLiteral("好友账号尚未同步"));
            return;
        }
        QPointer<RemoteIMApplication> self(this);
        accountFriendOperations_.remove(accountId,
            [self, cleanUserId](bool ok, const QString& error) {
            if (!self) return;
            if (!ok) { emit self->errorMessage(error); return; }
            ++self->friendListRevision_; // A list fetched before removal cannot restore the friend.
            self->acceptedFriendIds_.remove(cleanUserId);
            self->friendAccountByImId_.remove(cleanUserId);
            self->friendDisplayByImId_.remove(cleanUserId);
            // 保留本地私聊历史，但立即关闭好友会话窗口并丢弃目录缓存。
            emit self->acceptedFriendsChanged();
            if (self) emit self->stateChanged();
        });
        return;
    }
    im_->Friends().DeleteFriend(cleanUserId.toStdString(), IMModelConversion::completed([this, cleanUserId](bool ok, const QString& error) {
        if (!ok) {
            emit errorMessage(error.isEmpty() ? QStringLiteral("删除好友失败") : error);
            return;
        }
        ++historyPeerEpochs_[cleanUserId];
        deletedContactIds_.insert(cleanUserId);
        state_.removeContactAndMessages(cleanUserId);
        queuePrivateMutation([cleanUserId](LocalMessageDatabase& writer) { return writer.removeContactCascade(cleanUserId); });
        recentHistoryLoadedPeers_.remove(cleanUserId);
        historyPageCursors_.remove(cleanUserId);
        hasEarlierMessages_.remove(cleanUserId);
        loadRecentPeerHistory(state_.selectedPeerId());
        emit stateChanged();
    }));
}

void RemoteIMApplication::clearMessagesWith(const QString& userId) {
    const QString peerId = userId.trimmed();
    if (peerId.isEmpty()) return;
    state_.removeMessagesWith(peerId);
    auto reducer = toolPersistence_;
    const QString scope = currentToolScope();
    queuePrivateMutation([peerId, scope, reducer](LocalMessageDatabase& writer) {
        const bool ok = writer.removeMessagesForPeer(peerId);
        if (ok) reducer->reducer.clearPeer(scope.toStdString(), peerId.toStdString());
        else reducer->needsRestore->store(true);
        return ok;
    });
    if (!database_) messagePersistencePool_->start([peerId, scope, reducer] {
        reducer->reducer.clearPeer(scope.toStdString(), peerId.toStdString());
    });
    // Reject any queued read from before this clear; it must not reinsert rows.
    ++historyPeerEpochs_[peerId];
    recentHistoryLoadedPeers_.insert(peerId);
    hasEarlierMessages_[peerId] = false;
    historyPageCursors_.remove(peerId);
    emit stateChanged();
}

void RemoteIMApplication::selectPeer(const QString& userId) {
    const QString peerId = userId.trimmed();
    if (peerId.isEmpty()) return;
    const QString previousPeerId = state_.selectedPeerId();
    if (previousPeerId != peerId) setHumanTypingActive(false);
    const int previousUnreadCount = state_.unreadCount(peerId);
    bool knownContact = false;
    for (const RemoteIMContact& contact : state_.contacts()) {
        if (contact.userId == peerId) {
            knownContact = true;
            break;
        }
    }

    supersedePreparation(pendingHistoryPeers_, peerId);
    const bool loadedHistory = loadRecentPeerHistory(peerId);
    state_.selectPeer(peerId);
    if (!knownContact) {
        // selectPeer 会为未知账号补联系人，此时仍需刷新列表结构。
        emit stateChanged();
    } else if (previousPeerId != peerId || previousUnreadCount > 0 || loadedHistory) {
        emit selectionChanged(peerId);
    }
}

void RemoteIMApplication::sendText(const QString& text,
                                   const RemoteIMQuote& quote,
                                   bool hasQuote) {
    sendTextTo(state_.selectedPeerId(), text, quote, hasQuote);
}

bool RemoteIMApplication::sendTextTo(const QString& peerId, const QString& text,
                                     const RemoteIMQuote& quote, bool hasQuote) {
    const QString target = peerId.trimmed();
    const QString cleanText = text.trimmed();
    if (cleanText.isEmpty() || target.isEmpty() || target == state_.ownerUserId()) return false;
    setHumanTypingActive(false);
    RemoteIMMessage message = state_.queueOutgoingTextTo(target, cleanText);
    message.quote = quote;
    message.hasQuote = hasQuote;
    if (hasQuote) state_.updateMessageQuote(message.id, quote);
    persistMessage(message);
    emit stateChanged();

    ConversationSender(*im_).sendMessage(message,
        [this, messageId = message.id](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
            // 发送成功后内存与库采用 SDK 稳定 id，使自动离线投递或自发回声按主键去重。
            const QString effectiveId = adoptRemoteMessageId(messageId, ok ? receipt.remoteMessageId : QString());
            if (effectiveId.isEmpty()) return;
            if (ok) {
                updateMessageTime(effectiveId, receipt.createdAtMillis);
            }
            markMessage(effectiveId, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
            if (!ok) emit errorMessage(error.isEmpty() ? QStringLiteral("文本消息发送失败") : error);
        });
    return true;
}

bool RemoteIMApplication::sendMachineTextTo(const QString& peerId, const QString& text,
                                            RemoteIMSendCompletion completion, std::function<bool()> canSend,
                                            const RemoteIMQuote& quote, bool hasQuote) {
    const QString target = peerId.trimmed();
    RemoteIMMessage message;
    message.text = text.trimmed();
    message.quote = quote;
    message.hasQuote = hasQuote && !quote.digest.isEmpty();
    return sendMachineMessageTo(
        target, message,
        [this, target, text = message.text, quote, hasQuote = message.hasQuote](RemoteIMSendCompletion done) {
            client_->sendMachineTextWithQuote(target, text, quote, hasQuote, std::move(done));
        },
        std::move(completion), std::move(canSend));
}

bool RemoteIMApplication::sendMachineApprovalRequestTo(const QString& peerId, const QString& text,
                                                       const RemoteIMApprovalRequest& request,
                                                       RemoteIMSendCompletion completion,
                                                       std::function<bool()> canSend) {
    // Validate through a known-action set before isValid(), including unknown enum values.
    for (const auto action : request.actions)
        if (action != RemoteIMApprovalAction::ApproveOnce && action != RemoteIMApprovalAction::ApprovePrefix &&
            action != RemoteIMApprovalAction::Reject) {
            if (completion) completion(false, QStringLiteral("审批请求无效"), {});
            return false;
        }
    if (!request.isValid()) {
        if (completion) completion(false, QStringLiteral("审批请求无效"), {});
        return false;
    }
    const auto target = peerId.trimmed();
    RemoteIMMessage message;
    message.text = text.trimmed();
    message.hasApprovalRequest = true;
    message.approvalRequest = request;
    return sendMachineMessageTo(
        target, message,
        [this, target, request, body = message.text](RemoteIMSendCompletion done) {
            client_->sendMachineApprovalRequest(target, body, request, std::move(done));
        },
        std::move(completion), std::move(canSend));
}

bool RemoteIMApplication::sendMachineApprovalResolvedTo(const QString& peerId, const QString& text,
                                                        const RemoteIMApprovalDecision& resolution,
                                                        RemoteIMSendCompletion completion,
                                                        std::function<bool()> canSend) {
    if (!resolution.isValid() || (resolution.action != RemoteIMApprovalAction::Resolved &&
                                  resolution.action != RemoteIMApprovalAction::AutoDeclined)) {
        if (completion) completion(false, QStringLiteral("审批终态无效"), {});
        return false;
    }
    const auto target = peerId.trimmed();
    RemoteIMMessage message;
    message.text = text.trimmed();
    message.hasApprovalDecision = true;
    message.approvalDecision = resolution;
    return sendMachineMessageTo(
        target, message,
        [this, target, resolution, body = message.text](RemoteIMSendCompletion done) {
            client_->sendMachineApprovalResolved(target, body, resolution, std::move(done));
        },
        std::move(completion), std::move(canSend));
}

bool RemoteIMApplication::sendMachineMediaTo(const QString& peerId, const QString& path, const QString& type,
                                             const QString& caption, RemoteIMSendCompletion completion,
                                             std::function<bool()> canSend, const RemoteIMQuote& quote, bool hasQuote,
                                             std::function<void(bool)> onDispatched) {
    const QString target = peerId.trimmed();
    if (type == QStringLiteral("video"))
        return prepareMachineVideoTo(target, path, caption, std::move(completion), std::move(canSend), quote, hasQuote,
                                     std::move(onDispatched));
    const QFileInfo file(path);
    const auto reject = [&completion, &onDispatched](const QString& error) {
        if (completion) completion(false, error, {});
        if (onDispatched) onDispatched(false);
        return false;
    };
    if (!file.isFile() || !file.isReadable() || file.size() <= 0)
        return reject(QStringLiteral("待发送的会话附件不存在或不可读取"));
    RemoteIMMessage message;
    message.text = caption.trimmed();
    message.quote = quote;
    message.hasQuote = hasQuote && !quote.digest.isEmpty();
    const QString source = file.absoluteFilePath();
    if (type == QStringLiteral("image")) {
        if (file.size() > 32ll * 1024 * 1024) return reject(QStringLiteral("图片超过 IM 的现有大小限制"));
        ConversationAttachment{"image", {}, {}, file.size()}.apply(message, source);
        const bool queued = sendMachineMessageTo(target, message,
            [this, target, source, message](RemoteIMSendCompletion done) {
                client_->sendMachineImageWithText(target, source, message.text, false, message.quote,
                                                 message.hasQuote, std::move(done));
            }, std::move(completion), std::move(canSend));
        if (onDispatched) onDispatched(queued);
        return queued;
    }
    if (type == QStringLiteral("audio") || type == QStringLiteral("file")) {
        if (file.size() > 512ll * 1024 * 1024) return reject(QStringLiteral("文件超过 IM 的现有大小限制"));
        ConversationAttachment{"file", file.fileName(), QMimeDatabase().mimeTypeForFile(file).name(), file.size()}
            .apply(message, source);
        const bool queued = sendMachineMessageTo(target, message,
            [this, target, source, message](RemoteIMSendCompletion done) {
                client_->sendMachineFileWithText(target, source, message.file.fileName, message.text, false,
                                                message.quote, message.hasQuote, std::move(done));
            }, std::move(completion), std::move(canSend));
        if (onDispatched) onDispatched(queued);
        return queued;
    }
    return reject(QStringLiteral("当前 IM 无法发送这种会话附件格式或大小"));
}

bool RemoteIMApplication::prepareMachineVideoTo(const QString& peerId, const QString& path, const QString& caption,
                                                RemoteIMSendCompletion completion, std::function<bool()> canSend,
                                                const RemoteIMQuote& quote, bool hasQuote,
                                                std::function<void(bool)> onDispatched) {
    const auto account = client_->currentAccount();
    const quint64 generation = connectionGeneration_;
    bool friendExists = false;
    for (const auto& contact : state_.contacts()) if (contact.userId == peerId) friendExists = true;
    if (!connectionReady() || !account.isValid() || account.ownerUserId != state_.ownerUserId() ||
        peerId == account.ownerUserId || !friendExists || !isAcceptedFriend(peerId) ||
        machineVideoPreparationAdmissions().load() >= 32 || (canSend && !canSend())) {
        if (completion) completion(false, QStringLiteral("会话视频准备不可用或已达现有队列上限"), {});
        if (onDispatched) onDispatched(false);
        return false;
    }
    struct Preparation {
        bool settled = false;
        std::shared_ptr<std::atomic<bool>> canceled = std::make_shared<std::atomic<bool>>(false);
    };
    auto state = std::make_shared<Preparation>();
    machineVideoPreparationAdmissions().fetch_add(1);
    const QPointer<RemoteIMApplication> self(this);
    const QDeadlineTimer deadline(kMachineVideoPreparationBudgetMs);
    auto* watcher = new QFutureWatcher<MachineVideoOutcome>(this);
    watcher->setObjectName(QStringLiteral("sessionImVideoPreparation"));
    auto* timer = new QTimer(watcher);
    timer->setObjectName(QStringLiteral("sessionImVideoPreparationDeadline"));
    timer->setSingleShot(true);
    const auto cancelOnDestroy = connect(this, &QObject::destroyed, [canceled = state->canceled] { canceled->store(true); });
    auto fail = [state, completion, onDispatched](const QString& error) {
        if (state->settled) return;
        state->settled = true;
        state->canceled->store(true);
        if (completion) completion(false, error, {});
        if (onDispatched) onDispatched(false);
    };
    connect(timer, &QTimer::timeout, this, [fail] { fail(QStringLiteral("会话视频准备超时，没有派发到 IM")); });
    connect(watcher, &QFutureWatcher<MachineVideoOutcome>::finished, this,
        [self, watcher, timer, state, account, generation, peerId, caption, quote, hasQuote,
         completion, canSend, onDispatched, fail, deadline, cancelOnDestroy] {
            timer->stop();
            watcher->deleteLater();
            QObject::disconnect(cancelOnDestroy);
            if (state->settled) return;
            if (!self || state->canceled->load() || deadline.hasExpired() || !self->connectionReady() ||
                self->connectionGeneration_ != generation || self->client_->currentAccount() != account ||
                (canSend && !canSend())) { fail(QStringLiteral("会话或账号已改变，视频没有派发到 IM")); return; }
            const auto prepared = watcher->result();
            if (!prepared.error.isEmpty() || !prepared.payload.isValid()) {
                fail(prepared.error.isEmpty() ? QStringLiteral("会话视频准备未完成，没有派发到 IM") : prepared.error);
                return;
            }
            state->settled = true;
            const auto payload = prepared.payload;
            RemoteIMMessage message;
            message.text = caption.trimmed();
            message.quote = quote;
            message.hasQuote = hasQuote && !quote.digest.isEmpty();
            ConversationAttachment{"video", QFileInfo(payload.videoPath).fileName(), {}, payload.videoSizeBytes,
                                   payload.durationSeconds, 0, 0, payload.coverPath}.apply(message, payload.videoPath);
            const bool queued = self->sendMachineMessageTo(peerId, message,
                [self, peerId, payload, message](RemoteIMSendCompletion done) {
                    if (self) self->client_->sendMachineVideoWithText(peerId, payload, message.text, false,
                                                                     message.quote, message.hasQuote, std::move(done));
                    else if (done) done(false, QStringLiteral("IM host was destroyed"), {});
                }, completion, canSend);
            if (onDispatched) onDispatched(queued);
        });
    const QString coverDirectory = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("RemoteIMVideoCovers"));
    timer->start(kMachineVideoPreparationBudgetMs);
    watcher->setFuture(QtConcurrent::run(machineVideoPreparationPool(),
        [path, coverDirectory, canceled = state->canceled, deadline] {
            const auto release = qScopeGuard([] { machineVideoPreparationAdmissions().fetch_sub(1); });
            return prepareMachineVideo(path, coverDirectory, canceled, deadline);
        }));
    // Admission is distinct from SDK dispatch and delivery. The caller receives
    // a separate dispatch callback after preparation's final owner/scope guard.
    return true;
}

bool RemoteIMApplication::sendMachineMessageTo(const QString& peerId, RemoteIMMessage message,
                                               std::function<void(RemoteIMSendCompletion)> dispatch,
                                               RemoteIMSendCompletion completion, std::function<bool()> canSend) {
    const QString target = peerId.trimmed();
    const auto account = client_->currentAccount();
    const quint64 generation = connectionGeneration_;
    bool friendExists = false;
    for (const auto& contact : state_.contacts()) if (contact.userId == target) friendExists = true;
    if (!connectionReady() || !account.isValid() || account.ownerUserId != state_.ownerUserId() ||
        target == account.ownerUserId || target.isEmpty() ||
        (message.text.isEmpty() && !message.hasImage && !message.hasVideo && !message.hasFile) ||
        !friendExists || !isAcceptedFriend(target) || (canSend && !canSend())) {
        if (completion) completion(false, QStringLiteral("当前账号或好友会话已不可用"), {});
        return false;
    }
    message.fromUserId = account.ownerUserId;
    message.toUserId = target;
    message.direction = RemoteIMMessageDirection::Outgoing;
    message.status = RemoteIMMessageStatus::Pending;
    message.origin = RemoteIMMessageOrigin::Machine;
    message.createdAtMillis = (message.createdAtMillis / 1000) * 1000;
    const QPointer<RemoteIMApplication> self(this);
    state_.appendLiveMessage(message);
    persistMessage(message);
    emit stateChanged();
    // stateChanged observers can synchronously begin logout. Recheck immediately
    // before the SDK call as well as when its asynchronous receipt returns.
    if (!self || !connectionReady() || connectionGeneration_ != generation || client_->currentAccount() != account ||
        !isAcceptedFriend(target) || (canSend && !canSend())) {
        if (self && client_->currentAccount() == account && state_.ownerUserId() == account.ownerUserId)
            markMessage(message.id, RemoteIMMessageStatus::Failed);
        if (completion) completion(false, QStringLiteral("账号连接已改变"), {});
        return false;
    }
    dispatch(
        [self, account, generation, localId = message.id, completion = std::move(completion)]
        (bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
            if (!self) return;
            QTimer::singleShot(0, self, [self, account, generation, localId, ok, error, receipt, completion] {
                if (!self) return;
                if (!self->connectionReady() || self->connectionGeneration_ != generation ||
                    self->client_->currentAccount() != account || self->state_.ownerUserId() != account.ownerUserId) {
                    if (completion) completion(false, QStringLiteral("账号连接已改变"), {});
                    return;
                }
                const QString effective = self->adoptRemoteMessageId(localId, ok ? receipt.remoteMessageId : QString());
                if (effective.isEmpty()) {
                    if (completion) completion(false, QStringLiteral("会话已改变"), {});
                    return;
                }
                if (ok) {
                    self->updateMessageTime(effective, receipt.createdAtMillis);
                }
                self->markMessage(effective, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
                const auto storage = self->privateMessageOwners_.value(effective).storageFailed;
                self->queuePersistence([storage](LocalMessageDatabase&) {
                    return LocalMessagePersistenceResult{!storage->load(), false,
                        storage->load() ? QStringLiteral("private_persistence_failed") : QString()};
                }, [self, account, generation, effective, ok, error, receipt, completion](const auto& saved) {
                    if (!self) return;
                    if (!self->connectionReady() || generation != self->connectionGeneration_ ||
                        self->client_->currentAccount() != account || !self->isPrivateMessageCurrent(effective)) {
                        if (completion) completion(false, QStringLiteral("账号或会话已改变"), {});
                    } else if (!saved.ok) {
                        if (completion) completion(false, QStringLiteral("消息未能完整保存到本地"), {});
                    } else if (completion) completion(ok, error, receipt);
                }, {}, storage);
            });
        });
    return true;
}

void RemoteIMApplication::sendDiagnosticTextTo(const QString& peerId, const QString& text,
                                               std::function<void(bool)> completion) {
    sendDiagnosticTo(peerId, text, {}, std::move(completion));
}

void RemoteIMApplication::sendDiagnosticReportTo(const QString& peerId, const QString& path,
                                                 std::function<void(bool)> completion) {
    sendDiagnosticTo(peerId, {}, path, std::move(completion));
}

void RemoteIMApplication::sendDiagnosticTo(const QString& peerId, const QString& text, const QString& path,
                                           std::function<void(bool)> completion) {
    const auto account = client_->currentAccount();
    bool friendExists = false;
    for (const auto& contact : state_.contacts()) if (contact.userId == peerId) friendExists = true;
    if (!isConnected() || !account.isValid() || account.ownerUserId != state_.ownerUserId() ||
        !friendExists || peerId == account.ownerUserId || (text.isEmpty() && path.isEmpty())) {
        if (completion) completion(false);
        return;
    }
    const QFileInfo info(path);
    if (!path.isEmpty() && (!info.isFile() || !info.isReadable())) {
        if (completion) completion(false);
        return;
    }
    const auto message = path.isEmpty() ? state_.queueOutgoingTextTo(peerId, text) :
        state_.queueOutgoingFileTo(peerId, path, info.fileName(), QStringLiteral("text/markdown"), info.size());
    persistMessage(message);
    emit stateChanged();
    const QPointer<RemoteIMApplication> self(this);
    auto done = [self, account, id = message.id, completion = std::move(completion)]
                (bool ok, const QString&, const RemoteIMSendReceipt& receipt) {
        if (!self) return;
        QTimer::singleShot(0, self, [self, account, id, ok, receipt, completion] {
            if (!self) return;
            if (self->client_->currentAccount() != account || self->state_.ownerUserId() != account.ownerUserId) {
                if (completion) completion(false);
                return;
            }
            const auto effectiveId = self->adoptRemoteMessageId(id, ok ? receipt.remoteMessageId : QString());
            if (ok) {
                self->updateMessageTime(effectiveId, receipt.createdAtMillis);
            }
            self->markMessage(effectiveId, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
            if (completion) completion(ok);
        });
    };
    ConversationSender(*im_).sendMessage(message, std::move(done));
}

// 作用：对选中的联系人发送同一条文本并汇总成功与失败数。
int RemoteIMApplication::broadcastText(const QStringList& peerIds, const QString& text) {
    if (text.trimmed().isEmpty()) return 0;

    // 去重 + 去空。同一个人在"选中的联系人"和"选中的分组"里各出现一次是很常见的，
    // 不去重他就会收到两条一模一样的消息。
    QStringList recipients;
    QSet<QString> seen;
    for (const QString& peerId : peerIds) {
        const QString clean = peerId.trimmed();
        if (clean.isEmpty() || seen.contains(clean)) continue;
        seen.insert(clean);
        recipients.append(clean);
    }
    if (recipients.isEmpty()) return 0;

    // 先把所有消息一次性入库入内存再发，中途不刷界面：
    // 边发边刷会让会话列表在群发过程中不停跳动。
    QList<RemoteIMMessage> queued;
    for (const QString& peerId : recipients) {
        RemoteIMMessage message = state_.queueOutgoingTextTo(peerId, text);
        persistMessage(message);
        queued.append(message);
    }
    emit stateChanged();

    // 回执是逐条异步回来的，用共享计数器等齐再报结果。
    auto remaining = std::make_shared<int>(queued.size());
    auto failed = std::make_shared<QStringList>();
    const int total = queued.size();

    for (const RemoteIMMessage& message : queued) {
        ConversationSender(*im_).sendMessage(message,
                          [this, messageId = message.id, peerId = message.toUserId, remaining, failed, total]
                          (bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
            Q_UNUSED(error);
            const QString effectiveId =
                adoptRemoteMessageId(messageId, ok ? receipt.remoteMessageId : QString());
            if (ok) {
                updateMessageTime(effectiveId, receipt.createdAtMillis);
            } else {
                failed->append(peerId);
            }
            markMessage(effectiveId, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);

            // 群发失败不逐条弹 errorMessage：发给 20 个人失败 5 个就是 5 个弹窗。
            // 统一在最后报一次，把失败的人列全。
            if (--(*remaining) == 0) emit broadcastFinished(total, *failed);
        });
    }
    return total;
}

// 转发时生成新的本地消息与发送状态，不复用原消息标识或原会话的引用关系。
// 附件仍按源文件类型交给客户端发送；缺失的本地文件要返回失败而非发送空消息。
bool RemoteIMApplication::forwardMessage(const RemoteIMMessage& source,
                                         const QString& peerId) {
    const QString target = peerId.trimmed();
    if (target.isEmpty() || target == state_.ownerUserId()) return false;

    auto finish = [this](const QString& localId, const QString& failureText) {
        return [this, localId, failureText](bool ok, const QString& error,
                                            const RemoteIMSendReceipt& receipt) {
            const QString effectiveId =
                adoptRemoteMessageId(localId, ok ? receipt.remoteMessageId : QString());
            if (ok) {
                updateMessageTime(effectiveId, receipt.createdAtMillis);
            }
            markMessage(effectiveId,
                        ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
            if (!ok) emit errorMessage(error.isEmpty() ? failureText : error);
        };
    };

    if (source.hasImage) {
        const QString path = source.image.localPath.trimmed();
        const QFileInfo info(path);
        if (path.isEmpty() || !info.exists() || !info.isFile()) {
            emit errorMessage(QStringLiteral("图片尚未下载完成或本地缓存已被清理"));
            return false;
        }
        const QString caption = forwardedCaption(source);
        RemoteIMMessage message = state_.queueOutgoingImageTo(
            target, path, source.image.width, source.image.height,
            source.image.sizeBytes > 0 ? source.image.sizeBytes : info.size(),
            caption, source.captionAbove);
        persistMessage(message);
        emit stateChanged();
        RemoteIMSendCompletion onDone = finish(message.id, QStringLiteral("图片转发失败"));
        ConversationSender(*im_).sendMessage(message, std::move(onDone), caption);
        return true;
    }

    if (source.hasFile) {
        const QString path = source.file.localPath.trimmed();
        const QFileInfo info(path);
        if (path.isEmpty() || !info.exists() || !info.isFile()) {
            emit errorMessage(QStringLiteral("文件尚未下载完成或本地缓存已被清理"));
            return false;
        }
        const QString fileName = source.file.fileName.trimmed().isEmpty()
            ? info.fileName() : source.file.fileName.trimmed();
        const QString mimeType = source.file.mimeType.trimmed().isEmpty()
            ? QMimeDatabase().mimeTypeForFile(info).name() : source.file.mimeType;
        const QString caption = forwardedCaption(source);
        RemoteIMMessage message = state_.queueOutgoingFileTo(
            target, path, fileName, mimeType,
            source.file.sizeBytes > 0 ? source.file.sizeBytes : info.size(),
            caption, source.captionAbove);
        persistMessage(message);
        emit stateChanged();
        RemoteIMSendCompletion onDone = finish(message.id, QStringLiteral("文件转发失败"));
        ConversationSender(*im_).sendMessage(message, std::move(onDone), caption);
        return true;
    }

    if (source.hasVideo) {
        return sendVideoTo(target, source.video.localPath,
                           forwardedCaption(source), source.captionAbove);
    }

    if (source.hasVoice) {
        emit errorMessage(QStringLiteral("桌面端暂不支持转发语音消息"));
        return false;
    }

    // 历史中可能存在「附件下载失败，只剩内部占位文本」的退化记录。
    // 这种记录不能伪装成普通文本转发，否则会把内部协议和文件名发给对方。
    const QString text = forwardedCaption(source);
    if (text.isEmpty()) return false;
    RemoteIMMessage message = state_.queueOutgoingTextTo(target, text);
    persistMessage(message);
    emit stateChanged();
    ConversationSender(*im_).sendMessage(message, finish(message.id, QStringLiteral("消息转发失败")));
    return true;
}

void RemoteIMApplication::sendApprovalDecision(const QString& token,
                                               RemoteIMApprovalAction action,
                                               std::function<void(bool)> completion) {
    const QString cleanToken = token.trimmed();
    if (!isValidRemoteIMApprovalToken(cleanToken) || state_.selectedPeerId().isEmpty()) {
        if (completion) completion(false);
        return;
    }
    RemoteIMMessage message = state_.queueOutgoingApprovalDecision(cleanToken, action);
    persistMessage(message);
    emit stateChanged();

    client_->sendApprovalDecision(
        message.toUserId,
        cleanToken,
        action,
        [this, messageId = message.id, completion = std::move(completion)](
            bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
            const QString effectiveId = adoptRemoteMessageId(
                messageId, ok ? receipt.remoteMessageId : QString());
            if (effectiveId.isEmpty()) return;
            if (ok) {
                updateMessageTime(effectiveId, receipt.createdAtMillis);
            }
            markMessage(
                effectiveId,
                ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
            if (!ok) {
                emit errorMessage(
                    error.isEmpty() ? QStringLiteral("审批决定发送失败") : error);
            }
            if (completion) completion(ok);
        });
}

void RemoteIMApplication::sendImage(const QString& localPath, const QString& text, bool captionAbove) {
    sendImageTo(state_.selectedPeerId(), localPath, text, captionAbove);
}

bool RemoteIMApplication::sendImageTo(const QString& peerId, const QString& localPath,
                                      const QString& text, bool captionAbove) {
    const QString target = peerId.trimmed();
    const QString cleanPath = localPath.trimmed();
    if (cleanPath.isEmpty() || target.isEmpty()) return false;

    QFileInfo info(cleanPath);
    if (!info.exists() || !info.isFile()) return false;
    const QString caption = text.trimmed();
    RemoteIMMessage message = state_.queueOutgoingImageTo(
        target, cleanPath, 0, 0, info.size(), caption, captionAbove);
    persistMessage(message);
    emit stateChanged();

    RemoteIMSendCompletion onDone =
        [this, messageId = message.id](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
        const QString effectiveId = adoptRemoteMessageId(messageId, ok ? receipt.remoteMessageId : QString());
        if (effectiveId.isEmpty()) return;
        if (ok) {
            updateMessageTime(effectiveId, receipt.createdAtMillis);
        }
        markMessage(effectiveId, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
        if (!ok) emit errorMessage(error.isEmpty() ? QStringLiteral("图片消息发送失败") : error);
    };
    ConversationSender(*im_).sendMessage(message, std::move(onDone), caption);
    return true;
}

void RemoteIMApplication::sendFile(const QString& localPath, const QString& text, bool captionAbove) {
    sendFileTo(state_.selectedPeerId(), localPath, text, captionAbove);
}

bool RemoteIMApplication::sendFileTo(const QString& peerId, const QString& localPath,
                                     const QString& text, bool captionAbove) {
    const QString target = peerId.trimmed();
    const QString cleanPath = localPath.trimmed();
    if (cleanPath.isEmpty() || target.isEmpty()) return false;

    QFileInfo info(cleanPath);
    if (!info.exists() || !info.isFile()) {
        emit errorMessage(QStringLiteral("文件不存在或不可读：%1").arg(cleanPath));
        return false;
    }
    const QString fileName = info.fileName();
    const QString mimeType = QMimeDatabase().mimeTypeForFile(info).name();
    const QString caption = text.trimmed();
    RemoteIMMessage message = state_.queueOutgoingFileTo(
        target, cleanPath, fileName, mimeType, info.size(), caption, captionAbove);
    persistMessage(message);
    emit stateChanged();

    RemoteIMSendCompletion onDone =
        [this, messageId = message.id](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
        const QString effectiveId = adoptRemoteMessageId(messageId, ok ? receipt.remoteMessageId : QString());
        if (effectiveId.isEmpty()) return;
        if (ok) {
            updateMessageTime(effectiveId, receipt.createdAtMillis);
        }
        markMessage(effectiveId, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
        if (!ok) emit errorMessage(error.isEmpty() ? QStringLiteral("文件消息发送失败") : error);
    };
    ConversationSender(*im_).sendMessage(message, std::move(onDone), caption);
    return true;
}

void RemoteIMApplication::sendVideo(const QString& localPath, const QString& text, bool captionAbove) {
    sendVideoTo(state_.selectedPeerId(), localPath, text, captionAbove);
}

// 校验视频文件与收件人后发送附件，并把本地发送状态关联到原会话。
// 文件不可读时直接反馈错误，不留下误导性的已发送消息。
bool RemoteIMApplication::sendVideoTo(const QString& peerId, const QString& localPath,
                                      const QString& text, bool captionAbove) {
    const QString target = peerId.trimmed();
    const QString cleanPath = localPath.trimmed();
    if (cleanPath.isEmpty() || target.isEmpty()) return false;

    const QFileInfo info(cleanPath);
    if (!info.exists() || !info.isFile()) {
        emit errorMessage(QStringLiteral("视频不存在或不可读：%1").arg(cleanPath));
        return false;
    }
    if (!isSupportedVideoFile(cleanPath)) {
        emit errorMessage(QStringLiteral("只支持发送 mp4 / mov 视频"));
        return false;
    }

    VideoFileMetadata metadata = readVideoFileMetadata(cleanPath);
    // 时长是 SDK 的必填项，而加密/畸形容器可能解不出来。给 1 秒兜底也比让整条
    // 消息发不出去强——对端最多是进度条显示得不准。
    if (metadata.durationSeconds <= 0) metadata.durationSeconds = 1;

    const QString coverDirectory =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("RemoteIMVideoCovers"));
    const VideoCoverImage cover = createVideoCoverImage(cleanPath, metadata, coverDirectory);
    if (!cover.valid) {
        emit errorMessage(QStringLiteral("视频封面生成失败，无法发送视频"));
        return false;
    }

    RemoteIMVideoPayload payload;
    payload.videoPath = cleanPath;
    payload.videoType = metadata.containerType;
    payload.videoSizeBytes = info.size();
    payload.durationSeconds = metadata.durationSeconds;
    payload.coverPath = cover.path;
    payload.coverType = cover.type;
    payload.coverSizeBytes = cover.sizeBytes;
    payload.coverWidth = cover.width;
    payload.coverHeight = cover.height;

    const QString fileName = info.fileName();
    const QString caption = text.trimmed();
    // 本地回显用真正的视频附件（messages 表已有视频列）：气泡直接显示封面 + 时长，
    // 点击可播放，不再借道文件卡。
    RemoteIMMessage message = state_.queueOutgoingVideoTo(
        target, cleanPath, fileName, cover.path, metadata.durationSeconds, info.size(),
        caption, captionAbove);
    persistMessage(message);
    emit stateChanged();

    RemoteIMSendCompletion onDone =
        [this, messageId = message.id](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
        const QString effectiveId = adoptRemoteMessageId(messageId, ok ? receipt.remoteMessageId : QString());
        if (effectiveId.isEmpty()) return;
        if (ok) {
            updateMessageTime(effectiveId, receipt.createdAtMillis);
        }
        markMessage(effectiveId, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
        if (!ok) emit errorMessage(error.isEmpty() ? QStringLiteral("视频消息发送失败") : error);
    };
    ConversationSender(*im_).sendMessage(message, std::move(onDone), caption, &payload);
    return true;
}

bool RemoteIMApplication::sendVoiceTo(const QString& peerId, const QString& path, int seconds) {
    const QFileInfo file(path);
    if (!connected_ || peerId.isEmpty() || peerId != state_.selectedPeerId() || !file.isFile() ||
        file.size() <= 0 || file.size() > 28 * 1024 * 1024 || seconds < 1 || seconds > 1200) return false;
    const auto row = state_.queueOutgoingVoiceTo(peerId, path, seconds);
    persistMessage(row);
    emit stateChanged();
    ConversationSender(*im_).sendMessage(row, [self = QPointer<RemoteIMApplication>(this), id = row.id](
        bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
        if (!self) return;
        const auto effective = self->adoptRemoteMessageId(id, ok ? receipt.remoteMessageId : QString());
        if (effective.isEmpty()) return;
        if (ok) self->updateMessageTime(effective, receipt.createdAtMillis);
        self->markMessage(effective, ok ? RemoteIMMessageStatus::Sent : RemoteIMMessageStatus::Failed);
        if (!ok) emit self->errorMessage(error.isEmpty() ? tr("语音发送失败") : error);
    });
    return true;
}

void RemoteIMApplication::markMessage(const QString& messageId, RemoteIMMessageStatus status) {
    if (!isPrivateMessageCurrent(messageId)) return;
    const auto storage = privateMessageOwners_.value(messageId).storageFailed;
    queuePrivateMutation([messageId, status, storage](LocalMessageDatabase& writer) {
        const bool ok = writer.updateMessageStatus(messageId, status);
        if (!ok) storage->store(true);
        return ok;
    }, [this, messageId, status, storage](const LocalMessagePersistenceResult& result) {
        if (!isPrivateMessageCurrent(messageId)) return;
        state_.updateMessageStatus(messageId, result.ok && !storage->load() ? status : RemoteIMMessageStatus::Failed);
        emit stateChanged();
    }, storage);
}

bool RemoteIMApplication::isPrivateMessageCurrent(const QString& messageId) const {
    const auto it = privateMessageOwners_.constFind(messageId);
    if (it == privateMessageOwners_.cend()) return false;
    const auto current = currentAccountProfile();
    return it->connection == connectionGeneration_ && it->query == messageQueryGeneration_->load() &&
        it->peerEpoch == historyPeerEpochs_.value(it->peer) && current.loggedIn == it->profile.loggedIn &&
        current.accountId == it->profile.accountId && current.imUserId == it->profile.imUserId;
}

void RemoteIMApplication::updateMessageTime(const QString& messageId, qint64 createdAtMillis) {
    if (!isPrivateMessageCurrent(messageId)) return;
    const auto storage = privateMessageOwners_.value(messageId).storageFailed;
    queuePrivateMutation([messageId, createdAtMillis, storage](LocalMessageDatabase& writer) {
        const bool ok = writer.updateMessageTime(messageId, createdAtMillis);
        if (!ok) storage->store(true);
        return ok;
    }, [this, messageId, createdAtMillis](const LocalMessagePersistenceResult& result) {
        if (result.ok && isPrivateMessageCurrent(messageId)) state_.updateMessageTime(messageId, createdAtMillis);
    }, storage);
}

QString RemoteIMApplication::adoptRemoteMessageId(const QString& localId, const QString& remoteMessageId) {
    if (!isPrivateMessageCurrent(localId)) return {};
    if (remoteMessageId.isEmpty() || remoteMessageId == localId) return localId;
    privateMessageOwners_.insert(remoteMessageId, privateMessageOwners_.value(localId));
    const auto storage = privateMessageOwners_.value(localId).storageFailed;
    queuePrivateMutation([localId, remoteMessageId, storage](LocalMessageDatabase& writer) {
        const bool ok = writer.adoptMessageId(localId, remoteMessageId);
        if (!ok) storage->store(true);
        return ok;
    }, [this, localId, remoteMessageId](const LocalMessagePersistenceResult& result) {
        if (result.ok && isPrivateMessageCurrent(localId)) state_.adoptMessageId(localId, remoteMessageId);
    }, storage);
    return remoteMessageId;
}

void RemoteIMApplication::persistMessage(const RemoteIMMessage& message) {
    const QString peer = peerOf(message);
    const auto storage = std::make_shared<std::atomic_bool>(false);
    privateMessageOwners_[message.id] = {connectionGeneration_, messageQueryGeneration_->load(),
                                       historyPeerEpochs_.value(peer), peer, currentAccountProfile(), storage};
    if (!database_) return;
    queuePersistence([message, peer, storage](LocalMessageDatabase& writer) {
        if (!writer.upsertContact(RemoteIMContact{peer, peer})) {
            storage->store(true);
            return LocalMessagePersistenceResult{false, false, QStringLiteral("contact_persistence_failed")};
        }
        const auto result = writer.persistMessageMetadata(message, peer);
        if (!result.ok) storage->store(true);
        return result;
    }, [this, id = message.id](const LocalMessagePersistenceResult& result) {
        if (!result.ok && isPrivateMessageCurrent(id)) {
            state_.updateMessageStatus(id, RemoteIMMessageStatus::Failed);
            emit stateChanged();
        }
    }, QStringLiteral("消息未能保存到本地，请检查存储空间后重试。"), storage);
}

// 作用：连接 IM 客户端信号与应用状态更新入口。
void RemoteIMApplication::bindClientSignals() {
    connect(client_.get(), &RemoteIMClient::messageRecalled, this,
            [this](const QString& id, const QString& peer, const QString& group) {
        if (!nativeChat_ && peer.isEmpty() != group.isEmpty()) applyRecall(id, group, {}, peer);
    });
    connect(client_.get(), &RemoteIMClient::selfProfileReceived, this,
            [this](const QString& userId, const QString& name, const QString& avatarUrl) {
        if (userId != state_.ownerUserId()) return;
        selfProfile_ = RemoteIMContact{userId, name, avatarUrl};
        emit selfProfileChanged();
    });
    connect(client_.get(), &RemoteIMClient::contactsReceived, this, [this](const QList<RemoteIMContact>& contacts) {
        const bool shouldSelectFirstContact = state_.selectedPeerId().isEmpty();
        for (const RemoteIMContact& contact : contacts) {
            RemoteIMContact current = contact;
            const QString accountName = friendDisplayByImId_.value(contact.userId);
            if (!accountName.isEmpty()) current.displayName = accountName;
            state_.upsertContact(current);
            if (!accountName.isEmpty())
                state_.setContactDisplayName(current.userId, accountName);
            persistContact(current);
        }
        if (shouldSelectFirstContact && !contacts.isEmpty()) {
            loadRecentPeerHistory(contacts.first().userId);
            state_.selectPeer(contacts.first().userId);
        }
        emit stateChanged();
    });
    // 不计未读的投递与实时推送共用持久化逻辑和稳定 SDK id；
    // 只有实时通道的新入站消息累计会话未读红点。
    connect(client_.get(), &RemoteIMClient::messagesReceived, this, [this](const QList<RemoteIMMessage>& messages) {
        ingestMessages(messages, /*live=*/false);
    });
    connect(client_.get(), &RemoteIMClient::groupMessagesReceived, this,
            [this](const QList<RemoteIMGroupMessage>& messages, bool live) {
        ingestGroupMessages(messages, live);
    });
    connect(client_.get(), &RemoteIMClient::groupMembershipChanged, this,
            [this] { refreshGroups(); });
    connect(client_.get(), &RemoteIMClient::liveMessagesReceived, this, [this](const QList<RemoteIMMessage>& messages) {
        // Immediate transports announce and become ready in this same call.
        // The SDK announces earlier, before media downloads, on its own channel.
        if (!client_->hasExplicitLiveReadiness()) {
            const auto generation = connectionGeneration_;
            const QPointer<RemoteIMApplication> self(this);
            for (const auto& message : messages) {
                if (RemoteDesktopSignals::isSignalText(message.text) || message.hasToolFrame || message.hasToolCard) continue;
                const quint64 ingressId = ++immediateLiveIngressId_;
                announceIMMetadata(ingressId, message);
                if (!self || generation != connectionGeneration_) return;
                readyIMMetadata(ingressId, message);
                if (!self || generation != connectionGeneration_) return;
            }
        }
        ingestMessages(messages, /*live=*/true);
    });
    connect(client_.get(), &RemoteIMClient::liveMessageAnnounced, this, &RemoteIMApplication::announceIMMetadata);
    connect(client_.get(), &RemoteIMClient::liveMessageReady, this, &RemoteIMApplication::readyIMMetadata);
    connect(client_.get(), &RemoteIMClient::liveMessageFailed, this, &RemoteIMApplication::failIMMetadata);
    connect(client_.get(), &RemoteIMClient::liveMetadataBatchFinished, this, &RemoteIMApplication::finishIMMetadataBatch);
    connect(client_.get(), &RemoteIMClient::activityReceived, this,
            [this](const QString& fromUserId, const RemoteIMActivitySignal& signal) {
        applyActivity(fromUserId, signal);
    });
    connect(client_.get(), &RemoteIMClient::incomingText, this, [this](const QString& fromUserId, const QString& text) {
        // 远程桌面信令在入库前就分流出去：既不污染聊天记录，也不让房间号留在历史里。
        if (RemoteDesktopSignals::isSignalText(text)) {
            emit remoteDesktopSignalReceived(fromUserId, text);
            return;
        }
        const RemoteIMMessage received = state_.receiveText(fromUserId, text);
        persistMessage(received);
        emit stateChanged();
        emit incomingMessageArrived(fromUserId.trimmed(), received);
    });
    connect(client_.get(), &RemoteIMClient::incomingImage, this, [this](const QString& fromUserId,
                                                                        const QString& localPath,
                                                                        int width,
                                                                        int height,
                                                                        qint64 sizeBytes) {
        const RemoteIMMessage received = state_.receiveImage(fromUserId, localPath, width, height, sizeBytes);
        persistMessage(received);
        emit stateChanged();
        emit incomingMessageArrived(fromUserId.trimmed(), received);
    });
    connect(client_.get(), &RemoteIMClient::incomingVoice, this, [this](const QString& fromUserId,
                                                                        const QString& localPath,
                                                                        int durationSeconds) {
        const RemoteIMMessage received = state_.receiveVoice(fromUserId, localPath, durationSeconds);
        persistMessage(received);
        emit stateChanged();
        emit incomingMessageArrived(fromUserId.trimmed(), received);
    });
    connect(client_.get(), &RemoteIMClient::incomingFile, this, [this](const QString& fromUserId,
                                                                       const QString& localPath,
                                                                       const QString& fileName,
                                                                       const QString& mimeType,
                                                                       qint64 sizeBytes) {
        const RemoteIMMessage received = state_.receiveFile(fromUserId, localPath, fileName, mimeType, sizeBytes);
        persistMessage(received);
        emit stateChanged();
        emit incomingMessageArrived(fromUserId.trimmed(), received);
    });
    connect(client_.get(), &RemoteIMClient::disconnected, this, [this] {
        resetToolState();
        setHumanTypingActive(false);
        for (QTimer* timer : activityExpiryTimers_) timer->deleteLater();
        activityExpiryTimers_.clear();
        const QStringList peers = activityByPeer_.keys();
        activityByPeer_.clear();
        for (const QString& peer : peers) emit activityChanged(peer);
        connected_ = false;
        emit connectionChanged(false);
    });
}

QString RemoteIMApplication::currentToolScope() const {
    const auto account = client_->currentAccount();
    if (!account.isValid() || account.ownerUserId != state_.ownerUserId()) return {};
    return toolAccountScope(account.sdkAppId, account.ownerUserId);
}

bool RemoteIMApplication::isToolContextCurrent(quint64 generation, const QString& scope) const {
    return connectionGeneration_ == generation && connectionReady() &&
           !scope.isEmpty() && currentToolScope() == scope;
}

void RemoteIMApplication::resetToolState() {
    auto state = toolPersistence_;
    messagePersistencePool_->start([state] {
        state->reducer.clear();
        state->scope.clear();
        state->needsRestore->store(true);
    });
}

void RemoteIMApplication::queueToolWork(
    std::function<LocalMessagePersistenceResult(LocalMessageDatabase*)> work,
    std::function<void(const LocalMessagePersistenceResult&)> completion) {
    auto state = toolPersistence_;
    if (database_) {
        queuePersistence([work = std::move(work)](LocalMessageDatabase& writer) { return work(&writer); },
                         std::move(completion), {}, state->needsRestore);
        return;
    }
    // Memory-only clients still use the same reducer lane; no fake database or
    // second persistence executor is introduced for this ordinary API boundary.
    auto* watcher = new QFutureWatcher<LocalMessagePersistenceResult>(this);
    connect(watcher, &QFutureWatcher<LocalMessagePersistenceResult>::finished, this,
        [watcher, completion = std::move(completion)] {
            const auto result = watcher->result();
            watcher->deleteLater();
            if (completion) completion(result);
        });
    watcher->setFuture(QtConcurrent::run(messagePersistencePool_, [state, work = std::move(work)] {
        const auto result = work(nullptr);
        if (!result.ok) state->needsRestore->store(true);
        return result;
    }));
}

bool RemoteIMApplication::publishToolResult(const RemoteIMToolWorkResult& result,
    const LocalMessagePersistenceResult& receipt, quint64 generation, quint64 query,
    const AccountProfile& profile, const QString& scope, const QHash<QString, quint64>& peerEpochs) {
    const auto current = currentAccountProfile();
    if (!isToolContextCurrent(generation, scope) || query != messageQueryGeneration_->load() ||
        current.loggedIn != profile.loggedIn || current.accountId != profile.accountId ||
        current.imUserId != profile.imUserId) return false;
    const QPointer<RemoteIMApplication> self(this);
    if (!receipt.ok) {
        emit errorMessage(QStringLiteral("工具消息未能保存或恢复，请检查可用存储空间"));
        return false;
    }
    if (!receipt.applied) return true;
    bool changed = false;
    for (const auto& update : result.updates) {
        if (historyPeerEpochs_.value(update.peer) != peerEpochs.value(update.peer)) continue;
        state_.upsertContact({update.peer, update.peer});
        state_.upsertToolCard(update.message, update.live, update.inserted);
        changed = true;
    }
    if (changed) emit stateChanged();
    return self && isToolContextCurrent(generation, scope) && query == messageQueryGeneration_->load();
}

void RemoteIMApplication::restoreToolEvents(const QString& scope, std::function<void(bool)> completion) {
    const auto generation = connectionGeneration_;
    if (!isToolContextCurrent(generation, scope)) {
        if (completion) completion(false);
        return;
    }
    const auto query = messageQueryGeneration_->load();
    const auto profile = currentAccountProfile();
    const auto peerEpochs = historyPeerEpochs_;
    const QString owner = state_.ownerUserId();
    auto reducer = toolPersistence_;
    auto result = std::make_shared<RemoteIMToolWorkResult>();
    const QPointer<RemoteIMApplication> self(this);
    queueToolWork([reducer, result, scope, owner](LocalMessageDatabase* writer) {
        return restoreRemoteToolState(*reducer, writer, scope, owner, *result);
    }, [this, self, result, generation, query, profile, scope, peerEpochs,
        completion = std::move(completion)](const LocalMessagePersistenceResult& receipt) {
        const bool current = publishToolResult(*result, receipt, generation, query, profile, scope, peerEpochs);
        if (self && completion) completion(current && receipt.ok);
    });
}

void RemoteIMApplication::ingestToolFrame(const RemoteIMMessage& message, bool live, std::function<void()> completion) {
    const auto generation = connectionGeneration_;
    const auto scope = currentToolScope();
    RemoteIMClient::LiveMetadataBoundary boundary;
    client_->withLiveMetadataBoundary([&](auto value) { boundary = value; });
    if (!connectionReady() || scope.isEmpty() || message.direction != RemoteIMMessageDirection::Incoming ||
        message.toUserId != state_.ownerUserId() || message.fromUserId == state_.ownerUserId() ||
        (message.toolFrameGeneration && message.toolFrameGeneration != boundary.generation) ||
        (client_->hasExplicitLiveReadiness() && message.toolFrameGeneration != boundary.generation)) {
        if (completion) QTimer::singleShot(0, this, std::move(completion));
        return;
    }
    const QString peer = peerOf(message);
    if (peer.isEmpty()) {
        if (completion) QTimer::singleShot(0, this, std::move(completion));
        return;
    }
    const auto query = messageQueryGeneration_->load();
    const auto profile = currentAccountProfile();
    const auto peerEpochs = historyPeerEpochs_;
    const QString owner = state_.ownerUserId();
    auto reducer = toolPersistence_;
    auto result = std::make_shared<RemoteIMToolWorkResult>();
    const QPointer<RemoteIMApplication> self(this);
    queueToolWork([reducer, result, scope, peer, owner, message, live](LocalMessageDatabase* writer) {
        const auto restored = restoreRemoteToolState(*reducer, writer, scope, owner, *result);
        if (!restored.ok || !restored.applied) return restored;
        const auto merged = reducer->reducer.processFrame(scope.toStdString(), peer.toStdString(),
            message.toolFrameJson.toStdString(), QDateTime::currentMSecsSinceEpoch());
        if (merged.status != MaiRemoteToolEvents::Status::Partial && merged.status != MaiRemoteToolEvents::Status::Updated)
            return LocalMessagePersistenceResult{true, false, {}};
        if (writer && !writer->persistToolFrame(scope, peer, message))
            return LocalMessagePersistenceResult{false, false, QStringLiteral("tool_frame_persistence_failed")};
        if (merged.status == MaiRemoteToolEvents::Status::Updated && merged.cardJson)
            return persistRemoteToolCard(*reducer, writer, scope, message, merged, live, *result);
        return LocalMessagePersistenceResult{true, false, {}};
    }, [this, self, result, generation, query, profile, scope, peerEpochs,
        completion = std::move(completion)](const LocalMessagePersistenceResult& receipt) {
        publishToolResult(*result, receipt, generation, query, profile, scope, peerEpochs);
        // A tool error may synchronously destroy or rebind the application.
        // The batch owner revalidates its captured authority before its tail.
        if (self && completion) completion();
    });
}

void RemoteIMApplication::ingestMessages(const QList<RemoteIMMessage>& messages, bool live,
    std::shared_ptr<const QHash<QString, quint64>> peerEpochs, std::function<void(bool)> committed) {
    const QPointer<RemoteIMApplication> lifetime(this);
    const quint64 generation = connectionGeneration_;
    const auto batchQuery = messageQueryGeneration_->load();
    const auto batchProfile = currentAccountProfile();
    const auto batchAccount = client_->currentAccount();
    // A continuation retains admission from this original SDK batch. A clear
    // cannot grant its old tail a new peer epoch; unrelated peers remain valid.
    if (!peerEpochs) peerEpochs = std::make_shared<QHash<QString, quint64>>(historyPeerEpochs_);
    for (qsizetype index = 0; index < messages.size(); ++index) {
        const RemoteIMMessage& message = messages.at(index);
        const QString admissionPeer = peerOf(message);
        const bool peerCurrent = historyPeerEpochs_.value(admissionPeer) == peerEpochs->value(admissionPeer);
        if (message.hasToolFrame) {
            if (!peerCurrent) continue;
            const auto tail = messages.mid(index + 1);
            ingestToolFrame(message, live, [lifetime, generation, batchQuery, batchProfile, batchAccount, peerEpochs, tail, live] {
                if (!lifetime || lifetime->connectionGeneration_ != generation ||
                    lifetime->messageQueryGeneration_->load() != batchQuery || !lifetime->connectionReady() ||
                    lifetime->client_->currentAccount() != batchAccount) return;
                const auto current = lifetime->currentAccountProfile();
                if (current.loggedIn != batchProfile.loggedIn || current.accountId != batchProfile.accountId ||
                    current.imUserId != batchProfile.imUserId) return;
                if (!tail.isEmpty()) lifetime->ingestMessages(tail, live, peerEpochs);
            });
            return;
        }
        // Only the shared reducer may create canonical cards. SDK/application
        // callers cannot smuggle a prebuilt row into history or Agent admission.
        if (message.hasToolCard) continue;
        // 实时推送通道同样可能带信令（TimSdk 走的是 liveMessagesReceived），
        // 这里一并拦掉，避免非实时投递的信令进入持久消息列表。
        if (RemoteDesktopSignals::isSignalText(message.text)) {
            if (live) emit remoteDesktopSignalReceived(message.fromUserId, message.text);
            continue;
        }
        if (!peerCurrent) continue;
        const QString peerId = peerOf(message);
        if (peerId.isEmpty()) continue;
        const auto announced = announcedMessageEpochs_.constFind(message.id);
        if (announced != announcedMessageEpochs_.cend() && announced->first == peerId &&
            announced->second != historyPeerEpochs_.value(peerId)) continue;
        const auto query = messageQueryGeneration_->load();
        const auto epoch = historyPeerEpochs_.value(peerId);
        const auto profile = currentAccountProfile();
        const auto claim = live ? metadataInsertionClaims_.value(message.id) : nullptr;
        if (live) ++pendingPrivateDeliveries_[message.id];
        queuePersistence([message, peerId](LocalMessageDatabase& writer) {
            if (!writer.upsertContact(RemoteIMContact{peerId, peerId}))
                return LocalMessagePersistenceResult{false, false, QStringLiteral("contact_persistence_failed")};
            return writer.persistMessageMetadata(message, peerId);
        }, [this, lifetime, generation, query, epoch, profile, peerId, message, live, claim, committed](const auto& receipt) {
            if (live) {
                auto it = pendingPrivateDeliveries_.find(message.id);
                if (it != pendingPrivateDeliveries_.end() && --it.value() == 0) pendingPrivateDeliveries_.erase(it);
            }
            const auto current = currentAccountProfile();
            if (!receipt.ok || generation != connectionGeneration_ || query != messageQueryGeneration_->load() ||
                epoch != historyPeerEpochs_.value(peerId) || current.loggedIn != profile.loggedIn ||
                current.accountId != profile.accountId || current.imUserId != profile.imUserId) return;
            if (committed) committed(true);
            if (!lifetime) return;
            bool fresh = receipt.inserted;
            if (claim) {
                fresh = claim->exchange(false) || fresh;
                if (metadataInsertionClaims_.value(message.id) == claim) metadataInsertionClaims_.remove(message.id);
            }
            state_.upsertContact(RemoteIMContact{peerId, peerId});
            if (live && fresh) state_.appendLiveMessage(message);
            else state_.appendMessageForRestore(message);
            if (state_.selectedPeerId().isEmpty()) {
                loadRecentPeerHistory(peerId);
                state_.selectPeer(peerId);
            }
            emit stateChanged();
            if (!lifetime || generation != connectionGeneration_ || query != messageQueryGeneration_->load() ||
                epoch != historyPeerEpochs_.value(peerId)) return;
            if (live && fresh && message.direction == RemoteIMMessageDirection::Incoming) {
                events_.OnRecvNewMessage(IMModelConversion::received(message));
                if (lifetime && generation == connectionGeneration_) emit incomingMessageArrived(peerId, message);
            }
        }, QStringLiteral("消息未能保存到本地，请检查存储空间后重试。"));
        if (!lifetime) return;
    }
    // Ordinary rows and tool updates emit only after their actual publication.
    // Queue admission alone must not refresh a batch whose tool error can close it.
}

// Keep the existing SQLite ingress and unread reducer. Poll and confirmation
// belong to this login. Failed writes remain unconfirmed for the next scan.
void RemoteIMApplication::sendCustomMessage(const QString& peer, const QString& operation,
                                            const QByteArray& bytes, RemoteIMSendCompletion done) {
    if (!connectionReady() || operation.isEmpty() || !isAcceptedFriend(peer) ||
        QJsonDocument::fromJson(bytes).object()["ns"] != "maichat.session.relay") {
        if (done) done(false, tr("转交消息或联系人不可用"), {});
        return;
    }
    ConversationSender(*im_).sendCustomMessage(peer, operation, bytes, std::move(done));
}

// Delivery is per login. Reading through a message is per conversation and
// must never be inferred from an ACK, a notification, or a background poll.
void RemoteIMApplication::markVisibleConversationRead(const QString& peer, const QString& group) {
    if (!connectionReady() || peer.isEmpty() == group.isEmpty()) return;
    QString through;
    if (!group.isEmpty()) {
        const auto rows = groupMessages_.value(group);
        for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
            if (!it->fromSelf && im_->Messages().SupportsReadReceiptsFor(it->id.toStdString())) { through = it->id; break; }
        }
    } else {
        const auto rows = state_.messagesWith(peer);
        for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
            if (it->direction == RemoteIMMessageDirection::Incoming && im_->Messages().SupportsReadReceiptsFor(it->id.toStdString())) {
                through = it->id;
                break;
            }
        }
    }
    const auto room = state_.ownerUserId() + "/" + (group.isEmpty() ? "direct/" + peer : "group/" + group);
    if (through.isEmpty() || visibleReadThrough_.value(room) == through) return;
    visibleReadThrough_.insert(room, through);
    const QPointer<RemoteIMApplication> self(this);
    im_->Messages().SendMessageReadReceipts(
        peer.toStdString(), group.toStdString(), through.toStdString(), {{},
            [self, room, through](IM::SendError, const std::string&) {
                if (self && self->visibleReadThrough_.value(room) == through) self->visibleReadThrough_.remove(room);
            }});
}

void RemoteIMApplication::installSessionRelay(RelayService service) {
    if (relay_ || !service) return;
    relay_ = std::move(service);
    setCustomReceiver([this](const QString& peer, const QByteArray& bytes, DesktopIMSink::Commit done) {
        receiveSessionPacket(peer, bytes, std::move(done));
    });
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &RemoteIMApplication::flushSessionReplies);
    connect(this, &RemoteIMApplication::connectionChanged, timer, [this,timer](bool connected) {
        relayRefreshing_ = false;
        pendingRelaySends_.clear();
        if (connected) timer->start(2500);
        else timer->stop();
    });
    if (connectionReady()) timer->start(2500);
}

void RemoteIMApplication::relayCall(const QString& action, QJsonObject body, RelayReply done) {
    if (!relay_ || !connectionReady()) return done(503, {});
    const auto generation = connectionGeneration_;
    relay_(action, body, [self = QPointer<RemoteIMApplication>(this),generation,done](int status, QJsonObject result) {
        if (self && self->connectionReady() && self->connectionGeneration_ == generation)
            done(status, result);
    });
}

void RemoteIMApplication::sessionGrants(const QString& peer, RelayReply done) {
    relayCall("list", {{"peer",peer}}, std::move(done));
}

void RemoteIMApplication::shareSession(const QString& peer, const QJsonObject& room,
                                       const QString& label, RelayReply done) {
    const bool connector = room["id"].toString().startsWith("hcx_");
    QJsonObject target{{"slot",room["device_slot"]}, {"login",room["login_session_id"]},
                       {"session",room["id"]}, {"epoch",room[connector ? "invoke_epoch" : "session_epoch"]}};
    relayCall("grant", {{"peer",peer},{"target",target},{"label",label},{"allow_text_result",true}}, std::move(done));
}

void RemoteIMApplication::revokeSession(const QString& peer, const QString& share, RelayReply done) {
    relayCall("revoke", {{"peer",peer},{"share",share}}, std::move(done));
}

void RemoteIMApplication::sendSessionInput(const QString& peer, const QString& share, const QString& text,
                                            const QString& sourceSession, RemoteIMCompletion done) {
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    relayCall("prepare", {{"peer",peer},{"share",share},{"id",id},{"text",text},{"source_session",sourceSession}},
              [this,peer,id,done](int status,const QJsonObject& result) {
        const auto frame = result["frame"].toObject();
        if (status != 200 || frame["id"] != id || frame["kind"] != "input")
            return done(false,tr("转交未获授权或目标会话已变化"));
        const auto bytes = QJsonDocument(frame).toJson(QJsonDocument::Compact);
        sendCustomMessage(peer,id,bytes,[done](bool ok, const QString& error, const RemoteIMSendReceipt&) {
            done(ok,error);
        });
    });
}

void RemoteIMApplication::receiveSessionPacket(const QString& peer, const QByteArray& data, DesktopIMSink::Commit done) {
    const auto frame = QJsonDocument::fromJson(data).object();
    if (frame["ns"]!="maichat.session.relay" || frame["v"].toInt()!=1 ||
        frame["id"].toString().isEmpty() || frame["share"].toString().isEmpty()) return done(false);
    relayCall("receive", {{"peer",peer},{"share",frame["share"]},{"frame",frame}},
              [this,peer,frame,done](int status,const QJsonObject& result) {
        if (status!=200) return done(false);
        if (frame["kind"]=="input") return done(result["accepted"].toBool());
        if (!result["display"].toBool() || result["replyTo"] != frame["replyTo"]) return done(false);
        // Return frames are display-only. Neither a restored row nor a reply is
        // announced to the live human-input binding. Replays share one row ID.
        RemoteIMMessage row;
        row.id = "relay-" + frame["id"].toString();
        row.fromUserId = peer;
        row.toUserId = state_.ownerUserId();
        row.origin = RemoteIMMessageOrigin::Machine;
        if (frame["kind"]=="result") row.text = tr("会话回复\n") + frame["text"].toString();
        else if (frame["kind"]=="receipt") row.text = tr("对方会话已接收");
        else if (frame["kind"]=="error") row.text = tr("会话未返回结果，请核对原请求");
        else return done(false);
        ingestMessages({row},true,{},done);
    });
}

void RemoteIMApplication::flushSessionReplies() {
    if (relayRefreshing_ || !connectionReady() || !acceptedFriendsReady()) return;
    relayRefreshing_ = true;
    relayCall("pending", {}, [this,generation=connectionGeneration_](int status,const QJsonObject& page) {
        relayRefreshing_ = false;
        if (status!=200) return;
        const auto pending = page["pending"].toArray();
        const QPointer<RemoteIMApplication> self(this);
        for (const auto& value : pending) {
            if (!self || generation!=connectionGeneration_) return;
            const auto frame = value.toObject()["frame"].toObject();
            const auto peer = value.toObject()["peer"].toString(), id = frame["id"].toString();
            if (id.isEmpty() || !isAcceptedFriend(peer) || pendingRelaySends_.contains(id)) continue;
            pendingRelaySends_.insert(id);
            sendCustomMessage(peer,id,QJsonDocument(frame).toJson(QJsonDocument::Compact),
                [self,generation,frame,peer,id](bool ok,const QString&,const RemoteIMSendReceipt&) {
                    if (!self || self->connectionGeneration_!=generation) return;
                    self->pendingRelaySends_.remove(id);
                    if (ok) self->relayCall("confirm",{{"peer",peer},{"share",frame["share"]},{"id",id}},
                                           [](int,QJsonObject){});
                });
        }
    });
}

// A subscription belongs to one login, just like the delivery cursor. Refresh
// the contact list between snapshots so additions do not require a restart.
void RemoteIMApplication::watchNativeProfiles(quint64 generation, std::string cursor) {
    if (!nativeChat_ || generation != connectionGeneration_ || !connectionReady()) return;
    const QPointer<RemoteIMApplication> self(this);
    const auto owner=state_.ownerUserId();
    QStringList peers=acceptedFriendIds_.values();
    peers.sort();
    peers.prepend(owner);
    for (int offset=0;offset<peers.size();offset+=100) {
        std::vector<std::string> ids;
        for (const auto& id:peers.mid(offset,100)) ids.push_back(id.toStdString());
        // One long poll plus bounded snapshots for larger directories.
        im_->Friends().WatchProfiles(ids,offset ? "" : cursor,{
            [self,generation,owner,offset](const IM::ProfilePage& page) {
                if (!self || self->connectionGeneration_!=generation || !self->connectionReady()) return;
                if (!offset) QTimer::singleShot(250,self,[self,generation,next=page.cursor] {
                    if (self) self->watchNativeProfiles(generation,next);
                });
                bool changed=false;
                for (const auto& person:page.profiles) {
                    const auto id=QString::fromStdString(person.userID);
                    const auto url=QString::fromStdString(person.avatarURL);
                    if (id==owner) {
                        if (!url.isEmpty() && self->selfProfile_.avatarUrl!=url) {
                            self->selfProfile_.userId=owner;
                            self->selfProfile_.avatarUrl=url;
                            emit self->selfProfileChanged();
                            if (!self || self->connectionGeneration_!=generation) return;
                        }
                        continue;
                    }
                    if (!self->acceptedFriendIds_.contains(id)) continue;
                    if (person.online!=self->onlinePeers_.contains(id)) {
                        if (person.online) self->onlinePeers_.insert(id);
                        else self->onlinePeers_.remove(id);
                        changed=true;
                    }
                    for (auto contact:self->state_.contacts()) {
                        if (contact.userId!=id || url.isEmpty() || contact.avatarUrl==url) continue;
                        contact.avatarUrl=url;
                        self->state_.upsertContact(contact);
                        self->persistContact(contact);
                        changed=true;
                        break;
                    }
                }
                if (!offset && self && self->connectionReady()) {
                    self->refreshNativePreferences();
                    if (self) self->refreshNativeUnread(generation);
                }
                if (changed && self) emit self->stateChanged();
            },
            [self,generation,offset](IM::SendError,const std::string&) {
                if (self && !offset) QTimer::singleShot(5000,self,[self,generation] {
                    if (self) self->watchNativeProfiles(generation);
                });
            }
        });
    }
}

// 跟随现有账号订阅，不在收件或持久化队列上等待。服务快照落后于本机时
// 保留新消息的未读；这里不打开会话，也不会向服务提交已读。
void RemoteIMApplication::refreshNativeUnread(quint64 generation, std::string cursor) {
    if (!nativeChat_ || generation != connectionGeneration_ || !connectionReady()) return;
    if (cursor.empty() && (!unreadCursors_.isEmpty() ||
            (unreadRefresh_.isValid() && !unreadRefresh_.hasExpired(2000)))) return;
    if (!state_.hasUnreadPeers() && std::none_of(groupUnreadCounts_.cbegin(), groupUnreadCounts_.cend(),
            [](int n) { return n > 0; })) {
        unreadCursors_.clear();
        return;
    }
    const auto key = QString::fromStdString(cursor);
    if (unreadCursors_.contains(key)) {
        unreadCursors_.clear();
        return;
    }
    unreadCursors_.insert(key);
    unreadRefresh_.start();
    const QPointer<RemoteIMApplication> self(this);
    im_->Conversations().GetConversationList(cursor, 50, {
        [self,generation](const auto& page) {
            if (!self || self->connectionGeneration_ != generation) return;
            bool changed = false;
            for (const auto& row : page.items) {
                const auto room = QString::fromStdString(row.conversationID);
                const auto latest = QString::fromStdString(row.lastMessage.messageID);
                if (row.unreadCount > INT_MAX || !latest.startsWith("mi_")) continue;
                const int count = static_cast<int>(row.unreadCount);
                if (room.startsWith("direct:")) {
                    changed |= self->state_.reconcileUnread(room.mid(7), latest, count);
                } else if (room.startsWith("group:")) {
                    const auto group = room.mid(6);
                    if (count >= self->groupUnreadCount(group)) continue;
                    const auto rows = self->groupMessages_.value(group);
                    const auto tail = std::find_if(rows.crbegin(), rows.crend(), [](const auto& item) {
                        return item.id.startsWith("mi_");
                    });
                    if (tail == rows.crend() || tail->id != latest) continue;
                    self->groupUnreadCounts_[group] = count;
                    changed = true;
                }
            }
            if (page.isFinished || page.nextCursor.empty()) self->unreadCursors_.clear();
            else QTimer::singleShot(0, self, [self,generation,next=page.nextCursor] {
                if (self) self->refreshNativeUnread(generation, next);
            });
            if (changed) emit self->stateChanged();
        },
        [self,generation](IM::SendError, const std::string&) {
            if (self && self->connectionGeneration_ == generation) self->unreadCursors_.clear();
        }
    });
}

void RemoteIMApplication::refreshNativePreferences() {
    const auto version=++preferenceGeneration_;
    const auto gen=connectionGeneration_;
    QPointer<RemoteIMApplication> self(this);
    im_->Conversations().GetPreferences({[self,version,gen](const auto& rows) {
        if (!self || version!=self->preferenceGeneration_ || gen!=self->connectionGeneration_) return;
        QSet<QString> pin, mute;
        for (const auto& item:rows) {
            const auto room=QString::fromStdString(item.room);
            if (item.pinned) pin.insert(room);
            if (item.muted) mute.insert(room);
        }
        if (self->pinnedRooms_==pin && self->mutedRooms_==mute) return;
        self->pinnedRooms_=pin;
        self->mutedRooms_=mute;
        emit self->stateChanged();
    },{}});
}

void RemoteIMApplication::changePreference(const QString& id, bool group, bool pin) {
    if (!nativeChat_ || !connectionReady()) return;
    const auto room=(group ? QStringLiteral("group:") : QStringLiteral("direct:"))+id;
    QPointer<RemoteIMApplication> self(this);
    const auto gen=connectionGeneration_;
    im_->Conversations().SetPreferences(group?"":id.toStdString(),group?id.toStdString():"",
        pin?std::optional<bool>(!pinned(room)):std::nullopt, pin?std::nullopt:std::optional<bool>(!muted(room)),{
            [self,gen](bool){if (self && self->connectionGeneration_==gen) self->refreshNativePreferences();},
            [self,gen](IM::SendError,const std::string&) {
                if (self && self->connectionGeneration_==gen) emit self->errorMessage(tr("会话设置未保存"));
            }});
}

bool RemoteIMApplication::recallEligible(const QString& id, const QString& text, qint64 created) const {
    if (text == tr("消息已撤回")) return false;
    if (nativeChat_) return id.startsWith("mi_");
    const auto age = QDateTime::currentMSecsSinceEpoch() - created;
    return client_->supportsRecall() && id.lastIndexOf('#') > 0 && age >= 0 && age <= 120000;
}

bool RemoteIMApplication::canRecall(const RemoteIMMessage& row) const {
    return row.direction == RemoteIMMessageDirection::Outgoing && row.status == RemoteIMMessageStatus::Sent &&
           row.fromUserId == state_.ownerUserId() && recallEligible(row.id, row.text, row.createdAtMillis);
}

bool RemoteIMApplication::canRecall(const RemoteIMGroupMessage& row) const {
    return row.fromSelf && !row.pending && !row.failed && row.senderId == state_.ownerUserId() &&
           recallEligible(row.id, row.text, row.createdAtMillis);
}

void RemoteIMApplication::recallMessage(const QString& id, const QString& peer, const QString& group) {
    // Re-check the canonical row when the popup closes. A stale action must not cross sessions.
    if (!connectionReady() || peer.isEmpty() == group.isEmpty()) return;
    bool allowed = false;
    if (group.isEmpty()) {
        state_.forEachMessageWith(peer, [&](const auto& row) {
            if (row.id == id) allowed = canRecall(row);
        });
    } else {
        for (const auto& row : groupMessages_.value(group))
            if (row.id == id) allowed = canRecall(row);
    }
    if (!allowed) {
        emit errorMessage(tr("未能撤回消息，请检查发送时间"));
        return;
    }
    if (nativeChat_) { recallNative(id, group); return; }
    const auto generation = connectionGeneration_;
    const QPointer<RemoteIMApplication> self(this);
    client_->recallMessage(peer, group, id, [self, generation, id, group, peer](bool ok, const QString&) {
        if (!self || self->connectionGeneration_ != generation) return;
        if (ok) self->applyRecall(id, group, {}, peer);
        else emit self->errorMessage(tr("未能撤回消息，请检查网络和发送时间"));
    });
}

void RemoteIMApplication::recallNative(const QString& id,const QString& group) {
    if (!nativeChat_ || !connectionReady() || !id.startsWith("mi_")) return;
    const auto gen=connectionGeneration_;
    QPointer<RemoteIMApplication> self(this);
    im_->Messages().RevokeMessage(id.toStdString(), {
        [self,gen,id,group](bool) {
            if (self && self->connectionGeneration_==gen) self->applyRecall(id,group,{});
        },
        [self,gen](IM::SendError,const std::string&) {
            if (self && self->connectionGeneration_==gen) emit self->errorMessage(tr("未能撤回消息，请检查网络和发送时间"));
        }});
}

void RemoteIMApplication::applyRecall(const QString& id, const QString& group, std::function<void(bool)> saved,
                                      const QString& peer) {
    const auto gen=connectionGeneration_;
    QPointer<RemoteIMApplication> self(this);
    // One TIM envelope can span several #element rows. Native IDs remain exact.
    const auto prefix = nativeChat_ ? QString() : id.left(id.lastIndexOf('#') + 1);
    if (!nativeChat_ && prefix.isEmpty()) return;
    queuePrivateMutation([id,group,peer](LocalMessageDatabase& writer){return writer.redactMessage(id,group,peer);},
        [self,gen,id,group,peer,prefix,saved](const auto& result) {
            if (!self || self->connectionGeneration_!=gen) return;
            if (result.ok) {
                if (group.isEmpty()) {
                    if (prefix.isEmpty()) self->state_.redactMessage(id);
                    else {
                        const auto rows = self->state_.messagesWith(peer);
                        for (const auto& row : rows)
                            if (row.id.startsWith(prefix)) self->state_.redactMessage(row.id);
                    }
                    emit self->stateChanged();
                } else {
                    for (auto& row:self->groupMessages_[group]) if (row.id == id ||
                            (!prefix.isEmpty() && row.id.startsWith(prefix))) {
                        row.text=tr("消息已撤回");
                        row.mediaPath.clear(); row.mediaKind.clear(); row.mediaName.clear(); row.durationSeconds=0;
                    }
                    emit self->groupsChanged();
                }
            }
            if (saved) saved(result.ok);
        });
}

// The desktop sends an explicitly selected image/file. No microphone or
// second media uploader is introduced for group conversations.
void RemoteIMApplication::sendGroupAttachment(const QString& group,const QString& path) {
    if (!nativeChat_ || !connectionReady() || group.isEmpty() || group!=selectedGroupId_) return;
    const QFileInfo file(path);
    const bool image=QStringList{"jpg","jpeg","png","gif","webp"}.contains(file.suffix().toLower());
    // Reject oversized media before hashing or opening the upload.
    if (!file.isFile() || file.size()<1 || file.size()>(image ? 28 : 100)*1024*1024) {
        emit errorMessage(image ? tr("请选择不超过 28 MB 的图片") : tr("请选择不超过 100 MB 的文件"));
        return;
    }
    auto draft=image?IM::IMessageManager::CreateImageMessage(path.toStdString()):
        IM::IMessageManager::CreateFileMessage(path.toStdString(),file.fileName().toStdString());
    draft.fileName=file.fileName().toStdString();
    draft.sizeBytes=file.size();
    const auto gen=connectionGeneration_;
    const QPointer<RemoteIMApplication> self(this);
    im_->Messages().SendMessage(std::move(draft),{},group.toStdString(),{
        [self,gen,group,path,image](const IM::SendReceipt& receipt) {
            if (!self || self->connectionGeneration_!=gen) return;
            RemoteIMGroupMessage row;
            row.id=QString::fromStdString(receipt.messageID);
            row.senderId=self->state_.ownerUserId();
            row.groupId=group;
            row.fromSelf=true;
            row.text=row.mediaName=QFileInfo(path).fileName();
            row.mediaPath=path;
            row.mediaKind=image?"image":"file";
            row.createdAtMillis=receipt.timestampMillis;
            self->ingestGroupMessages({row},false);
        },
        [self,gen](IM::SendError,const std::string&) {
            if (self && self->connectionGeneration_==gen) emit self->errorMessage(tr("群附件未确认送达"));
        },{}});
}

// Local pages still use their own ordered reader. A remote page has an opaque
// cursor and is advanced only after its complete batch is persisted.
void RemoteIMApplication::syncNativeGroup(const QString& group,bool earlier,HistoryPageCompletion done,
                                           std::shared_ptr<std::atomic_bool> canceled) {
    if (nativeLoading_.contains(group) || !connectionReady()) {
        if (done) done(0,QStringLiteral("busy"));
        return;
    }
    nativeLoading_.insert(group);
    const auto gen=connectionGeneration_,epoch=groupHistoryEpochs_.value(group);
    const auto owner=state_.ownerUserId();
    const QPointer<RemoteIMApplication> self(this);
    const auto current=[self,group,gen,epoch] {
        return self && self->connectionGeneration_==gen && self->groupHistoryEpochs_.value(group)==epoch &&
            self->connectionReady();
    };
    const auto finish=[self,group,current,done](int count,const QString& error) {
        if (current()) self->nativeLoading_.remove(group);
        if (self && done) done(count,error);
    };
    IM::HistoryOption query;
    query.groupID=group.toStdString();
    query.count=20;
    if (earlier) query.before=nativeBefore_.value(group).toStdString();
    im_->Messages().GetHistoryMessageList(query,{
        [=](const IM::Page<IM::ReceivedMessage>& page) {
            if (!current() || (canceled && canceled->load())) return finish(0,"canceled");
            struct PageWork { QList<RemoteIMGroupMessage> rows; int remaining=1; bool failed=false; };
            auto work=std::make_shared<PageWork>();
            const auto next=QString::fromStdString(page.nextCursor);
            auto completed=[=](bool ok) {
                if (!ok) work->failed=true;
                if (--work->remaining) return;
                if (!current() || (canceled && canceled->load())) return finish(0,"canceled");
                if (work->failed) return finish(0,"history_unavailable");
                self->ingestGroupMessages(work->rows,false,[=](bool saved) {
                    if (saved && current() && (earlier || !self->nativeBefore_.contains(group)))
                        self->nativeBefore_[group]=next;
                    finish(saved ? int(work->rows.size()) : 0,saved ? QString() : QStringLiteral("history_unavailable"));
                },canceled);
            };
            for (const auto& item:page.items) {
                if (item.groupID!=group.toStdString() || item.content.kind==IM::MessageKind::Custom) {
                    work->failed=true; break;
                }
                RemoteIMGroupMessage row;
                row.id=QString::fromStdString(item.messageID);
                row.groupId=group;
                row.senderId=QString::fromStdString(item.sender);
                row.fromSelf=row.senderId==owner;
                row.createdAtMillis=item.timestampMillis;
                row.text=QString::fromStdString(item.content.text);
                if (item.recalled) {
                    ++work->remaining;
                    self->applyRecall(row.id,group,completed);
                } else if (item.fileEnvelope.empty()) work->rows.append(row);
                else {
                    const auto name=QString::fromStdString(item.content.fileName);
                    const auto root=QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
                    if (root.isEmpty() || name.isEmpty() || name!=QFileInfo(name).fileName() || name=="." || name=="..") {
                        work->failed=true; break;
                    }
                    row.mediaName=name;
                    if (row.text.isEmpty()) row.text=name;
                    row.mediaPath=root+"/ChatFiles/"+RemoteChatMedia::digest(owner.toUtf8()+'/'+row.id.toUtf8())+'/'+name;
                    row.durationSeconds=int(item.content.duration);
                    row.mediaKind=item.content.kind==IM::MessageKind::Sound?"voice":item.content.kind==IM::MessageKind::Image?
                        "image":item.content.kind==IM::MessageKind::Video?"video":"file";
                    ++work->remaining;
                    MaiIM::DownloadFile(self->nativePost_,RemoteChatMedia::objects(self),item.fileEnvelope,
                        row.mediaPath.toStdString(),[work,completed,row](bool ok) {
                            if (ok) work->rows.append(row);
                            completed(ok);
                        });
                }
            }
            completed(true);
        },[finish](auto,const auto&){finish(0,"history_unavailable");}});
}
