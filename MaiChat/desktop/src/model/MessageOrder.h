#pragma once

#include <QStringView>

// Use the same total order for incremental IM insertion and projected
// workstation rows. Database history wins ties, then uses its stable ID.
// Other rows retain the order in which the source supplied equal timestamps.
struct MessageOrder {
    qint64 time;
    qsizetype position;
    QStringView historyId{};

    bool operator<(const MessageOrder& other) const {
        if (time != other.time) return time < other.time;
        if (historyId.isNull() != other.historyId.isNull()) return !historyId.isNull();
        return historyId.isNull() ? position < other.position : historyId < other.historyId;
    }
};
