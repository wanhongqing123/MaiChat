// One transient activity tail outside historical message rows.
// Both source adapters project their existing runtime state into this immutable
// display value. It neither publishes a signal nor creates a second retry loop.
package com.kongshang.maichat;

import java.util.Objects;

final class MessageActivityPresentation {
    enum Kind { HUMAN_TYPING, WORKING, THINKING, TOOL, WAITING_FOR_APPROVAL, RETRYING, WAITING_FOR_CONNECTION }
    final MessagePresentation.Scope scope;
    final String activityId, turnId, label;
    final long sourceRevision, phaseStartedAtMillis, taskStartedAtMillis;
    final Kind kind;
    MessageActivityPresentation(MessagePresentation.Scope scope, String activityId, String turnId,
                                long sourceRevision, Kind kind, String label,
                                long phaseStartedAtMillis, long taskStartedAtMillis) {
        this.scope = Objects.requireNonNull(scope); this.activityId = Objects.requireNonNull(activityId);
        this.turnId = Objects.requireNonNull(turnId); this.sourceRevision = sourceRevision;
        this.kind = Objects.requireNonNull(kind); this.label = Objects.requireNonNull(label);
        this.phaseStartedAtMillis = phaseStartedAtMillis; this.taskStartedAtMillis = taskStartedAtMillis;
    }
}
