package com.kongshang.maichat;

import java.io.File;
import java.util.List;
import java.util.Map;

// Application-facing contracts. The ordinary client owns the existing
// ingress fence; Studio transports never feed that history or its unread count.
public interface RemoteIMClient extends ChatTransport {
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

    public interface Listener extends ChatTransport.Receiver {
        // Account and Studio events remain active when ordinary chat is switched.
        default boolean acceptsOrdinary() { return true; }
        // Tencent's notification carries only the server ID. Resolve it within this login's history.
        default void onOrdinaryRecall(String owner, String id, java.util.function.BooleanSupplier current) {}
        default void onStudio(String login, String sender, StudioFrame frame, StudioInbox.Download download) {}
        void onConnectionStateChanged(ConnectionState state, String detail);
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

    long ingressLoginEpoch();
    boolean isIngressScopeCurrent(RemoteIMIngress.Scope scope);
    void connect(int sdkAppId, String userId, String userSig);
    void disconnect(OperationCompletion completion);
    void destroy();
    boolean isLoggedIn();
    @Override default boolean ready() { return isLoggedIn(); }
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
