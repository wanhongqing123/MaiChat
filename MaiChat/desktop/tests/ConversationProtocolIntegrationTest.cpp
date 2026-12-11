#include "ui/ConversationProtocolPresentation.h"
#include "MaiAgentConversationProjection.h"
#include "MaiCodexConversationProjection.h"
#include "MaiMessage.h"
#include "markdown/MarkdownLabel.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTest>

class ConversationProtocolIntegrationTest final : public QObject {
    Q_OBJECT
private slots:
    void allThreeSourcesUseOneProtocolAndOneConcreteRow();
};
void ConversationProtocolIntegrationTest::allThreeSourcesUseOneProtocolAndOneConcreteRow() {
    QStandardPaths::setTestModeEnabled(true);
    std::vector<MaiConversationMessage> snapshots;
    RemoteIMMessage im;
    im.id = "owned-im";
    im.text = "Owned IM body";
    im.direction = RemoteIMMessageDirection::Incoming;
    im.status = RemoteIMMessageStatus::Received;
    snapshots.push_back(projectImConversationMessage(im));
    MaiMessage own;
    own.id = "owned-maiagent";
    own.role = MaiRole::Assistant;
    own.parts.push_back({"owned-part", MaiTextPart{"Owned MaiAgent body"}});
    snapshots.push_back(maiProjectAgentConversationMessage(own));
    QFile fixture(QStringLiteral(MAICHAT_CODEX_MESSAGE_FIXTURE));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto packets = QJsonDocument::fromJson(fixture.readAll()).array();
    QVERIFY(!packets.isEmpty());
    const auto thread = packets.first().toObject().value("thread_id").toString().toStdString();
    const MaiConversationScope scope{{"codex", "owned-account", thread}, 77};
    for (const auto& value : packets) {
        const auto bytes = QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
        for (const auto& event :
             maiProjectCodexConversationEvent(scope, std::string_view(bytes.constData(), std::size_t(bytes.size())))) {
            const auto* message = std::get_if<MaiConversationMessage>(&event.body);
            if (message && message->id == "owned-answer" && !message->parts.front().text.empty()) {
                if (snapshots.size() == 2)
                    snapshots.push_back(*message);
                else
                    snapshots.back() = *message;
            }
        }
    }
    QCOMPARE(snapshots.size(), std::size_t(3));
    const QStringList expected{"Owned IM body", "Owned MaiAgent body", "Owned native model answer"};
    for (std::size_t index = 0; index < snapshots.size(); ++index) {
        const auto& source = snapshots[index];
        QVERIFY(!source.parts.empty());
        auto presentation = conversationProtocolPresentation(source, &source.parts.front(), {}, "12:34");
        QCOMPARE(presentation.logicalMessageId, QString::fromStdString(source.id));
        QCOMPARE(presentation.message.text, expected[int(index)]);
        ConversationMessageView row(std::move(presentation), {});
        row.setAvailableWidth(700);
        auto* body = row.findChild<MarkdownLabel*>("messageMarkdownView");
        QVERIFY(body);
        QCOMPARE(body->markdown(), expected[int(index)]);
        QCOMPARE(body->property("messageTimestamp").toString(), QStringLiteral("12:34"));
        QCOMPARE(row.logicalMessageId(), QString::fromStdString(source.id));
    }
}
QTEST_MAIN(ConversationProtocolIntegrationTest)
#include "ConversationProtocolIntegrationTest.moc"
