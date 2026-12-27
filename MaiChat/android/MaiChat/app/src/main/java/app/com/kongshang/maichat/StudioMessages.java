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
                                     Consumer<MessagePresentation> callback) { }
}
