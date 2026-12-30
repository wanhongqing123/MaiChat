package com.kongshang.maichat;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

// A display-only view shared by the open room, tool disclosure and recent list.
// Never move a reply to a different request or modify the delivery journal.
final class StudioTimeline {
    enum Kind { INPUT, STEP, FILE, RESPONSE }

    static final class Row {
        final StudioInbox.Turn turn;
        final Kind kind;
        final StudioInbox.Shared file;
        final List<StudioCommentary.Paragraph> steps = new ArrayList<>();
        long time;

        Row(StudioInbox.Turn turn, Kind kind, long time, StudioInbox.Shared file) {
            this.turn = turn;
            this.kind = kind;
            this.time = time;
            this.file = file;
        }
    }

    static List<Row> rows(StudioInbox.Room room) {
        List<Row> events = new ArrayList<>();
        List<StudioInbox.Turn> visible = room.displayTurns();
        for (StudioInbox.Turn turn : visible) {
            if (turn.input != null) {
                events.add(new Row(turn, Kind.INPUT, turn.created, null));
            }
            if (turn.turnId() != null) appendSteps(events, turn);
            for (StudioInbox.Shared file : turn.files)
                events.add(new Row(turn, Kind.FILE, file.created, file));
            if (turn.response != null) events.add(new Row(turn, Kind.RESPONSE, turn.answered, null));
        }
        if (!room.history.isEmpty() && !room.turns.isEmpty()) {
            // A more complete reply can win displayTurns() while the live
            // journal alone has the edit, or history alone has the send.
            // Merge these actions by their separate IDs, never by path.
            Set<StudioInbox.Turn> shown = new HashSet<>(visible);
            Set<String> sends = new HashSet<>(), changes = new HashSet<>();
            for (Row row : events) {
                if (row.kind == Kind.FILE) sends.add(row.file.frame.id);
                if (row.kind == Kind.STEP) changes.add(row.turn.turnId()+"/"+row.steps.get(0).key);
            }
            for (List<StudioInbox.Turn> journal : Arrays.asList(room.turns,room.history)) {
                for (StudioInbox.Turn turn : journal) {
                    if (shown.contains(turn)) continue;
                    for (StudioCommentary.Paragraph step : turn.commentary.complete()) {
                        if (step.tool == null || step.tool.file == null ||
                                !changes.add(turn.turnId()+"/"+step.key)) continue;
                        Row row = new Row(turn,Kind.STEP,Math.max(turn.created,step.completedAt),null);
                        row.steps.add(step);
                        events.add(row);
                    }
                    for (StudioInbox.Shared file : turn.files) if (sends.add(file.frame.id))
                        events.add(new Row(turn,Kind.FILE,file.created,file));
                }
            }
        }
        // List.sort is stable. Equal times retain source order, including the
        // terminal row after steps clamped to its time.
        events.sort(Comparator.comparingLong(row -> row.time));
        List<Row> result = new ArrayList<>();
        Row previous = null;
        for (Row row : events) {
            // Form tool runs only after interleaving. A follow-up must remain
            // between the two steps even when both belong to the same request.
            if (previous != null && previous.turn == row.turn && row.kind == Kind.STEP
                    && previous.kind == Kind.STEP && StudioCommentary.adjacentTools(
                        previous.steps.get(previous.steps.size()-1), row.steps.get(0))) {
                previous.steps.add(row.steps.get(0));
                previous.time = row.time;
            } else {
                result.add(row);
                previous = row;
            }
        }
        return result;
    }

    private static void appendSteps(List<Row> events, StudioInbox.Turn turn) {
        List<StudioCommentary.Paragraph> complete = turn.commentary.complete();
        // Preserve the time slots of completed paragraphs, assigning them in
        // sequence order within this turn only. A late fragment cannot move
        // the final answer, and the long-answer marker owns exactly one row.
        long[] times = new long[complete.size()];
        int start = events.size(), count = 0;
        for (StudioCommentary.Paragraph step : complete) {
            if (step.key.equals(turn.longItem)) continue;
            long time = Math.max(turn.created, step.completedAt);
            times[count++] = turn.response == null ? time : Math.min(time, turn.answered);
            Row row = new Row(turn, Kind.STEP, 0, null);
            row.steps.add(step);
            events.add(row);
        }
        Arrays.sort(times, 0, count);
        for (int i=0; i<count; i++) events.get(start+i).time = times[i];
    }

    private StudioTimeline() {}
}
