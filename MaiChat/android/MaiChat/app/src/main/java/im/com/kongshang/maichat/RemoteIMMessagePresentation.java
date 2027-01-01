// Read-only adapter of the accepted IM domain model.
// No View, SDK, file probe, JSON parser, new identity or execution path.
package com.kongshang.maichat;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.EnumMap;
import java.util.List;
import java.util.Map;
import java.util.function.Function;

final class RemoteIMMessagePresentation {
    // Only ordinary chat owns the transport ID. Creator and Studio actions stay separate.
    static MessagePresentation withRecall(MessagePresentation value) {
        if ((value.source.scope.channel != MessagePresentation.Channel.PRIVATE_IM
                    && value.source.scope.channel != MessagePresentation.Channel.GROUP_IM)
                || value.direction != MessagePresentation.Direction.OUTGOING
                || value.delivery != MessagePresentation.Delivery.NONE || value.source.transportMessageId.isEmpty()
                || "消息已撤回".equals(value.copyBody)) return value;
        long age = System.currentTimeMillis() - value.createdAtMillis;
        if (age < 0 || age > 120000) return value;
        EnumMap<MessagePresentation.Action,Boolean> actions = new EnumMap<>(MessagePresentation.Action.class);
        actions.putAll(value.actions);
        actions.put(MessagePresentation.Action.RECALL, true);
        return value.withActions(actions);
    }

    static MessagePresentation groupSummary(MessagePresentation.Scope scope, ChatMessageRows.Group group,
            Function<RemoteIMMessage, String> copyInfo) {
        MessagePresentation.Source source = source(scope, group.members.get(0), null);
        List<MessagePresentation.Source> originals = new ArrayList<>(); StringBuilder body = new StringBuilder(), info = new StringBuilder();
        for (RemoteIMMessage member : group.members) {
            originals.add(source(scope, member, null));
            if (body.length() > 0) body.append("\n\n"); body.append(member.text());
            if (info.length() > 0) info.append("\n\n"); info.append(copyInfo.apply(member));
        }
        EnumMap<MessagePresentation.Action, Boolean> actions = new EnumMap<>(MessagePresentation.Action.class);
        actions.put(MessagePresentation.Action.QUOTE, false); actions.put(MessagePresentation.Action.FORWARD, true);
        actions.put(MessagePresentation.Action.COPY_BODY, true); actions.put(MessagePresentation.Action.COPY_INFO, true);
        MessagePresentation.ToolRun summary = new MessagePresentation.ToolRun(group.key, source, 0, group.title, "",
            Collections.emptyList(), originals, group.expanded);
        return new MessagePresentation(scope, source, group.key, group.members.get(0).createdAtMillis(), MessagePresentation.Direction.INCOMING,
            MessagePresentation.Delivery.NONE, Collections.singletonList(summary), actions, body.toString(), info.toString(),
            new MessagePresentation.Forward(Collections.singletonList(new MessagePresentation.ForwardPart(body.toString(), null))), false);
    }
    static MessagePresentation projectGroup(MessagePresentation.Scope scope, RemoteIMGroupMessage message,
            String owner, String senderName) {
        MessagePresentation.Source source = new MessagePresentation.Source(scope, message.id(), message.remoteId(), "", "", "", "", "", "", "");
        List<MessagePresentation.Block> blocks = new ArrayList<>();
        boolean outgoing = owner.equals(message.senderId());
        if (!outgoing) blocks.add(new MessagePresentation.Metadata("sender:" + message.id(), source, senderName));
        // Adapt the group envelope, then use the ordinary renderer for attachments,
        // caption placement, original-file names and playable voice durations.
        MessagePresentation content = null;
        RemoteIMMessage media = message.media();
        if (media != null) {
            RemoteIMMessage typed = new RemoteIMMessage(message.id(), message.remoteId(), message.senderId(),
                message.groupId(), media.text(), outgoing ? RemoteIMMessage.Direction.OUTGOING : RemoteIMMessage.Direction.INCOMING,
                RemoteIMMessage.Status.valueOf(message.status().name()), message.createdAtMillis(), media.imageAttachment(),
                media.voiceAttachment(), media.fileAttachment(), media.videoAttachment(), RemoteIMOrigin.HUMAN);
            typed.setCaptionAbove(media.captionAbove());
            content = project(scope, typed, null, null, null, id -> senderName, message.text());
            blocks.addAll(content.blocks);
        } else blocks.add(new MessagePresentation.Text("body:" + message.id(), source, 0, message.text(), false, false));
        EnumMap<MessagePresentation.Action, Boolean> actions = new EnumMap<>(MessagePresentation.Action.class);
        // The ordinary group-send API has no quote field. The common menu must
        // not invent a private-message/SDK target for a group source.
        actions.put(MessagePresentation.Action.QUOTE, false); actions.put(MessagePresentation.Action.FORWARD, true);
        actions.put(MessagePresentation.Action.COPY_BODY, true); actions.put(MessagePresentation.Action.COPY_INFO, true);
        MessagePresentation.Delivery delivery = message.status() == RemoteIMGroupMessage.Status.FAILED ? MessagePresentation.Delivery.FAILED
            : message.status() == RemoteIMGroupMessage.Status.PENDING ? MessagePresentation.Delivery.PENDING : MessagePresentation.Delivery.NONE;
        String info = "群组：" + message.groupId() + "\n发送人：" + message.senderId() + "\n消息：" + message.id()
            + "\n时间：" + message.createdAtMillis() + "\n内容：\n" + message.text();
        return new MessagePresentation(scope, source, message.id(), message.createdAtMillis(), outgoing ? MessagePresentation.Direction.OUTGOING
            : MessagePresentation.Direction.INCOMING, delivery, blocks, actions, message.text(), info,
            content != null ? content.forward :
                new MessagePresentation.Forward(Collections.singletonList(new MessagePresentation.ForwardPart(message.text(), null))), true);
    }
    static MessagePresentation project(MessagePresentation.Scope scope, RemoteIMMessage message,
            RemoteIMApprovalDisplayPolicy.State approval, RemoteIMToolCard card,
            RemoteIMToolCardView.State disclosure, Function<String, String> quoteSender, String copyInfo) {
        MessagePresentation.Source source = source(scope, message, card);
        List<MessagePresentation.Block> blocks = new ArrayList<>();
        if (message.quote() != null) {
            RemoteIMQuote quote = message.quote();
            MessagePresentation.Source target = quote.messageId().isEmpty() ? null
                : new MessagePresentation.Source(scope, quote.messageId(), quote.messageId(), "", "", "", "", "", "", "");
            blocks.add(new MessagePresentation.Quote("quote:" + message.id(), source, 0,
                quoteSender.apply(quote.senderId()), quote.digest(), target));
        }
        String caption = RemoteIMAttachmentCaptionPolicy.caption(message);
        RemoteIMAttachmentCaptionPolicy.Placement placement = RemoteIMAttachmentCaptionPolicy.placement(message);
        if (placement == RemoteIMAttachmentCaptionPolicy.Placement.ABOVE)
            blocks.add(new MessagePresentation.Text("caption-above:" + message.id(), source, 0, caption, true, false));
        MessagePresentation.Media media = null;
        if (message.imageAttachment() != null) {
            RemoteIMImageAttachment image = message.imageAttachment();
            media = media(source, message.id(), MessagePresentation.MediaKind.IMAGE, image.localPath(), "图片", "image/*",
                image.width(), image.height(), image.sizeBytes(), 0, "");
        } else if (message.videoAttachment() != null) {
            RemoteIMVideoAttachment video = message.videoAttachment();
            media = media(source, message.id(), MessagePresentation.MediaKind.VIDEO, video.localPath(), "视频", "video/*",
                video.width(), video.height(), video.sizeBytes(), video.durationSeconds() * 1000L, video.hasCover() ? video.coverPath() : "");
        } else if (message.voiceAttachment() != null) {
            RemoteIMVoiceAttachment voice = message.voiceAttachment();
            media = media(source, message.id(), MessagePresentation.MediaKind.VOICE, voice.localPath(), "语音", "audio/*",
                0, 0, 0, voice.durationSeconds() * 1000L, "");
        } else if (message.fileAttachment() != null) {
            RemoteIMFileAttachment file = message.fileAttachment();
            media = media(source, message.id(), MessagePresentation.MediaKind.FILE, file.localPath(), file.fileName(), file.mimeType(),
                0, 0, file.sizeBytes(), 0, "");
        }
        if (media != null) blocks.add(media);
        else if (card != null) blocks.add(tool(source, message.id(), card,
            disclosure == null ? new RemoteIMToolCardView.State() : disclosure));
        else blocks.add(new MessagePresentation.Text("body:" + message.id(), source, 0, message.text(), false, false));
        if (placement == RemoteIMAttachmentCaptionPolicy.Placement.BELOW)
            blocks.add(new MessagePresentation.Text("caption-below:" + message.id(), source, 0, caption, true, false));
        if (message.approvalRequest() != null) blocks.add(approval(source, message, approval));
        EnumMap<MessagePresentation.Action, Boolean> actions = new EnumMap<>(MessagePresentation.Action.class);
        for (MessagePresentation.Action action : new MessagePresentation.Action[]{MessagePresentation.Action.QUOTE,
            MessagePresentation.Action.FORWARD, MessagePresentation.Action.COPY_BODY, MessagePresentation.Action.COPY_INFO}) actions.put(action, true);
        List<MessagePresentation.ForwardPart> forwarded = new ArrayList<>();
        if (media == null) forwarded.add(new MessagePresentation.ForwardPart(message.text(), null));
        else {
            if (!caption.isEmpty() && placement == RemoteIMAttachmentCaptionPolicy.Placement.ABOVE)
                forwarded.add(new MessagePresentation.ForwardPart(caption, null));
            forwarded.add(new MessagePresentation.ForwardPart("", media));
            if (!caption.isEmpty() && placement == RemoteIMAttachmentCaptionPolicy.Placement.BELOW)
                forwarded.add(new MessagePresentation.ForwardPart(caption, null));
        }
        MessagePresentation.Delivery delivery = message.status() == RemoteIMMessage.Status.FAILED ? MessagePresentation.Delivery.FAILED
            : message.status() == RemoteIMMessage.Status.PENDING ? MessagePresentation.Delivery.PENDING : MessagePresentation.Delivery.NONE;
        return new MessagePresentation(scope, source, message.id(), message.createdAtMillis(),
            message.direction() == RemoteIMMessage.Direction.OUTGOING ? MessagePresentation.Direction.OUTGOING : MessagePresentation.Direction.INCOMING,
            delivery, blocks, actions, message.text(), copyInfo, new MessagePresentation.Forward(forwarded), true);
    }

    static MessagePresentation.Source source(MessagePresentation.Scope scope, RemoteIMMessage message, RemoteIMToolCard card) {
        return new MessagePresentation.Source(scope, message.id(), clean(message.remoteId()), message.toolCardScope(),
            card == null ? "" : message.id(), "", "", "", card == null ? "" : card.taskId,
            message.approvalRequest() == null ? "" : message.approvalRequest().token());
    }
    private static MessagePresentation.Media media(MessagePresentation.Source source, String id, MessagePresentation.MediaKind kind,
            String path, String name, String mime, int width, int height, long bytes, long duration, String cover) {
        return new MessagePresentation.Media("media:" + id, source, 0, kind,
            path.isEmpty() ? MessagePresentation.MediaState.UNAVAILABLE : MessagePresentation.MediaState.READY,
            "", path, name, mime, path.isEmpty() ? null : new MessagePresentation.LocalDisplay(path, false, bytes),
            width, height, duration, 0, "", Arrays.asList(kind == MessagePresentation.MediaKind.AUDIO || kind == MessagePresentation.MediaKind.VOICE
                ? MessagePresentation.MediaAction.PLAY : MessagePresentation.MediaAction.PREVIEW), cover);
    }
    static MessagePresentation.Tool tool(MessagePresentation.Source source, String key, RemoteIMToolCard card,
            RemoteIMToolCardView.State state) {
        List<MessagePresentation.ToolField> fields = new ArrayList<>(); StringBuilder details = new StringBuilder();
        for (String name : new String[]{"input", "workingDirectory", "output", "error"}) {
            String raw = name.equals("input") ? card.input : name.equals("workingDirectory") ? card.workingDirectory
                : name.equals("output") ? card.output : card.error;
            int end = Math.min(raw.length(), state.limits.getOrDefault(name, 8192));
            if (end > 0 && end < raw.length() && Character.isHighSurrogate(raw.charAt(end - 1))) end--;
            String shown = raw.substring(0, end);
            fields.add(new MessagePresentation.ToolField(source, card.tool, name, "", shown, 0,
                shown.getBytes(StandardCharsets.UTF_8).length, end < raw.length(), false, ""));
            if (!raw.isEmpty()) {
                if (details.length() > 0) details.append("\n\n");
                details.append(name.equals("input") ? "参数" : name.equals("workingDirectory") ? "工作目录" : name.equals("output") ? "输出" : "错误")
                    .append('\n').append(shown);
            }
        }
        String status = card.title.contains(" ") ? card.title.substring(0, card.title.indexOf(' ')) : card.title;
        return new MessagePresentation.Tool("tool:" + key, source, 0, card.title,
            card.phase, status, card.metadata, card.note,
            fields, details.toString(), state.expanded, false);
    }
    private static MessagePresentation.DecisionBlock approval(MessagePresentation.Source source, RemoteIMMessage message,
            RemoteIMApprovalDisplayPolicy.State state) {
        List<MessagePresentation.DecisionOption> options = new ArrayList<>();
        String title; MessagePresentation.DecisionState phase;
        switch (state) {
            case SENDING: title = "◷  审批选择正在发送…"; phase = MessagePresentation.DecisionState.SENDING; break;
            case SENT: title = "✓  审批选择已发送"; phase = MessagePresentation.DecisionState.RESOLVED; break;
            case RESOLVED: title = "✓  审批已处理"; phase = MessagePresentation.DecisionState.RESOLVED; break;
            case AUTO_DECLINED: title = "✕  审批已因新消息自动拒绝"; phase = MessagePresentation.DecisionState.AUTO_DECLINED; break;
            default: title = ""; phase = MessagePresentation.DecisionState.AVAILABLE;
        }
        if (phase == MessagePresentation.DecisionState.AVAILABLE) for (RemoteIMApprovalAction action : message.approvalRequest().actions())
            options.add(new MessagePresentation.DecisionOption(action == RemoteIMApprovalAction.REJECT ? MessagePresentation.Decision.DENY
                : action == RemoteIMApprovalAction.APPROVE_PREFIX ? MessagePresentation.Decision.APPROVE_REMEMBER : MessagePresentation.Decision.APPROVE_ONCE,
                action.wireValue(), action.title(), true));
        return new MessagePresentation.DecisionBlock("approval:" + message.id(), source, 0,
            MessagePresentation.DecisionKind.IM_APPROVAL, phase, message.approvalRequest().token(), title, "", options);
    }
    private static String clean(String value) { return value == null ? "" : value; }
    static MessageActivityPresentation activity(MessagePresentation.Scope scope, RemoteIMActivitySignal signal) {
        MessageActivityPresentation.Kind kind = signal.kind == RemoteIMActivitySignal.Kind.HUMAN_TYPING ? MessageActivityPresentation.Kind.HUMAN_TYPING
            : signal.kind == RemoteIMActivitySignal.Kind.MACHINE_THINKING ? MessageActivityPresentation.Kind.THINKING
            : signal.kind == RemoteIMActivitySignal.Kind.MACHINE_TOOL ? MessageActivityPresentation.Kind.TOOL
            : signal.kind == RemoteIMActivitySignal.Kind.MACHINE_WAITING ? MessageActivityPresentation.Kind.WAITING_FOR_APPROVAL : MessageActivityPresentation.Kind.WORKING;
        return new MessageActivityPresentation(scope, signal.activityId, "", signal.sequence, kind,
            kind == MessageActivityPresentation.Kind.HUMAN_TYPING ? "对方正在输入" : signal.kind.label.replace("…", ""), signal.startedAtMs, signal.taskStartedAtMs);
    }

}
