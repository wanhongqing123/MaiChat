// Owned integration of the ordinary row callback with the real Core bounded
// detail reader. No model/tool executes, no window shows, and no SDK is linked.
#include <QApplication>
#include <QFutureWatcher>
#include <QLabel>
#include <QPushButton>
#include <QTest>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include "MaiIdGenerator.h"
#include "MaiMemoryStore.h"
#include "MaiToolDetail.h"
#include "ui/ConversationMessageView.h"
#include "agent/RemoteIMToolCardWidget.h"

class ConversationToolBackendTest final : public QObject {
    Q_OBJECT
private slots:
    void readsRealBoundedPagesWithoutSdkFrames();
};

void ConversationToolBackendTest::readsRealBoundedPagesWithoutSdkFrames() {
    std::shared_ptr<MaiSessionStore> store = makeMaiMemoryStore();
    MaiSession session;
    session.id = MaiIdGenerator::newSessionId();
    store->putSession(session);
    MaiToolPart tool;
    tool.tool = "exec_command";
    tool.callId = "owned-provider-call";
    tool.input = "{\"cmd\":\"owned fixture; never executed\"}";
    tool.output = "HEAD_" + std::string(10000, 'x') + "_REAL_BACKEND_TAIL";
    tool.state = MaiToolState::Completed;
    MaiMessage message;
    message.id = MaiIdGenerator::newMessageId();
    message.role = MaiRole::Assistant;
    const std::string partId = MaiIdGenerator::newPartId();
    message.parts.push_back({partId, tool, 1});
    store->putMessage(session.id, message);
    ConversationToolPresentation data;
    data.messageId = QString::fromStdString(message.id);
    data.partId = QString::fromStdString(partId);
    data.toolName = QStringLiteral("exec_command");
    data.displayName = QStringLiteral("Shell");
    data.state = QStringLiteral("completed");
    data.fields[ConversationToolField::Output] = {{}, QStringLiteral("读取"), true, true, true, false};
    ConversationMessageView::Presentation value;
    value.message.id = data.partId;
    value.logicalMessageId = data.messageId;
    value.tool = data;
    value.toolExpanded = true;
    value.availableWidth = 640;
    QVERIFY(!value.message.hasToolCard);
    QVERIFY(value.toolCard.isEmpty());
    std::size_t cursor = 0;
    std::string revision;
    QString text;
    int delivered = 0;
    std::atomic<int> calls{0};
    std::atomic<bool> onGui{false};
    std::vector<std::size_t> observedOffsets;
    QString error;
    auto* gui = QThread::currentThread();
    ConversationMessageView* target = nullptr;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.loadToolField = [&](const ConversationToolFieldRequest& request) {
        QCOMPARE(request.messageId, data.messageId);
        QCOMPARE(request.partId, data.partId);
        QCOMPARE(request.field, ConversationToolField::Output);
        MaiToolDetailQuery query;
        query.messageId = request.messageId.toStdString();
        query.partId = request.partId.toStdString();
        query.field = "output";
        query.offsetBytes = cursor;
        query.maxBytes = 4096;
        query.expectedRevision = revision;
        data.fields[ConversationToolField::Output].enabled = false;
        target->updateToolPresentation(data);
        const auto current = target->actionLease();
        auto* watcher = new QFutureWatcher<MaiResult<MaiToolDetailPage>>(target);
        connect(watcher, &QFutureWatcher<MaiResult<MaiToolDetailPage>>::finished, target, [&, watcher, current] {
            const auto result = watcher->result();
            watcher->deleteLater();
            if (!current()) return;
            ++delivered;
            if (!result) {
                error = QString::fromStdString(result.error().message());
                return;
            }
            const auto& page = result.value();
            QCOMPARE(page.messageId, message.id);
            QCOMPARE(page.partId, partId);
            QCOMPARE(page.offsetBytes, cursor);
            QVERIFY(page.sourceBytesRead <= 4096);
            QVERIFY(page.textIsValidUtf8);
            cursor = page.nextOffsetBytes;
            revision = page.revision;
            text += QString::fromUtf8(page.text.data(), int(page.text.size()));
            auto& field = data.fields[ConversationToolField::Output];
            field.text = text;
            field.canLoad = cursor != 0;
            field.enabled = true;
            field.button = QStringLiteral("继续加载");
            target->updateToolPresentation(data);
        });
        watcher->setFuture(QtConcurrent::run([&, store, owner = session.id, query] {
            if (QThread::currentThread() == gui) onGui.store(true);
            ++calls;
            observedOffsets.push_back(query.offsetBytes);
            return maiReadToolDetail(*store, owner, query);
        }));
    };
    ConversationMessageView row(value, actions);
    target = &row;
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QVERIFY(card->card().isEmpty());
    QPushButton* more = nullptr;
    QLabel* output = nullptr;
    for (auto* button : row.findChildren<QPushButton*>(QStringLiteral("remoteAgentToolFieldMore")))
        if (button->property("detailField") == QStringLiteral("output")) more = button;
    for (auto* label : row.findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
        if (label->property("detailField") == QStringLiteral("output")) output = label;
    QVERIFY(more && output);
    for (int page = 1; page <= 3; ++page) {
        QVERIFY(more->isEnabled());
        more->click();
        QTRY_COMPARE(delivered, page);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
        if (page == 1)
            output->setSelection(0, 4);
        else
            QCOMPARE(output->selectedText(), QStringLiteral("HEAD"));
    }
    QCOMPARE(calls.load(), 3);
    QVERIFY(!onGui.load());
    QCOMPARE(observedOffsets, std::vector<std::size_t>({0, 4096, 8192}));
    QCOMPARE(output->text(), QString::fromStdString(tool.output));
    QVERIFY(more->isHidden());
    QVERIFY(cursor == 0 && !revision.empty());
}

QTEST_MAIN(ConversationToolBackendTest)
#include "ConversationToolBackendTest.moc"
