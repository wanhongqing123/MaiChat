// Existing ordinary canonical-card entry/state, now a thin data adapter. All
// card/field View composition belongs to the one MessageToolCardView renderer;
// actual IM and Creator message paths bind MessageRowView directly.
package com.kongshang.maichat;

import android.content.Context;
import java.util.HashMap;
import java.util.Map;

final class RemoteIMToolCardView extends MessageToolCardView {
    static final class State {
        boolean expanded;
        final Map<String, Integer> limits = new HashMap<>();
    }
    private final Adapter adapter;
    RemoteIMToolCardView(Context context, RemoteIMToolCard card, State state) { this(context, new Adapter(card, state)); }
    private RemoteIMToolCardView(Context context, Adapter adapter) {
        super(context, adapter); this.adapter = adapter; adapter.view = this; setCard(adapter.card);
    }
    void setCard(RemoteIMToolCard card) { adapter.card = card; bind(adapter.presentation()); }
    private static final class Adapter implements MessageToolCardView.Events {
        RemoteIMToolCard card;
        final State state;
        RemoteIMToolCardView view;
        Adapter(RemoteIMToolCard card, State state) { this.card = card; this.state = state; }
        MessagePresentation.Tool presentation() {
            MessagePresentation.Scope scope = new MessagePresentation.Scope("", 0, MessagePresentation.Channel.PRIVATE_IM, card.peerId, "", "");
            MessagePresentation.Source source = new MessagePresentation.Source(scope, card.key, "", card.scopeKey, card.key, "", "", "", card.taskId, "");
            return RemoteIMMessagePresentation.tool(source, card.key, card, state);
        }
        @Override public void disclosure(MessagePresentation.Tool value, boolean expanded) {
            state.expanded = expanded; view.bind(presentation());
        }
        @Override public void more(MessagePresentation.Tool value, MessagePresentation.ToolField field, boolean restart) {
            state.limits.put(field.name, restart ? 8192 : state.limits.getOrDefault(field.name, 8192) + 8192); view.bind(presentation());
        }
        @Override public void autoRead(MessagePresentation.Tool value, MessagePresentation.ToolField field) {
            throw new UnsupportedOperationException("Canonical values are already owned, read-only field snapshots");
        }
    }
}
