package com.kongshang.maichat;

import java.util.List;
import java.util.concurrent.CompletableFuture;

// Typed account-scoped room operations. No credentials or transport names leave the adapter.
interface ChatRooms {
    final class Flags {
        static final Flags NONE = new Flags(false, false);
        final boolean pinned, muted;
        Flags(boolean pinned, boolean muted) { this.pinned = pinned; this.muted = muted; }
    }
    final class Page {
        final List<RemoteIMGroupMessage> messages;
        final String before;
        Page(List<RemoteIMGroupMessage> messages, String before) { this.messages = messages; this.before = before; }
    }
    // Immutable local snapshot. Counts are returned only for matched snapshots.
    final class Unread {
        final boolean group;
        final String id, lastId;
        final int count;
        Unread(boolean group, String id, String lastId, int count) {
            this.group = group;
            this.id = id;
            this.lastId = lastId;
            this.count = count;
        }
    }
    CompletableFuture<java.util.Map<Unread, Integer>> unreadCounts(List<Unread> targets,
            java.util.function.BooleanSupplier active);
    void observe(List<String> users);
    void reconnect();
    // The selected route owns the server ID namespace. A delivery receipt
    // cannot advance a read cursor or substitute for a visible conversation.
    boolean acceptsReadId(String remoteId);
    CompletableFuture<Void> markRead(boolean group, String id, String through,
                                     java.util.function.BooleanSupplier visible);
    Flags flags(boolean group, String id);
    CompletableFuture<Void> preference(boolean group, String id, boolean pin, boolean value);
    CompletableFuture<Void> avatar(String url, java.util.function.BooleanSupplier current);
    CompletableFuture<List<RemoteIMGroup>> groups();
    CompletableFuture<RemoteIMGroup> create(String name, List<String> members);
    CompletableFuture<List<String>> members(String group);
    CompletableFuture<Void> invite(String group, List<String> members);
    CompletableFuture<Void> dismiss(String group);
    CompletableFuture<Void> mute(String group, String member, int seconds);
    CompletableFuture<Void> recall(String id);
    CompletableFuture<Page> history(String group, String before, java.util.function.BooleanSupplier current);
}
