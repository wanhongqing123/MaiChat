// Immutable message presentation shared by IM and Creator source adapters.
// Immutable display values; no JSONObject, View, parser, filesystem or store.
package com.kongshang.maichat;

import java.util.ArrayList;
import java.util.Collections;
import java.util.EnumMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

final class MessagePresentation {
    enum Channel { PRIVATE_IM, GROUP_IM, LOCAL_AGENT, REMOTE_AGENT }
    enum Direction { INCOMING, OUTGOING }
    enum Delivery { NONE, PENDING, FAILED }
    enum Action { QUOTE, FORWARD, COPY_BODY, COPY_INFO, SAVE_MEDIA, SHARE_MEDIA, RECALL }
    enum MediaKind { IMAGE, VIDEO, VOICE, AUDIO, FILE, PDF, ARTIFACT }
    enum MediaState { READY, LOADING, REMOTE_PUBLICATION_REQUIRED, UNAVAILABLE, FAILED }
    enum MediaAction { PREVIEW, PLAY, OPEN, SAVE, SHARE, DOWNLOAD, PUBLISH_REMOTE_IMAGE, PUBLISH_VIDEO_CIRCLE, SAVE_CLOUD, SHARE_DIAGNOSTIC }
    enum DecisionKind { IM_APPROVAL, AGENT_PERMISSION, QUESTION }
    enum DecisionState { AVAILABLE, SENDING, RESOLVED, AUTO_DECLINED, FAILED }
    enum Decision { APPROVE_ONCE, APPROVE_SESSION, APPROVE_REMEMBER, DENY, ANSWER, CANCEL, OTHER }

    static final class Scope {
        final String accountId, conversationId, deviceSlot, ownerLoginId;
        final long accountGeneration;
        final Channel channel;
        Scope(String accountId, long accountGeneration, Channel channel, String conversationId,
              String deviceSlot, String ownerLoginId) {
            this.accountId = text(accountId); this.accountGeneration = accountGeneration;
            this.channel = Objects.requireNonNull(channel); this.conversationId = id(conversationId);
            this.deviceSlot = text(deviceSlot); this.ownerLoginId = text(ownerLoginId);
        }
        @Override public boolean equals(Object other) {
            if (!(other instanceof Scope)) return false;
            Scope value = (Scope) other;
            return accountGeneration == value.accountGeneration && channel == value.channel
                && accountId.equals(value.accountId) && conversationId.equals(value.conversationId)
                && deviceSlot.equals(value.deviceSlot) && ownerLoginId.equals(value.ownerLoginId);
        }
        @Override public int hashCode() {
            return Objects.hash(accountId, accountGeneration, channel, conversationId, deviceSlot, ownerLoginId);
        }
        String identity() {
            return segment(accountId) + accountGeneration + ":" + channel.name() + ":"
                + segment(conversationId) + segment(deviceSlot) + segment(ownerLoginId);
        }
        private static String segment(String value) { return value.length() + ":" + value; }
    }

    // True source identity. A child-session question can have a different Scope
    // from the parent row's visible conversation. Never send displayRowId as this ID.
    static final class Source {
        final Scope scope;
        final String messageId, transportMessageId, canonicalScope, canonicalCardKey, partId, callId, turnId, taskId, requestId;
        Source(Scope scope, String messageId, String transportMessageId, String canonicalScope, String canonicalCardKey,
               String partId, String callId, String turnId, String taskId, String requestId) {
            this.scope = Objects.requireNonNull(scope); this.messageId = text(messageId);
            this.transportMessageId = text(transportMessageId); this.canonicalScope = text(canonicalScope);
            this.canonicalCardKey = text(canonicalCardKey);
            this.partId = text(partId); this.callId = text(callId);
            this.turnId = text(turnId); this.taskId = text(taskId); this.requestId = text(requestId);
            if (this.messageId.isEmpty() && this.partId.isEmpty())
                throw new IllegalArgumentException("Source requires a real message or part identity");
        }
        @Override public boolean equals(Object other) {
            if (!(other instanceof Source)) return false;
            Source value = (Source) other;
            return scope.equals(value.scope) && messageId.equals(value.messageId)
                && transportMessageId.equals(value.transportMessageId) && canonicalScope.equals(value.canonicalScope)
                && canonicalCardKey.equals(value.canonicalCardKey)
                && partId.equals(value.partId) && callId.equals(value.callId) && turnId.equals(value.turnId)
                && taskId.equals(value.taskId) && requestId.equals(value.requestId);
        }
        @Override public int hashCode() {
            return Objects.hash(scope, messageId, transportMessageId, canonicalScope, canonicalCardKey,
                partId, callId, turnId, taskId, requestId);
        }
    }

    // View generation changes on recycle/owner replacement, not on unrelated
    // output-only updates. A tool field's own sourceRevision guards its pages.
    static final class Binding {
        final Scope visibleScope;
        final String displayRowId;
        final Source source;
        final long viewGeneration;
        Binding(Scope visibleScope, String displayRowId, Source source, long viewGeneration) {
            this.visibleScope = Objects.requireNonNull(visibleScope); this.displayRowId = id(displayRowId);
            this.source = Objects.requireNonNull(source); this.viewGeneration = viewGeneration;
        }
    }

    static abstract class Block {
        final String key;
        final Source source;
        final long revision;
        Block(String key, Source source, long revision) {
            this.key = id(key); this.source = Objects.requireNonNull(source); this.revision = revision;
        }
    }
    static final class Text extends Block {
        final String raw;
        final boolean caption, streaming, answer;
        Text(String key, Source source, long revision, String raw, boolean caption, boolean streaming) {
            this(key, source, revision, raw, caption, streaming, false);
        }
        Text(String key, Source source, long revision, String raw, boolean caption, boolean streaming, boolean answer) {
            super(key, source, revision); this.raw = text(raw); this.caption = caption; this.streaming = streaming; this.answer = answer;
        }
    }
    static final class Metadata extends Block {
        final String text;
        Metadata(String key, Source source, String text) { super(key, source, 0); this.text = text(text); }
    }
    static final class Quote extends Block {
        final String sender, digest;
        final Source target; // null means display-only or unavailable original
        Quote(String key, Source source, long revision, String sender, String digest, Source target) {
            super(key, source, revision); this.sender = text(sender); this.digest = text(digest); this.target = target;
        }
    }

    // Snapshot metadata prepared by the existing worker. It is display-only,
    // never a permission to open/copy/share a path and never a second cache.
    static final class LocalDisplay {
        final String resolvedPath;
        final boolean regular;
        final long bytes;
        LocalDisplay(String resolvedPath, boolean regular, long bytes) {
            this.resolvedPath = text(resolvedPath); this.regular = regular; this.bytes = bytes;
        }
    }
    static final class Media extends Block {
        final MediaKind kind;
        final MediaState state;
        final String attachmentId, originalPath, displayName, mimeType, note, coverPath;
        final LocalDisplay local;
        final int width, height;
        final long durationMs, receiptGeneration;
        final long expectedBytes;
        final List<MediaAction> actions;
        final boolean playing;
        Media(String key, Source source, long revision, MediaKind kind, MediaState state,
              String attachmentId, String originalPath, String displayName, String mimeType,
              LocalDisplay local, int width, int height, long durationMs, long receiptGeneration,
              String note, List<MediaAction> actions) {
            this(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, "");
        }
        Media(String key, Source source, long revision, MediaKind kind, MediaState state,
              String attachmentId, String originalPath, String displayName, String mimeType,
              LocalDisplay local, int width, int height, long durationMs, long receiptGeneration,
              String note, List<MediaAction> actions, String coverPath) {
            this(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, coverPath, false);
        }
        private Media(String key, Source source, long revision, MediaKind kind, MediaState state,
              String attachmentId, String originalPath, String displayName, String mimeType,
              LocalDisplay local, int width, int height, long durationMs, long receiptGeneration,
              String note, List<MediaAction> actions, String coverPath, boolean playing) {
            this(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, coverPath, playing, 0);
        }
        private Media(String key, Source source, long revision, MediaKind kind, MediaState state,
              String attachmentId, String originalPath, String displayName, String mimeType,
              LocalDisplay local, int width, int height, long durationMs, long receiptGeneration,
              String note, List<MediaAction> actions, String coverPath, boolean playing, long expectedBytes) {
            super(key, source, revision); this.kind = Objects.requireNonNull(kind); this.state = Objects.requireNonNull(state);
            this.attachmentId = text(attachmentId); this.originalPath = text(originalPath);
            this.displayName = text(displayName); this.mimeType = text(mimeType); this.local = local;
            this.width = width; this.height = height; this.durationMs = durationMs;
            this.receiptGeneration = receiptGeneration; this.note = text(note);
            this.actions = copy(actions);
            this.coverPath = text(coverPath);
            this.playing = playing;
            this.expectedBytes = expectedBytes;
        }
        Media withPlaying(boolean playing) {
            return new Media(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, coverPath, playing, expectedBytes);
        }
        Media withExpectedBytes(long bytes) {
            return new Media(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, coverPath, playing, bytes);
        }
        Media withActions(List<MediaAction> actions) {
            return new Media(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, coverPath, playing, expectedBytes);
        }
        Media withMetadata(int width, int height, long durationMs) {
            return new Media(key, source, revision, kind, state, attachmentId, originalPath, displayName, mimeType,
                local, width, height, durationMs, receiptGeneration, note, actions, coverPath, playing, expectedBytes);
        }
    }

    static final class ToolField {
        final Source source;
        final String toolName, name, sourceRevision, shown, error;
        final long offsetBytes, nextOffsetBytes;
        final boolean hasMore, loading, prefixOmitted, available, readable, showEmpty;
        ToolField(Source source, String toolName, String name, String sourceRevision, String shown, long offsetBytes,
                  long nextOffsetBytes, boolean hasMore, boolean loading, String error) {
            this(source, toolName, name, sourceRevision, shown, offsetBytes, nextOffsetBytes, hasMore, loading, error, false);
        }
        ToolField(Source source, String toolName, String name, String sourceRevision, String shown, long offsetBytes,
                  long nextOffsetBytes, boolean hasMore, boolean loading, String error, boolean prefixOmitted) {
            this(source, toolName, name, sourceRevision, shown, offsetBytes, nextOffsetBytes, hasMore, loading, error,
                prefixOmitted, true, true, false);
        }
        private ToolField(Source source, String toolName, String name, String sourceRevision, String shown, long offsetBytes,
                  long nextOffsetBytes, boolean hasMore, boolean loading, String error, boolean prefixOmitted,
                  boolean available, boolean readable, boolean showEmpty) {
            this.source = Objects.requireNonNull(source); this.toolName = id(toolName);
            this.name = id(name); this.sourceRevision = text(sourceRevision);
            this.shown = text(shown); this.offsetBytes = offsetBytes; this.nextOffsetBytes = nextOffsetBytes;
            this.hasMore = hasMore; this.loading = loading; this.error = text(error);
            this.prefixOmitted = prefixOmitted;
            this.available = available; this.readable = readable; this.showEmpty = showEmpty;
        }
        ToolField availability(boolean available, boolean readable, boolean showEmpty) {
            return new ToolField(source, toolName, name, sourceRevision, shown, offsetBytes, nextOffsetBytes,
                hasMore, loading, error, prefixOmitted, available, readable, showEmpty);
        }
    }
    static final class Tool extends Block {
        final String title, phase, statusLabel, metadata, note;
        final List<ToolField> fields;
        final String detailText;
        final boolean expanded, readDetails, retryDetail, truncatedCommand;
        Tool(String key, Source source, long revision, String title, String phase, String statusLabel,
             String metadata, String note, List<ToolField> fields) {
            this(key, source, revision, title, phase, statusLabel, metadata, note, fields, "", false, false);
        }
        Tool(String key, Source source, long revision, String title, String phase, String statusLabel,
             String metadata, String note, List<ToolField> fields, String detailText, boolean expanded, boolean readDetails) {
            this(key, source, revision, title, phase, statusLabel, metadata, note, fields, detailText,
                expanded, readDetails, false, false);
        }
        // Explicit whole-card retries are separate from automatic paged reads.
        Tool(String key, Source source, long revision, String title, String phase, String statusLabel,
             String metadata, String note, List<ToolField> fields, String detailText, boolean expanded,
             boolean readDetails, boolean retryDetail, boolean truncatedCommand) {
            super(key, source, revision); this.title = text(title); this.phase = text(phase);
            this.retryDetail = retryDetail;
            this.truncatedCommand = truncatedCommand;
            this.statusLabel = text(statusLabel); this.metadata = text(metadata); this.note = text(note);
            this.fields = copy(fields);
            this.detailText = text(detailText); this.expanded = expanded; this.readDetails = readDetails;
        }
    }
    static final class ToolRun extends Block {
        final String title, phase;
        final List<Tool> calls;
        final List<Source> originalMembers; // hidden originals remain search/jump/disclosure anchors
        final boolean expanded;
        ToolRun(String key, Source source, long revision, String title, String phase,
                List<Tool> calls, List<Source> originalMembers) {
            this(key, source, revision, title, phase, calls, originalMembers, false);
        }
        ToolRun(String key, Source source, long revision, String title, String phase,
                List<Tool> calls, List<Source> originalMembers, boolean expanded) {
            super(key, source, revision); this.title = text(title); this.phase = text(phase);
            this.calls = copy(calls); this.originalMembers = copy(originalMembers);
            this.expanded = expanded;
        }
    }
    static final class DecisionBlock extends Block {
        final DecisionKind kind;
        final DecisionState state;
        final String targetId, title, description;
        final List<DecisionOption> options;
        DecisionBlock(String key, Source source, long revision, DecisionKind kind, DecisionState state,
                      String targetId, String title, String description, List<DecisionOption> options) {
            super(key, source, revision); this.kind = Objects.requireNonNull(kind); this.state = Objects.requireNonNull(state);
            this.targetId = id(targetId);
            this.title = text(title); this.description = text(description); this.options = copy(options);
        }
    }
    static final class DecisionOption {
        final Decision value;
        final String actionId, label;
        final boolean enabled;
        DecisionOption(Decision value, String actionId, String label, boolean enabled) {
            this.value = Objects.requireNonNull(value); this.actionId = id(actionId);
            this.label = text(label); this.enabled = enabled;
        }
    }

    // Fully materialized ordinary forward content, not a made-up SDK message.
    // The existing sender creates real new IDs after the existing picker selects
    // a target. Preparing attachment bytes/authority still belongs to its worker.
    static final class Forward {
        final List<ForwardPart> parts;
        Forward(List<ForwardPart> parts) { this.parts = copy(parts); }
    }
    static final class ForwardPart {
        final String rawText;
        final Media media; // null for a text part; original order is retained
        ForwardPart(String rawText, Media media) { this.rawText = text(rawText); this.media = media; }
    }

    final Scope visibleScope;
    final Source source;
    final String displayRowId, copyBody, copyInfo;
    final long createdAtMillis;
    final Direction direction;
    final Delivery delivery;
    final List<Block> blocks;
    final Map<Action, Boolean> actions;
    final Forward forward;
    final boolean metadataOwner; // final fragment owns ordinary timestamp; never elapsed/copy footer
    MessagePresentation(Scope visibleScope, Source source, String displayRowId, long createdAtMillis,
                        Direction direction, Delivery delivery, List<Block> blocks, Map<Action, Boolean> actions,
                        String copyBody, String copyInfo, Forward forward, boolean metadataOwner) {
        this.visibleScope = Objects.requireNonNull(visibleScope); this.source = Objects.requireNonNull(source);
        this.displayRowId = id(displayRowId); this.createdAtMillis = createdAtMillis;
        this.direction = Objects.requireNonNull(direction); this.delivery = Objects.requireNonNull(delivery);
        this.blocks = copy(blocks); this.copyBody = text(copyBody); this.copyInfo = text(copyInfo);
        EnumMap<Action, Boolean> values = new EnumMap<>(Action.class); values.putAll(actions);
        this.actions = Collections.unmodifiableMap(values); this.forward = forward; this.metadataOwner = metadataOwner;
    }
    boolean enabled(Action action) { return Boolean.TRUE.equals(actions.get(action)); }
    MessagePresentation withActions(Map<Action, Boolean> actions) {
        return new MessagePresentation(visibleScope, source, displayRowId, createdAtMillis, direction, delivery,
            blocks, actions, copyBody, copyInfo, forward, metadataOwner);
    }
    private static String text(String value) { return Objects.requireNonNull(value); }
    private static String id(String value) {
        if (text(value).isEmpty()) throw new IllegalArgumentException("Empty presentation identity");
        return value;
    }
    private static <T> List<T> copy(List<T> values) {
        ArrayList<T> result = new ArrayList<>(values);
        for (T value : result) Objects.requireNonNull(value);
        return Collections.unmodifiableList(result);
    }
}
