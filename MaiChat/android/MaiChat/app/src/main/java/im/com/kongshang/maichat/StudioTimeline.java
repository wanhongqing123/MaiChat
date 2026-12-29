package com.kongshang.maichat;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;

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
        for (StudioInbox.Turn turn : room.displayTurns()) {
            if (turn.input != null) {
                events.add(new Row(turn, Kind.INPUT, turn.created, null));
            }
            if (turn.turnId() != null) appendSteps(events, turn);
            for (StudioInbox.Shared file : turn.files)
                events.add(new Row(turn, Kind.FILE, file.created, file));
            if (turn.response != null) events.add(new Row(turn, Kind.RESPONSE, turn.answered, null));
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
