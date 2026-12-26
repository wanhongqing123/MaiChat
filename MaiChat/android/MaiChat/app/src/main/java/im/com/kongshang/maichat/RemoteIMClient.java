package com.kongshang.maichat;

import java.io.File;
import java.util.List;
import java.util.Map;

// Application-facing contracts. The ordinary client owns the existing
// ingress fence; Studio transports never feed that history or its unread count.
public interface RemoteIMClient {
    /** 原始 SDK 身份、实际 DB 首写回执与后续就绪回调共用的票据；不持有路由队列。 */
    public static final class IncomingTicket {
        public final RemoteIMIngress.Metadata metadata;
        public final java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> stored;
        // Delivery is scoped to the IM history row. No agent receives a copy.
        IncomingTicket(RemoteIMIngress.Metadata metadata, RemoteIMIngress.Registration registration) {
            this.metadata = metadata;
            this.stored = registration.persisted;
        }
    }
    public enum ConnectionState {
        DISCONNECTED,
        CONNECTING,
        CONNECTED,
        FAILED
    }

    public enum PresenceStatus {
        UNKNOWN,
        ONLINE,
        OFFLINE
    }

    public interface Listener {
        default void onStudio(String login, String sender, StudioFrame frame, StudioInbox.Download download) {}
        void onConnectionStateChanged(ConnectionState state, String detail);
        void onIncomingMessage(RemoteIMMessage message);
        default void onIncomingMessage(RemoteIMMessage message, IncomingTicket ticket) {
            onIncomingMessage(message);
        }
        default java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> persistRawMetadata(RemoteIMIngress.Metadata metadata) {
            java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> failed = new java.util.concurrent.CompletableFuture<>();
            failed.completeExceptionally(new IllegalStateException("No ordinary history writer is attached")); return failed;
        }
        default void onRawPersistenceFailure(RemoteIMIngress.Scope scope) { }
        default void onIncomingActivity(String sender, String recipient, RemoteIMActivitySignal signal) { }
        // Keep custom tool frames separate from ordinary IM storage and media downloads.
        default void onIncomingToolFrame(RemoteIMIngress.Scope scope, String peer, byte[] raw,
                String remoteId, long createdAtMillis) { }
        default void onIncomingToolFrame(RemoteIMIngress.Scope scope, String peer, byte[] raw,
                String remoteId, long createdAtMillis, java.util.function.BooleanSupplier earliestGuard) {
            if (earliestGuard != null && earliestGuard.getAsBoolean())
                onIncomingToolFrame(scope, peer, raw, remoteId, createdAtMillis);
        }
        // SDK 原始回调入队前捕获宿主撤销边界；不能等 SDK/main 队列排空后再取新代际。
        default java.util.function.BooleanSupplier captureToolFrameGuard(RemoteIMIngress.Scope scope, String peer) {
            return () -> true;
        }
        default void onVideoMediaUpdated(
                String sender, String recipient, String remoteId, RemoteIMVideoAttachment attachment) {}
        void onProfilesUpdated(List<RemoteIMContact> contacts);
        default void onProfilesUpdated(List<RemoteIMContact> contacts, long selfRevision) {
            onProfilesUpdated(contacts);
        }
        default void onSelfProfileUpdated(SelfProfile profile) { }
        void onPresenceUpdated(Map<String, PresenceStatus> statuses);
        default void onGroupMembershipChanged() { }
        default void onIncomingGroupText(String ownerUserId, RemoteIMGroupMessage message) { }
    }

    public interface SendCompletion {
        void onSuccess(String remoteId, long createdAtMillis);
        void onError(int code, String message);
    }

    public interface OperationCompletion {
        void onSuccess();
        void onError(int code, String message);
    }

    public static final class SelfProfile {
        public final String imUserId, nickname, avatarUrl;
        final long loginEpoch, readRevision;
        SelfProfile(String imUserId, String nickname, String avatarUrl, long loginEpoch, long readRevision) {
            this.imUserId = imUserId;
            this.nickname = nickname;
            this.avatarUrl = avatarUrl;
            this.loginEpoch = loginEpoch;
            this.readRevision = readRevision;
        }
    }

    public interface SelfProfileCompletion {
        void onSuccess(SelfProfile profile);
        void onError(int code, String message);
    }

    public interface FriendRequestsCompletion {
        void onSuccess(List<RemoteIMFriendRequest> requests);
        void onError(int code, String message);
    }

    public interface FriendListCompletion {
        void onSuccess(List<String> userIds);
        void onError(int code, String message);
    }

    public interface GroupCreationCompletion {
        void onCreated(RemoteIMGroup group, boolean activated, String activationError);
        void onError(int code, String message);
    }

    public interface GroupsCompletion {
        void onSuccess(List<RemoteIMGroup> groups);
        void onError(int code, String message);
    }

    public interface GroupProfilesCompletion {
        void onSuccess(Map<String, String> displayNames);
    }

    // ChatState creates and persists a stable outgoing row. Media text is
    // its list preview, not a second text message or an implicit caption.
    default void sendMessage(RemoteIMMessage draft, SendCompletion done) {
        String peer = draft.toUserId();
        RemoteIMQuote quote = draft.quote();
        RemoteIMOrigin origin = draft.origin();
        String kind = draft.imageAttachment() != null ? "image" : draft.fileAttachment() != null ? "file"
            : draft.voiceAttachment() != null ? "voice" : draft.videoAttachment() != null ? "video"
            : draft.approvalDecision() != null ? "custom" : "text";
        if (draft.direction() != RemoteIMMessage.Direction.OUTGOING
                || !IMClients.supportsOrdinary("direct", kind)) {
            done.onError(-1, "当前会话不支持此消息类型");
            return;
        }
        switch (kind) {
            case "image":
                sendImage(peer, draft.imageAttachment().localPath(), origin, quote, done);
                break;
            case "file":
                RemoteIMFileAttachment file = draft.fileAttachment();
                sendFile(peer, file.localPath(), file.fileName(), origin, quote, done);
                break;
            case "voice":
                RemoteIMVoiceAttachment voice = draft.voiceAttachment();
                sendVoice(peer, voice.localPath(), voice.durationSeconds(), origin, quote, done);
                break;
            case "video": sendVideo(peer, draft.videoAttachment(), origin, quote, done); break;
            case "custom": sendApprovalDecision(peer, draft.approvalDecision(), done); break;
            default: sendText(peer, draft.text(), origin, quote, done);
        }
    }

    default void sendMessage(RemoteIMGroupMessage draft, SendCompletion done) {
        if (!IMClients.supportsOrdinary("group", "text")) {
            done.onError(-1, "当前群聊不支持此消息类型");
            return;
        }
        sendGroupText(draft.groupId(), draft.text(), done);
    }

    long ingressLoginEpoch();
    boolean isIngressScopeCurrent(RemoteIMIngress.Scope scope);
    void connect(int sdkAppId, String userId, String userSig);
    void disconnect(OperationCompletion completion);
    void destroy();
    boolean isLoggedIn();
    boolean isLoggedInAs(String userId);
    void getSelfProfile(String owner, java.util.function.BooleanSupplier current, SelfProfileCompletion completion);
    void setSelfAvatar(String owner, String avatarUrl, java.util.function.BooleanSupplier current, OperationCompletion completion);
    void setSelfAvatar(String owner, String avatarUrl, java.util.function.BooleanSupplier current, java.util.function.BooleanSupplier identity, Runnable beforeSend, OperationCompletion completion);
    void sendText(String peerId, String text, RemoteIMOrigin origin, SendCompletion completion);
    void sendText(String peerId, String text, RemoteIMOrigin origin, RemoteIMQuote quote, SendCompletion completion);
    void sendApprovalDecision(String peerId, RemoteIMApprovalDecision decision, SendCompletion completion);
    void sendImage(String peerId, String path, RemoteIMOrigin origin, SendCompletion completion);
    void sendImage(String peerId, String path, RemoteIMOrigin origin, RemoteIMQuote quote, SendCompletion completion);
    void sendVoice(String peerId, String path, int durationSeconds, RemoteIMOrigin origin, SendCompletion completion);
    void sendVoice(String peerId, String path, int durationSeconds, RemoteIMOrigin origin, RemoteIMQuote quote, SendCompletion completion);
    void sendFile(String peerId, String path, String fileName, RemoteIMOrigin origin, SendCompletion completion);
    void sendFile(String peerId, String path, String fileName, RemoteIMOrigin origin, RemoteIMQuote quote, SendCompletion completion);
    void sendVideo(String peerId, RemoteIMVideoAttachment attachment, RemoteIMOrigin origin, SendCompletion completion);
    void sendVideo(String peerId, RemoteIMVideoAttachment attachment, RemoteIMOrigin origin, RemoteIMQuote quote, SendCompletion completion);
    void clearHistory(String peerId, OperationCompletion completion);
    void requestFriend(String peerId, OperationCompletion completion);
    void friendRequests(FriendRequestsCompletion completion);
    void friendUserIds(FriendListCompletion completion);
    void decideFriendRequest(String userId, boolean accept, OperationCompletion completion);
    void deleteContact(String peerId, OperationCompletion completion);
    void refreshProfiles(List<String> userIds);
    long selfProfileReadRevision();
    boolean isSelfProfileReadRevisionCurrent(long revision);
    boolean isSelfProfileReadCurrent(SelfProfile profile);
    void refreshAndSubscribePresence(List<String> userIds);
    void sendActivity(String peerId, RemoteIMActivitySignal signal);
    void createGroup(String name, List<String> memberUserIds, GroupCreationCompletion completion);
    void joinedGroups(GroupsCompletion completion);
    void groupSenderProfiles(List<String> userIds, GroupProfilesCompletion completion);
    void sendGroupText(String groupId, String text, SendCompletion completion);
    void sendStudio(String login, String peer, byte[] payload, File file, StudioFrame frame, java.util.function.BooleanSupplier authorized, java.util.function.Consumer<Boolean> done);
}
