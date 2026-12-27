package com.kongshang.maichat;

import android.view.View;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.function.BooleanSupplier;
import java.util.function.Consumer;

// Map the existing inbox to the ordinary message renderer without injecting
// workstation frames into the friend transport, search index or tool handler.
final class StudioMessages implements MessageRowActions {
    private final StudioDialog dialog;
    private final StudioInbox.Room room;
    private final StudioFiles local;
    private final VoicePlaybackController playback;
    private final String audio;
    private StudioInbox.Device device;
    private StudioInbox.Turn turn;
    private List<StudioCommentary.Paragraph> steps;
    private BooleanSupplier attached = () -> false;

    StudioMessages(StudioDialog dialog, StudioInbox.Room room, String id, StudioFiles local,
                   VoicePlaybackController playback) {
        this.dialog = dialog;
        this.room = room;
        this.local = local;
        this.playback = playback;
        audio = "studio/" + System.identityHashCode(room) + "/" + id;
    }

    MessageRowView render(StudioInbox.Device device, String id, String body, boolean outgoing,
                          long time, int seconds, boolean failed) {
        MessagePresentation.Scope scope = new MessagePresentation.Scope(device.peer, 0,
            MessagePresentation.Channel.PRIVATE_IM, room.id, device.id, device.grant);
        MessagePresentation.Source source = new MessagePresentation.Source(scope, id, id, "", "", "", "", "", "", "");
        List<MessagePresentation.Block> blocks = new ArrayList<>();
        if (local != null) {
            String path = local.original.getAbsolutePath();
            MessagePresentation.MediaKind kind = seconds > 0 ? MessagePresentation.MediaKind.VOICE
                : "image".equals(local.info.kind) ? MessagePresentation.MediaKind.IMAGE : MessagePresentation.MediaKind.FILE;
            MessagePresentation.Media media = new MessagePresentation.Media("original", source, 0, kind,
                MessagePresentation.MediaState.READY, id, path, local.info.name,
                seconds > 0 ? "audio/mp4" : "application/octet-stream",
                new MessagePresentation.LocalDisplay(path, true, local.info.size), 0, 0, seconds * 1000L, 0, "",
                Collections.singletonList(seconds > 0 ? MessagePresentation.MediaAction.PLAY : MessagePresentation.MediaAction.OPEN));
            blocks.add(media.withPlaying(playback != null && playback.isPlaying(audio)));
        }
        if (body != null && !body.isEmpty()) blocks.add(new MessagePresentation.Text("text", source, 0, body, local != null, false));
        MessageRowView view = new MessageRowView(dialog.getContext(), this, null, null);
        view.bind(new MessagePresentation(scope, source, id, time,
            outgoing ? MessagePresentation.Direction.OUTGOING : MessagePresentation.Direction.INCOMING,
            failed ? MessagePresentation.Delivery.FAILED : MessagePresentation.Delivery.NONE, blocks,
            Collections.emptyMap(), body == null ? "" : body, "", null, time > 0));
        return view;
    }

    MessageRowView renderSteps(StudioInbox.Device owner, StudioInbox.Turn input,
                               List<StudioCommentary.Paragraph> row) {
        device = owner;
        turn = input;
        steps = row;
        MessageRowView view = new MessageRowView(dialog.getContext(), this, null, null);
        view.bind(presentation(owner, room, input, row));
        return view;
    }

    // The authenticated device, room and input own the row. Only completed
    // public facts are exposed, so a card can expand but cannot execute work.
    static MessagePresentation presentation(StudioInbox.Device device, StudioInbox.Room room,
                                            StudioInbox.Turn turn, List<StudioCommentary.Paragraph> steps) {
        MessagePresentation.Scope scope = new MessagePresentation.Scope(device.peer, 0,
            MessagePresentation.Channel.REMOTE_AGENT, room.id, device.id, device.grant);
        String input = turn.input.id;
        StudioCommentary.Paragraph first = steps.get(0);
        String id = "commentary/" + input + "/" + first.key;
        List<MessagePresentation.Block> blocks = new ArrayList<>();
        List<MessagePresentation.Tool> tools = new ArrayList<>();
        List<MessagePresentation.Source> members = new ArrayList<>();
        ConversationToolStatus.Summary summary = new ConversationToolStatus.Summary();
        for (StudioCommentary.Paragraph step : steps) {
            MessagePresentation.Source source = new MessagePresentation.Source(scope, step.key, "", "", "",
                step.key, "", input, "", input);
            members.add(source);
            StudioCommentary.Tool tool = step.tool;
            if (tool == null) {
                blocks.add(new MessagePresentation.Text(step.key, source, 0, step.body, false, false));
                continue;
            }
            String label = ConversationToolStatus.label(tool.phase);
            String metadata = "步骤 " + step.seq;
            if (tool.duration != null) metadata += " · " + Math.round(tool.duration) + " 毫秒";
            if (tool.exitCode != null) metadata += " · 退出码 " + tool.exitCode;
            summary.add(tool.name, tool.phase);
            tools.add(new MessagePresentation.Tool(step.key, source, 0, label + " " + tool.name,
                tool.phase, label, metadata, "", Collections.emptyList(), "", turn.openSteps.contains(step.key), false));
        }
        if (tools.size() == 1) blocks.add(tools.get(0));
        else if (!tools.isEmpty()) {
            String key = "tools/" + first.key;
            blocks.add(new MessagePresentation.ToolRun(key, members.get(0), 0, summary.title(), "",
                tools, members, turn.openSteps.contains(key)));
        }
        return new MessagePresentation(scope, members.get(0), id, 0, MessagePresentation.Direction.INCOMING,
            MessagePresentation.Delivery.NONE, blocks, Collections.emptyMap(), first.tool == null ? first.body : "",
            "", null, false);
    }

    @Override public void lifetime(MessagePresentation.Binding binding, BooleanSupplier value) { attached = value; }
    @Override public boolean current(MessagePresentation.Binding binding) {
        return attached.getAsBoolean() && dialog.live(room);
    }
    @Override public boolean ownerCurrentForWorker(MessagePresentation.Binding binding) {
        return dialog.audioCurrent(room);
    }
    @Override public void mediaAction(MessagePresentation.Binding binding, MessagePresentation.Media media,
                                      MessagePresentation.MediaAction action) {
        if (!current(binding) || local == null) return;
        if (action == MessagePresentation.MediaAction.PLAY && playback != null) {
            dialog.play(audio, local, room);
        } else dialog.openFile(local);
    }
    @Override public void preview(MessagePresentation.Binding binding, MessagePresentation.Media media, View thumbnail) {
        if (current(binding) && local != null) dialog.openFile(local);
    }
    @Override public void perform(MessagePresentation.Action action, MessagePresentation value,
                                  MessagePresentation.Binding binding, String target) { }
    @Override public void disclosure(MessagePresentation.Binding binding, String key, boolean expanded,
                                     Consumer<MessagePresentation> callback) {
        if (turn == null || !current(binding) || room.find(turn.input.id) != turn) return;
        if (expanded) turn.openSteps.add(key);
        else turn.openSteps.remove(key);
        callback.accept(presentation(device, room, turn, steps));
    }
}
