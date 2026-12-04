// 文件作用：普通 IM 工具卡的 Android 宿主协调；共享 C++ 核心唯一负责 wire 校验和归并。
package com.kongshang.maichat;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.HashSet;
import java.util.Set;
import java.util.function.BooleanSupplier;
import java.util.function.Supplier;
import org.json.JSONObject;

/** 所有调用由控制器的同一个历史 writer 串行执行；先持久化，再把回执交给 UI。 */
final class AndroidRemoteToolEvents implements AutoCloseable {
    static final class RestoreBudgetException extends IllegalStateException {
        RestoreBudgetException() { super("Tool display baseline exceeds the recoverable window"); }
    }
    interface Engine extends AutoCloseable {
        NativeRemoteToolEvents.Result processFrame(String scope, String peer, byte[] raw, long now);
        NativeRemoteToolEvents.Result restoreCard(String scope, String peer, String json);
        void clear();
        @Override void close();
    }
    static final class Publication {
        final RemoteIMMessage message;
        final boolean inserted, live;
        Publication(RemoteIMMessage message, boolean inserted, boolean live) {
            this.message = message; this.inserted = inserted; this.live = live;
        }
    }
    private final AndroidChatHistoryStore store;
    private final Supplier<Engine> factory;
    private Engine engine;
    private String restoredScope = "";
    // 只记 Core 中成功种入的未完成基线；已完成项会移除，集合受 Core 活跃卡片上限约束。
    private final Set<String> seededActiveCards = new HashSet<>();

    AndroidRemoteToolEvents(AndroidChatHistoryStore store) {
        this(store, () -> {
            NativeRemoteToolEvents nativeEvents = new NativeRemoteToolEvents();
            return new Engine() {
                @Override public NativeRemoteToolEvents.Result processFrame(String scope, String peer, byte[] raw, long now) {
                    return nativeEvents.processFrame(scope, peer, raw, now);
                }
                @Override public NativeRemoteToolEvents.Result restoreCard(String scope, String peer, String json) {
                    return nativeEvents.restoreCard(scope, peer, json);
                }
                @Override public void clear() { nativeEvents.clear(); }
                @Override public void close() { nativeEvents.close(); }
            };
        });
    }
    AndroidRemoteToolEvents(AndroidChatHistoryStore store, Supplier<Engine> factory) {
        this.store = store; this.factory = factory;
    }

    List<Publication> ingest(String owner, String scope, String peer, byte[] raw, String remoteId,
            long createdAt, long now, BooleanSupplier current) throws Exception {
        List<Publication> publications = new ArrayList<>();
        if (!current.getAsBoolean() || scope.isEmpty() || owner.equals(peer) || peer.isEmpty()
                || raw == null || raw.length > 8192) return publications;
        try {
            publications.addAll(restore(owner, scope, now, current));
            if (!current.getAsBoolean()) { reset(); return new ArrayList<>(); }
            NativeRemoteToolEvents.Result merged = engine.processFrame(scope, peer, raw, now);
            if (!current.getAsBoolean()) { reset(); return new ArrayList<>(); }
            if ("LimitExceeded".equals(merged.status)) throw new RestoreBudgetException();
            if (!merged.updated() && !"Partial".equals(merged.status)) return publications;
            store.persistToolFrame(owner, scope, peer, raw, remoteId, createdAt, now, current);
            if (!current.getAsBoolean()) { reset(); return new ArrayList<>(); }
            if (merged.updated()) apply(owner, scope, peer, raw, createdAt, merged, true, current, publications);
            return current.getAsBoolean() ? publications : new ArrayList<>();
        } catch (Exception failure) { reset(); throw failure; }
    }

    List<Publication> restore(String owner, String scope, long now, BooleanSupplier current) throws Exception {
        List<Publication> publications = new ArrayList<>();
        if (!current.getAsBoolean() || scope.isEmpty()) return publications;
        if (engine == null) engine = factory.get();
        if (scope.equals(restoredScope)) return publications;
        engine.clear();
        seededActiveCards.clear();
        try {
            for (RemoteIMMessage card : store.loadToolCards(owner, scope)) {
                if (!current.getAsBoolean()) { reset(); return new ArrayList<>(); }
                NativeRemoteToolEvents.Result restored = engine.restoreCard(scope, card.fromUserId(), card.toolCardJson());
                if ((restored.updated() || "Duplicate".equals(restored.status))
                        && !new JSONObject(card.toolCardJson()).optBoolean("completed")) seededActiveCards.add(card.id());
            }
            for (AndroidChatHistoryStore.ToolFrame frame : store.loadToolFrames(owner, scope, now)) {
                if (!current.getAsBoolean()) { reset(); return new ArrayList<>(); }
                byte[] raw = frame.json.getBytes(StandardCharsets.UTF_8);
                NativeRemoteToolEvents.Result merged = engine.processFrame(scope, frame.peer, raw, frame.receivedAtMs);
                if (!current.getAsBoolean()) { reset(); return new ArrayList<>(); }
                if (merged.updated()) apply(owner, scope, frame.peer, raw, frame.createdAtMs, merged, false, current, publications);
            }
            restoredScope = scope;
            return publications;
        } catch (Exception failure) { reset(); throw failure; }
    }

    private void apply(String owner, String scope, String peer, byte[] raw, long createdAt,
            NativeRemoteToolEvents.Result merged, boolean live, BooleanSupplier current,
            List<Publication> publications) throws Exception {
        if (!current.getAsBoolean() || merged.cardJson == null || merged.cardKey == null || merged.cardKey.isEmpty()) return;
        // 仅从 canonical JSON 建立显示 DTO；SDK cloud metadata 不得带入审批、附件或引用。
        JSONObject card = new JSONObject(merged.cardJson);
        RemoteIMMessage previous = store.findQuotedMessage(owner, peer, merged.cardKey, scope);
        if (previous != null) {
            JSONObject baseline = new JSONObject(previous.toolCardJson());
            // Core 恢复窗口之外的未完成卡不能由缺少旧输出的候选覆盖。不能只看 isNewCard：
            // 一次拒绝后下一条候选可能不再是 new；明确记录成功恢复的基线才可继续累积。
            if (!baseline.optBoolean("completed") && baseline.getLong("sequence") < card.getLong("sequence")
                    && !seededActiveCards.contains(merged.cardKey)) throw new RestoreBudgetException();
        }
        RemoteIMMessage message = new RemoteIMMessage(merged.cardKey, "", peer, owner, "[工具] " + card.optString("title"),
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED,
            createdAt > 0 ? createdAt : card.optLong("createdAtMs"), null, null, null, null, RemoteIMOrigin.MACHINE);
        message.setToolCard(scope, merged.cardJson);
        String transferId = new JSONObject(new String(raw, StandardCharsets.UTF_8)).getString("transferId");
        AndroidChatHistoryStore.ToolCardReceipt receipt = store.upsertToolCard(owner, scope, peer, transferId, message, current);
        if (receipt.applied) {
            if (card.optBoolean("completed")) seededActiveCards.remove(merged.cardKey);
            else seededActiveCards.add(merged.cardKey);
        }
        if (receipt.applied && current.getAsBoolean()) publications.add(new Publication(receipt.message, receipt.inserted, live));
    }

    void reset() { restoredScope = ""; seededActiveCards.clear(); if (engine != null) engine.clear(); }
    @Override public void close() { restoredScope = ""; seededActiveCards.clear(); if (engine != null) engine.close(); engine = null; }
}
