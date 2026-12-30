// The concrete message renderer shared by both source adapters.
// Every child is selected from typed display blocks; hosts provide actions/data,
// never a model-specific View factory. The root's unkeyed tag belongs to its list.
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Color;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.Date;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Objects;

final class MessageRowView extends LinearLayout {
    private final MessageRowActions actions;
    private final MessageActionMenu menu;
    private final AIAssistantArtifactThumbnail artifacts;
    private final Map<String, Node> nodes = new LinkedHashMap<>();
    private final java.lang.ref.WeakReference<MessageRowView> weakSelf = new java.lang.ref.WeakReference<>(this);
    private MessagePresentation value;
    private volatile MessagePresentation.Binding binding;
    private volatile boolean attached;
    private long generation;
    private LinearLayout outer, bubble;
    private TextView date, delivery;
    private boolean imageSurface, toolSurface;

    MessageRowView(Context context, MessageRowActions actions, MessageActionMenu menu,
                   AIAssistantArtifactThumbnail artifacts) {
        super(context); this.actions = actions; this.menu = menu; this.artifacts = artifacts;
        setOrientation(VERTICAL);
    }
    MessageRowActions actions() { return actions; }
    // Bound by the owner after bind. Never carry click handlers across rows.
    TextView deliveryControl() { return delivery; }
    boolean matches(MessagePresentation.Scope scope, String id) {
        return value != null && value.visibleScope.equals(scope) && value.displayRowId.equals(id);
    }
    boolean presentationMatches(MessagePresentation next) {
        return matches(next.visibleScope, next.displayRowId) && value.copyBody.equals(next.copyBody)
            && value.createdAtMillis == next.createdAtMillis && value.direction == next.direction;
    }

    void bind(MessagePresentation next) {
        boolean replaced = value == null || !value.visibleScope.equals(next.visibleScope)
            || !value.displayRowId.equals(next.displayRowId);
        boolean nextImage = imageSurface(next), nextTool = toolSurface(next);
        if (replaced || outer == null || imageSurface != nextImage || toolSurface != nextTool) {
            if (menu != null) menu.close(); generation++;
            for (Node node : nodes.values()) node.release();
            nodes.clear(); removeAllViews();
            imageSurface = nextImage; toolSurface = nextTool;
            outer = imageSurface ? new MaiImageMessageRow(getContext()) : column();
            outer.setOrientation(HORIZONTAL);
            bubble = column(); outer.addView(bubble);
            date = label("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            delivery = label("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            addView(outer, new LayoutParams(-1, -2));
        }
        value = next;
        if (replaced || binding == null || binding.viewGeneration != generation)
            binding = new MessagePresentation.Binding(next.visibleScope, next.displayRowId, next.source, generation);
        bindLifetime();
        boolean outgoing = next.direction == MessagePresentation.Direction.OUTGOING;
        outer.setGravity((outgoing ? Gravity.END : Gravity.START) | Gravity.BOTTOM);
        int spacing = toolSurface ? 0 : dp(next.visibleScope.channel == MessagePresentation.Channel.PRIVATE_IM ? 13 : 7);
        outer.setPadding(0, spacing, 0, spacing);
        boolean ownsSurface = imageSurface || toolSurface;
        bubble.setPadding(ownsSurface ? 0 : dp(13), ownsSurface ? 0 : dp(11),
            ownsSurface ? 0 : dp(13), ownsSurface ? 0 : dp(11));
        bubble.setBackground(ownsSurface ? null : MaiChatTheme.rounded(outgoing
            ? (MaiChatTheme.isDark() ? MaiChatTypographyTokens.OUTGOINGBUBBLE_DARK_COLOR
                : MaiChatTypographyTokens.OUTGOINGBUBBLE_COLOR) : Color.TRANSPARENT, 10, getContext()));
        LayoutParams body = imageSurface || compact(next) ? new LayoutParams(-2, -2) : new LayoutParams(0, -2, 1);
        if (imageSurface) body.setMargins(dp(13), 0, dp(13), 0);
        bubble.setLayoutParams(body);
        bindChildren(bubble, nodes, next.blocks);
        bubble.setOnLongClickListener(view -> { showMenu(view, ""); return true; });
        // Tool groups already show execution state, with duration inside the
        // detail. Only a real body or attachment owns a message timestamp.
        boolean externalDate = next.metadataOwner && !inlineDate(next) && (!toolSurface || hasMedia(next));
        detach(date);
        if (externalDate) {
            date.setText("· " + timestamp(next.createdAtMillis));
            // A trailing time in the horizontal media row steals a column
            // from every line of a caption, including whole Markdown tables.
            if (hasMultilineBody(next)) {
                LayoutParams layout = new LayoutParams(-2, -2); layout.gravity = Gravity.END;
                layout.topMargin = dp(4); layout.bottomMargin = dp(8); addView(date, layout);
            } else {
                LayoutParams layout = new LayoutParams(-2, -2); layout.setMargins(dp(6), 0, 0, dp(11));
                outer.addView(date, layout);
            }
        }
        detach(delivery);
        delivery.setOnClickListener(null);
        delivery.setClickable(false);
        if (outgoing && next.delivery != MessagePresentation.Delivery.NONE) {
            boolean failed = next.delivery == MessagePresentation.Delivery.FAILED;
            delivery.setText(failed ? "!" : "◷"); delivery.setTextColor(failed ? MaiChatTheme.DANGER : MaiChatTheme.SECONDARY);
            delivery.setContentDescription(failed ? "发送失败" : "正在发送");
            delivery.setGravity(Gravity.CENTER);
            LayoutParams layout = new LayoutParams(dp(failed ? 44 : 18), dp(failed ? 44 : 24)); layout.setMargins(dp(8), 0, 0, dp(6));
            outer.addView(delivery, layout);
        }
        if (menu != null) menu.dismissIfStale();
    }

    private void bindChildren(LinearLayout parent, Map<String, Node> mounted, List<? extends MessagePresentation.Block> blocks) {
        Map<String, Node> retained = new LinkedHashMap<>();
        int position = 0;
        for (MessagePresentation.Block block : blocks) {
            Node node = mounted.get(block.key);
            if (node == null || node.type != block.getClass()) {
                if (node != null) { node.release(); detach(node.view); }
                node = create(block);
            }
            retained.put(block.key, node);
            LayoutParams desired = childLayout(block, position > 0 ? blocks.get(position - 1) : null,
                position + 1 < blocks.size() ? blocks.get(position + 1) : null);
            if (node.view.getParent() != parent || parent.indexOfChild(node.view) != position) {
                detach(node.view); parent.addView(node.view, position, desired);
            } else {
                ViewGroup.LayoutParams old = node.view.getLayoutParams();
                if (!(old instanceof LayoutParams) || !sameLayout((LayoutParams) old, desired)) node.view.setLayoutParams(desired);
            }
            node.data = block; node.bind(block); position++;
        }
        for (Map.Entry<String, Node> entry : mounted.entrySet()) if (!retained.containsKey(entry.getKey())) {
            entry.getValue().release(); detach(entry.getValue().view);
        }
        mounted.clear(); mounted.putAll(retained);
    }

    private Node create(MessagePresentation.Block block) {
        if (block instanceof MessagePresentation.Text) return new TextNode((MessagePresentation.Text) block);
        if (block instanceof MessagePresentation.Metadata) return new MetadataNode((MessagePresentation.Metadata) block);
        if (block instanceof MessagePresentation.Quote) return new QuoteNode((MessagePresentation.Quote) block);
        if (block instanceof MessagePresentation.Media) return new MediaNode((MessagePresentation.Media) block);
        if (block instanceof MessagePresentation.Tool) return new ToolNode((MessagePresentation.Tool) block);
        if (block instanceof MessagePresentation.ToolRun) return new RunNode((MessagePresentation.ToolRun) block);
        if (block instanceof MessagePresentation.DecisionBlock) return new DecisionNode((MessagePresentation.DecisionBlock) block);
        throw new IllegalArgumentException("Unknown typed message block");
    }
    private LayoutParams childLayout(MessagePresentation.Block block, MessagePresentation.Block previous, MessagePresentation.Block next) {
        LayoutParams layout = new LayoutParams(block instanceof MessagePresentation.Media ? -2 : -1, -2);
        if (block instanceof MessagePresentation.Text && ((MessagePresentation.Text) block).answer) {
            layout.width = -2; layout.gravity = Gravity.END; layout.leftMargin = dp(28);
        }
        if (block instanceof MessagePresentation.Quote) layout.setMargins(0, dp(5), 0, dp(5));
        else if (!imageSurface && next != null) layout.bottomMargin = dp(isImage(block) || isImage(next) ? 14 : 12);
        if (isImage(block) && next instanceof MessagePresentation.Text && ((MessagePresentation.Text) next).caption
            && block.source.partId.equals(next.source.partId)) layout.bottomMargin = 0;
        if (toolSurface && !(block instanceof MessagePresentation.Tool) && !(block instanceof MessagePresentation.ToolRun)) {
            layout.leftMargin = dp(13); layout.rightMargin = dp(13);
        }
        return layout;
    }
    private static boolean isImage(MessagePresentation.Block block) {
        return block instanceof MessagePresentation.Media && ((MessagePresentation.Media) block).kind == MessagePresentation.MediaKind.IMAGE;
    }
    private static boolean sameLayout(LayoutParams a, LayoutParams b) {
        return a.width == b.width && a.height == b.height && a.gravity == b.gravity && a.weight == b.weight
            && a.leftMargin == b.leftMargin && a.rightMargin == b.rightMargin && a.topMargin == b.topMargin && a.bottomMargin == b.bottomMargin;
    }
    private abstract class Node {
        final View view;
        final Class<?> type;
        MessagePresentation.Block data;
        Node(View view, Class<?> type) { this.view = view; this.type = type; }
        abstract void bind(MessagePresentation.Block block);
        void release() { }
    }
    private final class TextNode extends Node {
        final MarkdownContentView text;
        String source;
        Long date;
        TextNode(MessagePresentation.Text block) {
            super(new MarkdownContentView(getContext()), block.getClass()); text = (MarkdownContentView) view;
        }
        @Override void bind(MessagePresentation.Block raw) {
            MessagePresentation.Text block = (MessagePresentation.Text) raw;
            Long timestamp = inlineDate(value) && lastText(value) == block && value.metadataOwner ? value.createdAtMillis : null;
            text.setVisibility(block.raw.isEmpty() ? GONE : VISIBLE);
            text.setPadding(block.answer ? dp(13) : 0, block.caption ? dp(4) : block.answer ? dp(11) : 0,
                block.answer ? dp(13) : 0, block.caption ? dp(4) : block.answer ? dp(11) : 0);
            text.setBackground(block.answer ? MaiChatTheme.rounded(MaiChatTheme.isDark()
                ? MaiChatTypographyTokens.OUTGOINGBUBBLE_DARK_COLOR : MaiChatTypographyTokens.OUTGOINGBUBBLE_COLOR,
                10, getContext()) : null);
            if (!block.raw.equals(source) || !Objects.equals(timestamp, date)) {
                source = block.raw; date = timestamp; text.setContentDescription(source);
                MarkdownRenderer.bind(text, source, timestamp);
            }
        }
    }
    private final class MetadataNode extends Node {
        MetadataNode(MessagePresentation.Metadata block) { super(label("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY), block.getClass()); }
        @Override void bind(MessagePresentation.Block block) { ((TextView) view).setText(((MessagePresentation.Metadata) block).text); }
    }
    private final class QuoteNode extends Node {
        final TextView text;
        QuoteNode(MessagePresentation.Quote block) {
            super(new LinearLayout(getContext()), block.getClass());
            LinearLayout row = (LinearLayout) view; row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(8), dp(7), dp(10), dp(7)); row.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 8, getContext()));
            View accent = new View(getContext()); accent.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT, 2, getContext()));
            LayoutParams bar = new LayoutParams(dp(3), dp(30)); bar.rightMargin = dp(8); row.addView(accent, bar);
            text = label("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            text.setMaxLines(2); text.setEllipsize(TextUtils.TruncateAt.END); row.addView(text, new LayoutParams(0, -2, 1));
        }
        @Override void bind(MessagePresentation.Block raw) {
            MessagePresentation.Quote block = (MessagePresentation.Quote) raw;
            text.setText(block.sender.isEmpty() ? block.digest : block.sender + "：" + block.digest);
            view.setContentDescription("跳到引用的消息：" + text.getText());
            MessagePresentation.Binding clicked = binding;
            view.setOnClickListener(block.target == null ? null : ignored -> {
                if (actions.current(clicked)) actions.jumpToQuote(clicked, block.target);
            });
        }
    }
    private final class ToolNode extends Node {
        final MessageToolCardView card;
        ToolNode(MessagePresentation.Tool block) {
            super(new MessageToolCardView(getContext(), new MessageToolCardView.Events() {
                @Override public void disclosure(MessagePresentation.Tool tool, boolean expanded) { disclose(tool.key, expanded); }
                @Override public void more(MessagePresentation.Tool tool, MessagePresentation.ToolField field, boolean restart) {
                    MessagePresentation.Binding clicked = binding;
                    if (actions.current(clicked)) { actions.requestToolField(clicked, field, restart); disclose(tool.key, tool.expanded); }
                }
                @Override public void autoRead(MessagePresentation.Tool tool, MessagePresentation.ToolField field) {
                    MessagePresentation.Binding clicked = binding; if (actions.current(clicked)) actions.requestToolField(clicked, field);
                }
            }), block.getClass());
            card = (MessageToolCardView) view;
        }
        @Override void bind(MessagePresentation.Block block) { card.bind((MessagePresentation.Tool) block); }
    }

    private final class RunNode extends Node {
        final TextView summary;
        final LinearLayout calls;
        final Map<String, Node> mounted = new LinkedHashMap<>();
        RunNode(MessagePresentation.ToolRun block) {
            super(column(), block.getClass()); LinearLayout container = (LinearLayout) view;
            summary = ToolCallPresentation.groupSummary(getContext()); container.addView(summary, ToolCallPresentation.groupSummaryLayout(getContext()));
            calls = column(); container.addView(calls, new LayoutParams(-1, -2));
        }
        @Override void bind(MessagePresentation.Block raw) {
            MessagePresentation.ToolRun block = (MessagePresentation.ToolRun) raw;
            ToolCallPresentation.bind(summary, block.title, "", "", block.expanded);
            summary.setContentDescription(block.title); summary.setOnClickListener(ignored -> disclose(block.key, !block.expanded));
            calls.setVisibility(block.expanded ? VISIBLE : GONE); bindChildren(calls, mounted, block.calls);
        }
        @Override void release() {
            // ListView may reattach this run with its children still in calls.
            // Keep their keys so the next bind updates the original clickable cards.
            for (Node node : mounted.values()) node.release();
        }
    }
    private final class DecisionNode extends Node {
        final TextView title, description;
        final LinearLayout choices;
        DecisionNode(MessagePresentation.DecisionBlock block) {
            super(column(), block.getClass()); LinearLayout container = (LinearLayout) view;
            title = label("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT); container.addView(title);
            description = label("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY); container.addView(description);
            choices = column(); container.addView(choices, new LayoutParams(-1, -2));
        }
        @Override void bind(MessagePresentation.Block raw) {
            MessagePresentation.DecisionBlock block = (MessagePresentation.DecisionBlock) raw;
            title.setText(block.title); description.setText(block.description); choices.removeAllViews();
            for (MessagePresentation.DecisionOption option : block.options) {
                Button choice = button(option.label); choice.setEnabled(option.enabled && block.state == MessagePresentation.DecisionState.AVAILABLE);
                MessagePresentation.Binding clicked = binding;
                choice.setOnClickListener(ignored -> {
                    if (!actions.current(clicked) || !choice.isEnabled()) return;
                    for (int i = 0; i < choices.getChildCount(); i++) choices.getChildAt(i).setEnabled(false);
                    actions.decide(clicked, block, option);
                }); choices.addView(choice, new LayoutParams(-1, dp(40)));
            }
        }
    }
    private final class MediaNode extends Node {
        final LinearLayout container;
        final TextView state, caption, subtitle;
        final LinearLayout controls;
        ViewGroup stage;
        ImageView thumbnail;
        TextView voice;
        Button document;
        String loaded = "", observed = "";
        boolean applyingObserved;
        volatile MessagePresentation.Media media;
        MediaNode(MessagePresentation.Media block) {
            super(column(), block.getClass()); container = (LinearLayout) view;
            state = label("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY); container.addView(state);
            subtitle = label("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            caption = label("", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
            controls = column(); container.addView(subtitle); container.addView(caption); container.addView(controls);
        }
        @Override void bind(MessagePresentation.Block raw) {
            MessagePresentation.Media incoming = (MessagePresentation.Media) raw;
            MessagePresentation.Media block = media != null && media.key.equals(incoming.key) && media.kind == incoming.kind
                && media.originalPath.equals(incoming.originalPath) && media.revision == incoming.revision && incoming.durationMs == 0
                && media.durationMs > 0 ? incoming.withMetadata(media.width, media.height, media.durationMs) : incoming;
            if (media != null && media.kind != block.kind) {
                actions.releaseMedia(binding, media);
                if (stage != null) detach(stage); stage = null; thumbnail = null;
                if (document != null) { artifacts.clear(document); detach(document); document = null; }
                if (voice != null) { detach(voice); voice = null; }
                loaded = "";
            }
            media = block;
            container.setContentDescription(block.kind == MessagePresentation.MediaKind.IMAGE
                && block.source.scope.channel == MessagePresentation.Channel.REMOTE_AGENT ? "会话图片" : null);
            boolean image = block.kind == MessagePresentation.MediaKind.IMAGE, video = block.kind == MessagePresentation.MediaKind.VIDEO;
            String path = block.local == null ? "" : block.local.resolvedPath;
            boolean ready = block.state == MessagePresentation.MediaState.READY && !path.isEmpty();
            state.setText(ready ? "" : block.note.isEmpty() ? "媒体暂不可用" : block.note); state.setVisibility(ready ? GONE : VISIBLE);
            if ((image || video) && stage == null) {
                stage = image ? new MaiImageMessageRow(getContext()) : new FrameLayout(getContext());
                thumbnail = image ? new MaiImageThumbnailView(getContext()) : new ImageView(getContext());
                thumbnail.setContentDescription(image ? "预览图片" : "播放视频"); thumbnail.setScaleType(ImageView.ScaleType.FIT_CENTER);
                if (video) {
                    stage.addView(thumbnail, new FrameLayout.LayoutParams(-1, -1));
                    TextView play = label("▶", MaiChatTypographyTokens.Role.TITLE, Color.WHITE); play.setGravity(Gravity.CENTER);
                    play.setBackground(MaiChatTheme.rounded(Color.argb(150, 0, 0, 0), 22, getContext()));
                    stage.addView(play, new FrameLayout.LayoutParams(dp(44), dp(44), Gravity.CENTER));
                } else stage.addView(thumbnail, new LayoutParams(-2, -2));
                container.addView(stage, 0, video ? new LayoutParams(dp(260), dp(190)) : new LayoutParams(-2, -2));
            }
            if (stage != null) {
                stage.setVisibility(ready ? VISIBLE : GONE);
                String identity = path + "\0" + block.coverPath + "\0" + block.receiptGeneration;
                // An IM metadata row owns the final path before the file is
                // committed. A same-path rebind must not retain a failed load.
                boolean direct = block.source.scope.channel == MessagePresentation.Channel.PRIVATE_IM;
                if (!ready) {
                    loaded = "";
                    thumbnail.setTag(null);
                    thumbnail.setImageDrawable(null);
                } else if (!identity.equals(loaded) || (direct && thumbnail.getDrawable() == null)) {
                    if (!identity.equals(loaded)) thumbnail.setImageDrawable(null);
                    loaded = identity;
                    MessagePresentation.Binding owner = binding;
                    String source = block.coverPath.isEmpty() ? path : block.coverPath;
                    state.setOnClickListener(null);
                    state.setClickable(false);
                    MessageImageLoader.load(source, dp(video ? 260 : 220), dp(video ? 190 : 180), thumbnail,
                        () -> {
                            if (!same(owner, block) || !identity.equals(loaded)) return;
                            if (direct) loaded = "";
                            state.setText(direct ? "媒体加载失败，点击重试" : "媒体无法显示，请重试");
                            state.setVisibility(VISIBLE);
                            if (direct) {
                                stage.setVisibility(GONE);
                                state.setOnClickListener(v -> {
                                    if (same(owner, block) && loaded.isEmpty()) bind(media);
                                });
                            }
                            actions.mediaDecodeFailed(owner, block);
                        });
                }
                MessagePresentation.Binding clicked = binding;
                stage.setOnClickListener(ignored -> { if (same(clicked, block)) actions.preview(clicked, block, thumbnail); });
                stage.setOnLongClickListener(anchor -> { showMenu(anchor, block.key); return true; });
            }
            if (block.kind == MessagePresentation.MediaKind.VOICE) {
                if (voice == null) { voice = label("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.LINK);
                    voice.setPadding(0, dp(8), dp(18), dp(4)); container.addView(voice, 0, new LayoutParams(-1, -2)); }
                long seconds = Math.max(1, (block.durationMs + 500) / 1000);
                voice.setMinWidth(dp(voiceWidth(seconds)));
                voice.setText((block.playing ? "Ⅱ" : "▶") + "  " + seconds + "″");
                voice.setContentDescription((block.playing ? "暂停语音 " : "播放语音 ") + seconds + " 秒");
                MessagePresentation.Binding clicked = binding;
                voice.setOnClickListener(ignored -> { if (same(clicked, block)) actions.mediaAction(clicked, block, MessagePresentation.MediaAction.PLAY); });
                voice.setOnLongClickListener(anchor -> { showMenu(anchor, block.key); return true; });
            } else if (!image && !video) {
                if (document == null) { document = button(""); container.addView(document, 0, new LayoutParams(-1, -2)); }
                document.setText((block.kind == MessagePresentation.MediaKind.AUDIO ? block.playing ? "Ⅱ  " : "▶  " : "") + block.displayName
                    + (block.local == null || block.local.bytes <= 0 ? "" : "\n" + android.text.format.Formatter.formatFileSize(getContext(), block.local.bytes)));
                document.setContentDescription(block.kind == MessagePresentation.MediaKind.AUDIO ? "播放音频 " + block.displayName : "文件 " + block.displayName);
                MessagePresentation.Binding clicked = binding;
                document.setOnClickListener(ignored -> { if (same(clicked, block)) actions.mediaAction(clicked, block,
                    block.kind == MessagePresentation.MediaKind.AUDIO ? MessagePresentation.MediaAction.PLAY
                        : block.actions.contains(MessagePresentation.MediaAction.SHARE_DIAGNOSTIC) ? MessagePresentation.MediaAction.SHARE_DIAGNOSTIC
                        : block.actions.contains(MessagePresentation.MediaAction.DOWNLOAD) ? MessagePresentation.MediaAction.DOWNLOAD : MessagePresentation.MediaAction.OPEN); });
                document.setOnLongClickListener(anchor -> { showMenu(anchor, block.key); return true; });
                if (ready && (block.kind == MessagePresentation.MediaKind.PDF || block.kind == MessagePresentation.MediaKind.ARTIFACT)) {
                    String identity = binding.visibleScope.identity() + ":" + binding.viewGeneration + ":" + block.key.length() + ":" + block.key + ":" + block.revision;
                    artifacts.bind(document, identity, block.displayName, block.mimeType, block.expectedBytes > 0 ? block.expectedBytes : block.local.bytes, actions.previewRoot(clicked),
                        () -> actions.resolveMediaForWorker(clicked, block), () -> binding == clicked && attached
                            && media != null && media.key.equals(block.key) && media.originalPath.equals(block.originalPath)
                            && actions.ownerCurrentForWorker(clicked), available -> document.setEnabled(available));
                }
            }
            subtitle.setSingleLine(true);
            subtitle.setText(block.durationMs > 0 ? String.format(Locale.ROOT, "%d:%02d", block.durationMs / 60000, block.durationMs / 1000 % 60)
                : video ? "视频" : block.kind == MessagePresentation.MediaKind.AUDIO ? "0:00" : "");
            subtitle.setVisibility(video || block.kind == MessagePresentation.MediaKind.AUDIO ? VISIBLE : GONE);
            caption.setText(block.note); caption.setVisibility(ready && !block.note.isEmpty() ? VISIBLE : GONE);
            controls.removeAllViews();
            for (MessagePresentation.MediaAction action : block.actions) {
                if (action == MessagePresentation.MediaAction.PREVIEW || action == MessagePresentation.MediaAction.PLAY
                    || action == MessagePresentation.MediaAction.OPEN || action == MessagePresentation.MediaAction.SAVE
                    || action == MessagePresentation.MediaAction.SHARE || action == MessagePresentation.MediaAction.PUBLISH_REMOTE_IMAGE
                    || action == MessagePresentation.MediaAction.SHARE_DIAGNOSTIC) continue;
                Button button = button(mediaActionLabel(action)); MessagePresentation.Binding clicked = binding;
                button.setOnClickListener(ignored -> { if (same(clicked, block)) actions.mediaAction(clicked, block, action); });
                controls.addView(button, new LayoutParams(-1, -2));
            }
            MessagePresentation.Binding stateBinding = binding;
            // The whole remote placeholder owns the recovery action, including
            // its accessible image label. Remove it when offline, busy or ready.
            boolean retry = !ready && block.actions.contains(MessagePresentation.MediaAction.PUBLISH_REMOTE_IMAGE);
            container.setOnClickListener(retry ? ignored -> {
                if (same(stateBinding, block)) actions.mediaAction(stateBinding, block, MessagePresentation.MediaAction.PUBLISH_REMOTE_IMAGE);
            } : null);
            container.setClickable(retry);
            String observation = block.key + "\0" + block.revision + "\0" + block.receiptGeneration;
            if (!applyingObserved) {
                observed = observation; MessagePresentation.Binding clicked = binding;
                actions.observeMedia(clicked, block, replacement -> {
                    if (same(clicked, block) && replacement.key.equals(block.key) && replacement.kind == block.kind
                        && replacement.originalPath.equals(block.originalPath) && replacement.receiptGeneration == block.receiptGeneration) {
                        applyingObserved = true; try { bind(replacement); } finally { applyingObserved = false; }
                    }
                });
            }
        }
        boolean same(MessagePresentation.Binding clicked, MessagePresentation.Media source) {
            return binding == clicked && media != null && media.key.equals(source.key) && media.revision == source.revision
                && media.kind == source.kind && media.originalPath.equals(source.originalPath)
                && media.receiptGeneration == source.receiptGeneration && actions.current(clicked);
        }
        @Override void release() { if (document != null) artifacts.clear(document); if (media != null) actions.releaseMedia(binding, media); }
    }
    private void disclose(String key, boolean expanded) {
        MessagePresentation.Binding clicked = binding;
        if (actions.current(clicked)) actions.disclosure(clicked, key, expanded,
            replacement -> { if (binding == clicked && actions.current(clicked)) bind(replacement); });
    }
    void refreshMedia() {
        for (Node node : new ArrayList<>(nodes.values())) if (node instanceof MediaNode) {
            MediaNode media = (MediaNode) node; if (media.media != null) media.bind(media.media);
        }
    }
    void refreshRemoteMedia() {
        for (Node node : new ArrayList<>(nodes.values())) if (node instanceof MediaNode) {
            MediaNode media = (MediaNode) node;
            if (media.media != null && media.media.kind == MessagePresentation.MediaKind.IMAGE
                && media.media.source.scope.channel == MessagePresentation.Channel.REMOTE_AGENT
                && media.media.attachmentId.isEmpty()) media.bind(media.media);
        }
    }
    void refreshAudio() {
        for (Node node : new ArrayList<>(nodes.values())) if (node instanceof MediaNode) {
            MediaNode media = (MediaNode) node;
            if (media.media != null && (media.media.kind == MessagePresentation.MediaKind.AUDIO || media.media.kind == MessagePresentation.MediaKind.VOICE)) media.bind(media.media);
        }
    }
    private void showMenu(View anchor, String blockKey) {
        if (menu == null || value == null || !actions.current(binding)) return;
        MessagePresentation selected = value;
        for (MessagePresentation.Block block : value.blocks) if (block instanceof MessagePresentation.Media && block.key.equals(blockKey)) {
            MessagePresentation.Media media = (MessagePresentation.Media) block;
            java.util.EnumMap<MessagePresentation.Action, Boolean> available = new java.util.EnumMap<>(MessagePresentation.Action.class);
            available.putAll(value.actions);
            if (media.actions.contains(MessagePresentation.MediaAction.SAVE)) available.put(MessagePresentation.Action.SAVE_MEDIA, true);
            if (media.actions.contains(MessagePresentation.MediaAction.SHARE)) available.put(MessagePresentation.Action.SHARE_MEDIA, true);
            selected = value.withActions(available); break;
        }
        menu.show(anchor, selected, binding, blockKey, actions);
    }
    @Override protected void onDetachedFromWindow() {
        attached = false;
        if (menu != null) menu.close(); if (binding != null) actions.lifetime(binding, () -> false);
        for (Node node : nodes.values()) node.release(); super.onDetachedFromWindow();
    }
    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow(); attached = true; bindLifetime(); refreshMedia();
        for (Node node : nodes.values()) if ((node instanceof ToolNode || node instanceof RunNode) && node.data != null) node.bind(node.data);
    }
    private void bindLifetime() {
        if (binding == null) return;
        MessagePresentation.Binding token = binding;
        actions.lifetime(token, () -> { MessageRowView row = weakSelf.get(); return row != null && row.binding == token && row.isAttachedToWindow(); });
    }
    private static boolean hasMedia(MessagePresentation value) {
        for (MessagePresentation.Block block : value.blocks)
            if (block instanceof MessagePresentation.Media) return true;
        return false;
    }
    static boolean inlineDate(MessagePresentation value) {
        if (!value.metadataOwner) return false;
        for (MessagePresentation.Block block : value.blocks)
            if (!(block instanceof MessagePresentation.Text) && !(block instanceof MessagePresentation.Quote)
                && !(block instanceof MessagePresentation.Metadata) && !(block instanceof MessagePresentation.Tool)
                && !(block instanceof MessagePresentation.ToolRun)) return false;
        return lastText(value) != null;
    }
    private static MessagePresentation.Text lastText(MessagePresentation value) {
        MessagePresentation.Text last = null;
        for (MessagePresentation.Block block : value.blocks) if (block instanceof MessagePresentation.Text) last = (MessagePresentation.Text) block;
        return last;
    }
    private static boolean hasMultilineBody(MessagePresentation value) {
        for (MessagePresentation.Block block : value.blocks) {
            if (block instanceof MessagePresentation.Text
                    && ((MessagePresentation.Text) block).raw.indexOf('\n') >= 0) return true;
        }
        return false;
    }

    // Grow quickly for short utterances and keep the time reachable on narrow screens.
    static int voiceWidth(long seconds) { return 62 + Math.round(15f * (float)Math.sqrt(Math.min(60L, Math.max(1L, seconds)))); }
    private static boolean compact(MessagePresentation value) {
        if (value.blocks.size() == 1 && value.blocks.get(0) instanceof MessagePresentation.Media
                && ((MessagePresentation.Media)value.blocks.get(0)).kind == MessagePresentation.MediaKind.VOICE) return true;
        MessagePresentation.Text text = lastText(value);
        return value.direction == MessagePresentation.Direction.OUTGOING && inlineDate(value) && text != null
            && !text.raw.contains("\n") && text.raw.length() < 100;
    }
    private static boolean imageSurface(MessagePresentation value) {
        int images = 0;
        for (MessagePresentation.Block block : value.blocks) {
            if (block instanceof MessagePresentation.Media) {
                if (((MessagePresentation.Media) block).kind != MessagePresentation.MediaKind.IMAGE) return false;
                images++;
            } else if (!(block instanceof MessagePresentation.Text) && !(block instanceof MessagePresentation.Quote)) return false;
        }
        return images == 1;
    }
    private static boolean toolSurface(MessagePresentation value) {
        for (MessagePresentation.Block block : value.blocks) {
            if (block instanceof MessagePresentation.Tool || block instanceof MessagePresentation.ToolRun) return true;
        }
        return false;
    }
    private LinearLayout column() { LinearLayout view = new LinearLayout(getContext()); view.setOrientation(VERTICAL); return view; }
    private TextView label(String text, MaiChatTypographyTokens.Role role, int color) { return MaiChatTheme.text(getContext(), text, role, color); }
    private Button button(String label) {
        Button view = new Button(getContext()); view.setText(label); view.setAllCaps(false);
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL); view.setTextColor(MaiChatTheme.TEXT);
        view.setBackground(MaiChatTheme.bordered(MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 9, getContext())); return view;
    }
    private static void detach(View view) { if (view.getParent() instanceof ViewGroup) ((ViewGroup) view.getParent()).removeView(view); }
    private int dp(int value) { return MaiChatTheme.dp(getContext(), value); }
    private static String fieldTitle(String field) { return field.equals("input") ? "参数" : field.equals("output") ? "输出" : field.equals("workingDirectory") ? "工作目录" : "错误"; }
    private static String mediaActionLabel(MessagePresentation.MediaAction action) {
        switch (action) {
            case SAVE: return "保存到相册"; case SHARE: return "分享媒体"; case DOWNLOAD: return "下载附件";
            case PUBLISH_REMOTE_IMAGE: return "加载图片"; case PUBLISH_VIDEO_CIRCLE: return "发布到视频圈";
            case SAVE_CLOUD: return "保存到我的云盘"; case SHARE_DIAGNOSTIC: return "分享排障日志";
            default: return "打开";
        }
    }
    private static String timestamp(long millis) {
        Date date = new Date(millis); Calendar now = Calendar.getInstance(), value = Calendar.getInstance(); value.setTime(date);
        if (sameDay(now, value)) return new SimpleDateFormat("HH:mm", Locale.CHINA).format(date);
        now.add(Calendar.DAY_OF_YEAR, -1);
        if (sameDay(now, value)) return "昨天 " + new SimpleDateFormat("HH:mm", Locale.CHINA).format(date);
        return new SimpleDateFormat("M 月 d 日 HH:mm", Locale.CHINA).format(date);
    }
    private static boolean sameDay(Calendar left, Calendar right) {
        return left.get(Calendar.ERA) == right.get(Calendar.ERA) && left.get(Calendar.YEAR) == right.get(Calendar.YEAR)
            && left.get(Calendar.DAY_OF_YEAR) == right.get(Calendar.DAY_OF_YEAR);
    }
}
