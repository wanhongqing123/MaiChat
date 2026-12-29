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

    // Only live inputs can own the transient tail. A newer unsent or queued
    // prompt must not reset the running request's phase or total duration.
    static MessageActivityPresentation activity(StudioInbox.Device device, StudioInbox.Room room) {
        if (!device.active() || device.rooms.get(room.id) != room) return null;
        for (int i = room.turns.size()-1; i >= 0; i--) {
            StudioInbox.Turn turn = room.turns.get(i);
            if (turn.input == null || turn.phase == null || turn.response != null) continue;
            if (room.history.stream().anyMatch(saved -> saved.input != null && saved.response != null
                    && saved.input.id.equals(turn.input.id))) continue;
            String label = turn.phase == MessageActivityPresentation.Kind.TOOL ? "正在使用工具"
                : turn.phase == MessageActivityPresentation.Kind.WAITING_FOR_APPROVAL ? "等待确认" : "正在执行";
            MessagePresentation.Scope scope = new MessagePresentation.Scope(device.peer, 0,
                MessagePresentation.Channel.REMOTE_AGENT, room.id, device.id, device.grant);
            return new MessageActivityPresentation(scope,turn.input.id,turn.input.id,turn.phaseStarted,
                turn.phase,label,turn.phaseStarted,turn.created);
        }
        return null;
    }

    private long stepTime;
    MessageRowView renderSteps(StudioInbox.Device owner, StudioTimeline.Row line) {
        StudioInbox.Turn input = line.turn;
        List<StudioCommentary.Paragraph> row = line.steps;
        stepTime = line.time;
        device = owner;
        turn = input;
        steps = row;
        MessageRowView view = new MessageRowView(dialog.getContext(), this, null, null);
        view.bind(presentation(owner, room, input, row, dialog.detail, stepTime));
        return view;
    }

    // History contains only public facts. Detail text, when explicitly requested,
    // is overlaid from the current dialog and is never an executable action.
    static MessagePresentation presentation(StudioInbox.Device device, StudioInbox.Room room,
                                            StudioInbox.Turn turn, List<StudioCommentary.Paragraph> steps) {
        return presentation(device, room, turn, steps, null, steps.get(0).completedAt);
    }

    private static MessagePresentation presentation(StudioInbox.Device device, StudioInbox.Room room,
            StudioInbox.Turn turn, List<StudioCommentary.Paragraph> steps, StudioToolDetail detail, long time) {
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
            boolean selected = detail != null && detail.turn == turn && detail.step == step;
            StudioToolDetail.Result result = step.received != null ? step.received : selected ? detail.result : null;
            String note = result != null ? result.note : selected ? "正在读取详情…" : "";
            tools.add(new MessagePresentation.Tool(step.key, source, 0, label + " " + tool.name,
                tool.phase, label, metadata, note, result == null ? Collections.emptyList() : result.fields(source),
                "", turn.openSteps.contains(step.key), false, result != null && result.retry,
                result != null && result.truncated));
        }
        // Even a single authenticated step owns a run. Its disclosure stays
        // independent from the card when an adjacent step arrives later.
        if (!tools.isEmpty()) {
            String key = "tools/" + first.key;
            blocks.add(new MessagePresentation.ToolRun(key, members.get(0), 0, summary.title(), "",
                tools, members, turn.openSteps.contains(key)));
        }
        return new MessagePresentation(scope, members.get(0), id, time, MessagePresentation.Direction.INCOMING,
            MessagePresentation.Delivery.NONE, blocks, Collections.emptyMap(), first.tool == null ? first.body : "",
            "", null, first.tool == null && time > 0);
    }

    @Override public void lifetime(MessagePresentation.Binding binding, BooleanSupplier value) { attached = value; }
    @Override public boolean current(MessagePresentation.Binding binding) {
        return attached.getAsBoolean() && dialog.readableRoom(room);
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
        if (turn == null || !current(binding)) return;
        boolean archived = room.history.contains(turn);
        if (!archived && room.find(turn.input.id) != turn) return;
        if (expanded) turn.openSteps.add(key);
        else turn.openSteps.remove(key);
        // Group disclosure, row recycling and roster refresh never issue reads.
        // Retry is an explicit click on the detail note of the selected card.
        StudioToolDetail previous = dialog.detail;
        if (!expanded && previous != null && previous.turn == turn
                && (previous.group.equals(key) || previous.step.key.equals(key))) dialog.forgetDetail();
        if (expanded) for (StudioCommentary.Paragraph step : steps) {
            if (!step.key.equals(key) || step.tool == null) continue;
            if (!archived && step.received == null && StudioToolDetail.allowed(device, step)) {
                dialog.requestDetail(new StudioToolDetail(device, room, turn, step, "tools/" + steps.get(0).key));
                return;
            }
            if (previous != null) {
                dialog.forgetDetail();
                dialog.refreshView();
                return;
            }
        }
        callback.accept(presentation(device, room, turn, steps, dialog.detail, stepTime));
    }
}
