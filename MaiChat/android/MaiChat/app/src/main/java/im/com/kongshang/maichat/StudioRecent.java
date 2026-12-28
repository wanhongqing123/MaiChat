package com.kongshang.maichat;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// This is a projection of the authorized inbox. Receipts, catalog entries and
// progress must not reorder conversations or leak protocol instructions.
final class StudioRecent {
    private static final Pattern RECORDING = Pattern.compile("studio-voice-([1-9][0-9]{0,5})s[.]m4a");
    final StudioInbox.Device device;
    final StudioInbox.Room room;
    final String title;
    String preview = "";
    long time = -1;

    static int seconds(StudioFrame frame) {
        if (frame.file == null || !"file".equals(frame.file.kind)) return 0;
        Matcher matcher = RECORDING.matcher(frame.file.name);
        return matcher.matches() ? Integer.parseInt(matcher.group(1)) : 0;
    }
    static String caption(StudioFrame frame) {
        // Recognize legacy workstation replies only. Never hide an owner's literal caption.
        if ("attachment".equals(frame.kind) && (frame.text.equals("请听这条语音并回复")
                || frame.text.equals("请查看图片") || frame.text.equals("请查看文件"))) return "";
        return frame.text;
    }
    private static String summary(StudioFrame frame) {
        if (seconds(frame) > 0) return "[语音] " + seconds(frame) + "″";
        String text = caption(frame);
        if (frame.file == null || !text.isEmpty()) return text;
        return "image".equals(frame.file.kind) ? "[图片]" : "[文件] " + frame.file.name;
    }
    private void consider(long when, String text) {
        if (when < time || text == null || text.trim().isEmpty()) return;
        time = when;
        preview = text.replace('\n', ' ').trim();
    }
    StudioRecent(StudioInbox.Device device, StudioInbox.Room room) {
        this.device = device;
        this.room = room;
        title = device.conversationTitle(room.id);
        for (StudioInbox.Turn turn : room.displayTurns()) {
            if (turn.input != null) consider(turn.created, summary(turn.input));
            // A late progress packet cannot displace the final answer.
            if (turn.response == null)
                for (StudioCommentary.Paragraph step : turn.commentary.complete()) consider(turn.created, step.body);
            consider(turn.answered, turn.visibleResponse());
            for (StudioInbox.Shared shared : turn.files) consider(shared.created, summary(shared.frame));
        }
    }
    static List<StudioRecent> list(WorkstationChannel channel, String query) {
        List<StudioRecent> result = new ArrayList<>();
        if (channel == null || !channel.current()) return result;
        for (StudioInbox.Device device : channel.devices()) {
            if (!channel.readable(device)) continue;
            for (StudioInbox.Room room : device.rooms.values()) {
                if (room.turns.isEmpty() && room.history.isEmpty()) continue;
                StudioRecent item = new StudioRecent(device, room);
                if (item.time >= 0 && (query.isEmpty() || item.title.toLowerCase(Locale.ROOT).contains(query)
                        || item.preview.toLowerCase(Locale.ROOT).contains(query))) result.add(item);
            }
        }
        return result;
    }
}
