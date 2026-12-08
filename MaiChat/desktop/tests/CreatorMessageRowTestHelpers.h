#pragma once

#include <QSet>
#include <QApplication>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <algorithm>

#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"
#include "ui/ConversationMessageView.h"

// Read actual active source rows, including offscreen materialized owners.
// Retained dormant pages and non-message controls cannot satisfy readiness.
namespace CreatorMessageRowTestHelpers {
inline QList<ConversationMessageView*> rows(const MarkdownView& view) {
    QList<ConversationMessageView*> result;
    for (auto* widget :
         view.viewport()->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
        auto* row = dynamic_cast<ConversationMessageView*>(widget);
        if (!row) continue;
        const auto item = row->property("sourceItemId").toString();
        if (row->property("sourceEntityKind") == QStringLiteral("message") && !item.isEmpty() &&
            view.contains(item))
            result.append(row);
    }
    std::sort(result.begin(), result.end(), [&view](auto* first, auto* second) {
        return view.itemRect(first->property("sourceItemId").toString()).top() <
               view.itemRect(second->property("sourceItemId").toString()).top();
    });
    return result;
}
inline QSet<QString> ownerIds(const MarkdownView& view) {
    QSet<QString> result;
    for (const auto* row : rows(view)) result.insert(row->logicalMessageId());
    return result;
}
inline ConversationMessageView* fragment(const MarkdownView& view, const QString& item) {
    for (auto* row : rows(view))
        if (row->property("sourceItemId").toString() == item) return row;
    return nullptr;
}
inline ConversationMessageView* message(const MarkdownView& view, const QString& id,
                                        bool last = true) {
    ConversationMessageView* found = nullptr;
    for (auto* row : rows(view))
        if (row->logicalMessageId() == id) {
            found = row;
            if (!last) break;
        }
    return found;
}
inline QList<ConversationMessageView*> ownerRows(const QWidget& root) {
    const auto* view = root.findChild<MarkdownView*>();
    if (!view) return {};
    QList<ConversationMessageView*> result;
    QSet<QString> seen;
    const auto fragments = rows(*view);
    for (auto it = fragments.crbegin(); it != fragments.crend(); ++it)
        if (!seen.contains((*it)->logicalMessageId())) {
            seen.insert((*it)->logicalMessageId());
            result.prepend(*it);
        }
    return result;
}
inline ConversationMessageView* owner(const QWidget& root, const QString& id) {
    const auto* view = root.findChild<MarkdownView*>();
    return view ? message(*view, id) : nullptr;
}
inline QString tailItem(const MarkdownView& view, const QString& id) {
    const auto* row = message(view, id);
    return row ? row->property("sourceItemId").toString() : QString();
}
inline int timestampFragments(const MarkdownView& view, const QString& id) {
    int count = 0;
    for (const auto* row : rows(view)) {
        if (row->logicalMessageId() != id) continue;
        bool stamped = false;
        for (const auto* child : row->findChildren<QWidget*>())
            if (child->objectName() == QStringLiteral("messageMarkdownView") ||
                child->objectName() == QStringLiteral("messageTimeLabel"))
                stamped |= !child->property("messageTimestamp").toString().isEmpty();
        count += stamped ? 1 : 0;
    }
    return count;
}
inline bool waitForMessage(MarkdownView& view, const QString& id, int timeout = 1500) {
    QElapsedTimer timer;
    timer.start();
    while (!message(view, id) && timer.elapsed() < timeout) QTest::qWait(1);
    return message(view, id);
}
inline bool reply(ConversationMessageView& row) {
    auto* body = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    if (!body) return false;
    bool offered = false;
    QElapsedTimer deadline;
    deadline.start();
    QTimer driver;
    driver.setInterval(5);
    QObject::connect(&driver, &QTimer::timeout, body, [&] {
        auto* popup = QApplication::activePopupWidget();
        if (popup)
            for (auto* button : popup->findChildren<QToolButton*>())
                if (button->text() == QStringLiteral("回复")) {
                    offered = true;
                    button->click();
                    return;
                }
        if (deadline.elapsed() > 1000 && popup) popup->close();
    });
    driver.start();
    const QPoint point = body->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, body->mapToGlobal(point));
    QApplication::sendEvent(body, &event);
    driver.stop();
    return offered;
}
inline QString documentText(MarkdownView& view) {
    view.selectAll();
    QString result = view.selectedText();
    view.clearSelection();
    for (const auto* row : rows(view))
        for (const auto* body : row->findChildren<MarkdownLabel*>())
            result += QLatin1Char('\n') + body->plainText();
    return result;
}
}  // namespace CreatorMessageRowTestHelpers
