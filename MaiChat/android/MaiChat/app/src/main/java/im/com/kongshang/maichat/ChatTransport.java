package com.kongshang.maichat;

import java.util.concurrent.CompletableFuture;
import java.util.function.BooleanSupplier;

// A single selected ordinary route owns a draft. Completion never authorizes
// another submission. A poll receipt must wait for the actual database commit.
public interface ChatTransport {
    // Before login, after revocation and on SDK failure there is no authorized route.
    ChatTransport UNAVAILABLE = new ChatTransport() {
        @Override public void sendMessage(RemoteIMMessage draft, RemoteIMClient.SendCompletion done) {
            done.onError(-1, "普通聊天通道不可用");
        }
        @Override public void sendMessage(RemoteIMGroupMessage draft, RemoteIMClient.SendCompletion done) {
            done.onError(-1, "群聊通道不可用");
        }
        @Override public boolean ready() { return false; }
    };
    default boolean ready() { return true; }
    // Optional capabilities are bound to the same ordinary login as send/poll.
    default ChatRooms rooms() { return null; }
    // Tencent can recall ordinary messages without implementing MaiIM room management.
    default boolean supportsRecall() { return rooms() != null; }
    default CompletableFuture<Void> recallMessage(String peer, String group, String id) {
        ChatRooms nativeRooms = rooms();
        if (nativeRooms != null) return nativeRooms.recall(id);
        CompletableFuture<Void> failed = new CompletableFuture<>();
        failed.completeExceptionally(new UnsupportedOperationException("Recall unavailable"));
        return failed;
    }
    // Relay packets have a separate C2C ingress. A missing handler must not
    // acknowledge them, render their JSON or retry through a different SDK.
    default void sendRelay(String owner, String peer, String id, String payload,
                           BooleanSupplier current, RemoteIMClient.SendCompletion completion) {
        completion.onError(-1, "当前线路不支持会话转交");
    }
    interface Receiver {
        default CompletableFuture<Boolean> receiveRelay(String owner, String peer, String payload, long created) {
            return CompletableFuture.completedFuture(false);
        }
        void onIncomingMessage(RemoteIMMessage message);
        default void onIncomingMessage(RemoteIMMessage message, RemoteIMClient.IncomingTicket ticket) {
            onIncomingMessage(message);
        }
        default java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> persistRawMetadata(RemoteIMIngress.Metadata metadata) {
            java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> failed = new java.util.concurrent.CompletableFuture<>();
            failed.completeExceptionally(new IllegalStateException("No ordinary history writer is attached")); return failed;
        }
        default void onRawPersistenceFailure(RemoteIMIngress.Scope scope) { }
        default void onIncomingGroupText(String ownerUserId, RemoteIMGroupMessage message) {}
        // An adapter requiring durable receipts must never treat a missing
        // history writer as successful delivery.
        default CompletableFuture<Boolean> persist(RemoteIMMessage direct, BooleanSupplier current) {
            return CompletableFuture.completedFuture(false);
        }
        default CompletableFuture<Boolean> persist(String owner, RemoteIMGroupMessage group, BooleanSupplier current) {
            return CompletableFuture.completedFuture(false);
        }
        default void onChatConnection(ChatRooms owner, boolean online) {}
        default void onRoomChanges(ChatRooms owner) {}
        default void onDirectory(ChatRooms owner, java.util.Map<String,String> avatars,
                java.util.Map<String,RemoteIMClient.PresenceStatus> status) {}
        default CompletableFuture<Boolean> recall(String login, String peer, String group, String id,
                String sender, long created, BooleanSupplier current) { return CompletableFuture.completedFuture(false); }
        default void unavailable(String message) {}
    }
    void sendMessage(RemoteIMMessage draft, RemoteIMClient.SendCompletion done);
    void sendMessage(RemoteIMGroupMessage draft, RemoteIMClient.SendCompletion done);
    default void sendActivity(String peerId, RemoteIMActivitySignal signal) {}
    default void start() {}
    default void stop() {}
}
