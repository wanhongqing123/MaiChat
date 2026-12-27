#include "agent/DesktopConversationToolState.h"
#include "ui/ConversationProtocolPresentation.h"
#include "MaiAgentConversationProjection.h"
#include "MaiCodexConversationProjection.h"
#include "MaiMessage.h"
#include "MaiConversationWire.h"
#include "markdown/MarkdownLabel.h"
#include "ui/ConversationSourceView.h"
#include "ui/ComposerTextEdit.h"
#include <QPushButton>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTest>

class ConversationProtocolIntegrationTest final : public QObject {
    Q_OBJECT
private slots:
    void toolStatesSurviveRemoteProjection();
    void imCaptionAndMachineCardUsePublicParts();
    void failureWithoutUserItemReleasesOnlyBoundInput();
    void usageAndFailureMetadataBelongToTheOriginalThread();
    void allThreeSourcesUseOneProtocolAndOneConcreteRow();
    void localPictureReplayUsesTypedKeysOnly();
};
void ConversationProtocolIntegrationTest::imCaptionAndMachineCardUsePublicParts() {
    RemoteIMMessage im;
    im.id = "photo";
    im.text = "caption";
    im.hasImage = true;
    im.image.localPath = "/private/image";
    for (bool above : {true,false}) {
        im.captionAbove = above;
        const auto message = projectImConversationMessage(im);
        const auto bytes = MaiConversation::EncodeConversation("room", {message});
        QVERIFY(bytes.find("/private") == std::string::npos);
        auto replay = MaiConversation::DecodeConversation("room", bytes);
        QVERIFY(replay && replay->message.parts.size()==2);
        QCOMPARE(replay->message.parts[above?0:1].text,std::string("caption"));
        QCOMPARE(replay->message.parts[above?1:0].kind,MaiConversationPartKind::Image);
    }
    im.hasImage = false;
    im.hasToolCard = true;
    im.toolCardPresentation = prepareRemoteIMToolCardPresentation(
        R"({"turnId":"t","toolType":"commandExecution","phase":"failed","item":{"command":"private","exitCode":1}})");
    const auto message = projectImConversationMessage(im);
    QCOMPARE(message.role,MaiConversationRole::Assistant);
    QCOMPARE(message.parts.front().toolState,MaiConversationToolState::Failed);
    const auto wire = MaiConversation::EncodeConversation("room",{message});
    QVERIFY(!wire.empty() && wire.find("private")==std::string::npos);
}

void ConversationProtocolIntegrationTest::toolStatesSurviveRemoteProjection() {
    using State = MaiConversationToolState;
    QCOMPARE(desktopConversationToolState(State::Pending), QString("pending"));
    QCOMPARE(desktopConversationToolState(State::Running), QString("running"));
    QCOMPARE(desktopConversationToolState(State::Completed), QString("completed"));
    QCOMPARE(desktopConversationToolState(State::Failed), QString("error"));
    QCOMPARE(desktopConversationToolState(State::Canceled), QString("canceled"));
    QCOMPARE(desktopConversationToolState(State::Unknown), QString("unknown"));
}

void ConversationProtocolIntegrationTest::localPictureReplayUsesTypedKeysOnly() {
    const MaiConversationScope scope{{"codex", "owned", "thread"}, 1};
    const auto project = [&](QString key, const QString& marker) {
        const QJsonArray content{QJsonObject{{"type", "text"}, {"text", marker}},
                                 QJsonObject{{"type", "desktop_image"}, {"key", key}}};
        const QJsonObject item{{"id", "message"}, {"type", "UserMessage"}, {"content", content}};
        const QJsonObject page{{"items", QJsonArray{QJsonObject{{"item", item}}}}};
        const QJsonObject packet{{"kind", "history_page"}, {"sequence", 1}, {"thread_id", "thread"},
                                 {"request_id", "history"}, {"payload", page}};
        return maiProjectCodexConversationEvent(scope, QJsonDocument(packet).toJson().toStdString());
    };
    const auto original = QStringLiteral("[图片 × 1]\nCaption");
    const auto events = project("AbCd01234567", original);
    QCOMPARE(events.size(), size_t(1));
    const auto& parts = std::get<MaiConversationHistoryResult>(events.front().body).messages.at(0).parts;
    QCOMPARE(parts.size(), size_t(2));
    QCOMPARE(parts[0].text, std::string("Caption"));
    QCOMPARE(parts[1].kind, MaiConversationPartKind::Image);
    QCOMPARE(parts[1].attachmentId, std::string("local-image-AbCd01234567"));
    const auto forged = project("../bad-path!", original);
    const auto& rejected = std::get<MaiConversationHistoryResult>(forged.at(0).body).messages.at(0).parts;
    QCOMPARE(rejected.size(), size_t(1));
    QCOMPARE(rejected[0].text, original.toStdString());
}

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
// Native submission may start a turn which fails before a user message is recorded.
// Its original request ID binds that turn; it is not a message receipt.
void ConversationProtocolIntegrationTest::failureWithoutUserItemReleasesOnlyBoundInput() {
    struct Source final : MaiConversationSource {
        MaiConversationScope scope;
        EventHandler receive;
        std::string request;
        int sequence = 0;
        MaiConversationCapabilities capabilities() const override {
            MaiConversationCapabilities result;
            result.send = result.interrupt = true;
            return result;
        }
        void open(const MaiConversationScope& value, EventHandler handler) override {
            scope = value;
            receive = std::move(handler);
            receive({scope, 1, capabilities()});
        }
        void close() override { receive = {}; }
        void dispatch(MaiConversationCommand command) override { request = command.requestId; }
        void packet(QString kind, QJsonValue payload, QString id = {}) {
            const auto bytes = QJsonDocument(QJsonObject{{"kind", kind}, {"thread_id", "thread"},
                {"sequence", ++sequence}, {"request_id", id}, {"payload", payload}}).toJson();
            for (const auto& event : maiProjectCodexConversationEvent(scope, bytes.toStdString())) receive(event);
        }
    };
    for (const bool late : {false, true}) {
        auto source = std::make_shared<Source>();
        ConversationSourceView view;
        view.setSource(source, {"codex", "owned", "thread"});
        auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
        auto* send = view.findChild<QPushButton*>("conversationSourceSend");
        QPushButton* stop = nullptr;
        for (auto* button : view.findChildren<QPushButton*>())
            if (button->accessibleName() == QStringLiteral("停止当前任务")) stop = button;
        QVERIFY(editor && send && stop);
        editor->setPlainText("owned draft");
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QVERIFY(!source->request.empty());
        const auto bind = [&] {
            source->packet("input_started", QJsonArray{"a", "a"}, QString::fromStdString(source->request));
        };
        if (!late) bind();
        source->packet("core_event", QJsonObject{{"msg", QJsonObject{{"type","turn_started"},{"turn_id","a"}}}});
        source->packet("core_event", QJsonObject{{"msg", QJsonObject{{"type","error"},{"message","overload"}}}});
        QCoreApplication::processEvents();
        QVERIFY(stop->isEnabled() && !send->isEnabled());
        source->packet("core_event", QJsonObject{{"msg", QJsonObject{{"type","turn_complete"},
            {"turn_id","a"},{"error",QJsonObject{{"code","server_is_overloaded"}}}}}});
        if (late) {
            source->packet("input_started", QJsonArray{"a", "a"}, "unrelated");
            QCoreApplication::processEvents();
            QVERIFY(!send->isEnabled());
            bind();
        }
        QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && stop->isHidden(), 1500);
        QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft"));
    }
}
void ConversationProtocolIntegrationTest::usageAndFailureMetadataBelongToTheOriginalThread() {
    const MaiConversationScope scope{{"codex", "owned-account", "active"}, 1};
    const auto project = [&](QJsonObject msg, QString thread) {
        const auto bytes = QJsonDocument(QJsonObject{{"kind", "core_event"}, {"sequence", 1},
            {"thread_id", thread}, {"payload", QJsonObject{{"msg", msg}}}}).toJson();
        return maiProjectCodexConversationEvent(scope, bytes.toStdString());
    };
    QJsonObject info{{"model_context_window", 100000},
                     {"last_token_usage", QJsonObject{{"total_tokens", 39600}}},
                     {"total_token_usage", QJsonObject{{"total_tokens", 300000}}}};
    const auto started = project({{"type", "turn_started"}, {"turn_id", "owned"},
                                  {"started_at", 1796968068}}, "active");
    QCOMPARE(started.size(), std::size_t(1));
    QCOMPARE(std::get<MaiConversationActivity>(started.front().body).startedMillis, 1796968068000LL);
    QJsonObject usage{{"type", "token_count"}, {"info", info}};
    QVERIFY(project(usage, "wrong-owner").empty());
    auto events = project(usage, "active");
    QCOMPARE(events.size(), std::size_t(1));
    QCOMPARE(std::get<MaiConversationUsage>(events.front().body).total, 39600);
    info.remove("last_token_usage");
    usage.insert("info", info);
    QVERIFY(project(usage, "active").empty());
    for (const auto& pair : QList<QPair<QString, QString>>{{"unauthorized","unauthorized"},
         {"model_not_found","model_unavailable"}, {"usage_limit_exceeded","quota"},
         {"bad_request","bad_request"}, {"unknown","model_request_failed"}}) {
        const QJsonObject error{{"message", "owned sensitive text"}, {"codex_error_info", pair.first}};
        events = project({{"type", "task_complete"}, {"turn_id", "turn"}, {"error", error}}, "active");
        QCOMPARE(events.size(), std::size_t(2));
        QCOMPARE(std::get<MaiConversationTurnOutcome>(events.back().body).failureCode, pair.second.toStdString());
    }
}

QTEST_MAIN(ConversationProtocolIntegrationTest)
#include "ConversationProtocolIntegrationTest.moc"
