// Same in-process model as the original Creator regression. The only UI in
// this target is the shared source view and the only data store is MaiAgent.
#include "agent/AgentController.h"
#include "agent/DesktopCodexRuntime.h"
#include "agent/DesktopMaiAgentConversationSource.h"
#include "ui/ConversationSourceView.h"
#include "ui/ComposerTextEdit.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"
#include "MaiConversationSession.h"
#include "MaiMemoryStore.h"
#include "MaiSessionStore.h"
#include "fixtures/IntermediateProgress.h"
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

namespace {
QStringList content(ConversationSourceView& view) {
    QStringList result;
    for (auto* label : view.findChildren<MarkdownLabel*>("messageMarkdownView"))
        if (label->isVisibleTo(&view)) result.push_back(label->markdown());
    return result;
}
int toolRows(ConversationSourceView& view) {
    int count = 0;
    for (auto* widget : view.findChild<MarkdownView*>()->orderedWidgets())
        if (widget && widget->findChild<QPushButton*>("remoteAgentToolDisclosure")) ++count;
    return count;
}
// No model or live workspace. Every control comes from a real Core waiter.
class ApprovalProbe final : public MaiTool {
public:
    std::string name() const override { return "approval_probe"; }
    std::string description() const override { return "Controlled test decision."; }
    std::string parametersSchema() const override { return R"({"type":"object"})"; }
    bool requiresApproval(const std::string&) const override { return true; }
    MaiToolResult execute(const std::string&, const MaiToolContext&) override {
        invoked = true;
        return MaiToolResult::success("unexpected");
    }
    std::atomic<bool> invoked{false};
};
class ControlModel final : public MaiModelClient {
public:
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (step_ == 0 && sink.onToolCall)
            sink.onToolCall({"write", "approval_probe", "{}"});
        else if (step_ == 1 && sink.onToolCall)
            sink.onToolCall({"ask", "question", R"({"question":"Pick A or B","options":["A","B"]})"});
        else if (sink.onText)
            sink.onText("completed");
        ++step_;
        return {};
    }

private:
    int step_ = 0;
};
auto fixture(std::shared_ptr<IntermediateProgressState> state) {
    return std::make_unique<AgentController>(std::make_unique<IntermediateProgressModel>(), QString(),
                                             [state](MaiToolRegistry& tools) {
                                                 tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                                 tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                                             });
}
template <class T>
int countOf(const std::vector<MaiConversationEventBody>& items) {
    return int(
        std::count_if(items.begin(), items.end(), [](const auto& item) { return std::holds_alternative<T>(item); }));
}
}  // namespace

class MaiAgentConversationSourceTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
    }
    void oneCodexOccurrenceGivesIndependentViewAndSyncEvents() {
        const DesktopCodexFrame occurrence(QByteArray(
            R"({"thread_id":"local","sequence":4,"kind":"core_event","payload":{"msg":{"type":"item_completed","turn_id":"t","item":{"type":"AgentMessage","id":"one","content":[{"type":"Text","text":"step"}]}}}})"));
        const auto other = occurrence;
        QVERIFY(other.project({{"codex", "account", "elsewhere"}, 2}).empty());
        auto view = occurrence.project({{"codex", "account", "local"}, 7});
        QCOMPARE(view.size(), size_t(1));
        std::get<MaiConversationMessage>(view[0].body).parts[0].text = "local formatting";
        auto mirror = other.project({{"codex", "account", "local"}, 8});
        QCOMPARE(mirror.size(), size_t(1));
        QCOMPARE(mirror[0].scope.generation, std::uint64_t(8));
        QCOMPARE(mirror[0].sequence, view[0].sequence);
        QCOMPARE(std::get<MaiConversationMessage>(mirror[0].body).parts.at(0).text, std::string("step"));
    }

    void liveApprovalAndQuestionShareOneSource() {
        QTemporaryDir root;
        ApprovalProbe* probe = nullptr;
        AgentController controller(std::make_unique<ControlModel>(), QString(), [&](MaiToolRegistry& tools) {
            auto tool = std::make_unique<ApprovalProbe>();
            probe = tool.get();
            tools.add(std::move(tool));
        });
        QVERIFY(probe);
        const auto thread = controller.createSession(root.path());
        QVERIFY(!thread.isEmpty());
        std::vector<MaiConversationEventBody> events;
        DesktopMaiAgentConversationSource source(controller, "test", thread.toStdString());
        MaiConversationScope scope{{"maiagent", "test", thread.toStdString()}, 4};
        source.open(scope, [&](auto e) { events.push_back(std::move(e.body)); });
        auto cleanup = qScopeGuard([&] {
            if (controller.agent().isBusy(thread.toStdString())) controller.interrupt(thread);
        });
        QTRY_VERIFY(source.capabilities().send);
        source.dispatch({scope, "send", MaiConversationSend{"owned input", {}, {}}});
        QTRY_COMPARE(countOf<MaiConversationApproval>(events), 1);
        std::string permission;
        for (const auto& e : events)
            if (const auto* a = std::get_if<MaiConversationApproval>(&e)) permission = a->permissionId;
        source.dispatch({scope, "decision", MaiConversationPermissionDecision{permission, "deny"}});
        QTRY_COMPARE(countOf<MaiConversationApprovalRemoved>(events), 1);
        QTRY_COMPARE(countOf<MaiConversationQuestion>(events), 1);
        std::string question;
        for (const auto& e : events)
            if (const auto* q = std::get_if<MaiConversationQuestion>(&e)) question = q->questionId;
        // An answer and idle notification can cross on the GUI queue.
        // Both the controller and the source must retain the original turn.
        const auto turn = controller.agent().activeTurnId(thread.toStdString());
        QVERIFY(!turn.empty());
        QSignalSpy finished(&controller, &AgentController::turnFinished);
        source.dispatch({scope, "answer", MaiConversationQuestionAnswer{question, {{"A"}}}});
        QTRY_COMPARE(countOf<MaiConversationQuestionRemoved>(events), 1);
        QTRY_COMPARE(countOf<MaiConversationTurnOutcome>(events), 1);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(1).toString().toStdString(), turn);
        for (const auto& event : events)
            if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event))
                QCOMPARE(outcome->turnId, turn);
        QCOMPARE(countOf<MaiConversationFailure>(events), 0);
        QVERIFY(!probe->invoked);
    }

    void sharedViewFollowsCommittedPartsAndReopens() {
        QTemporaryDir directory;
        auto stages = std::make_shared<IntermediateProgressState>();
        auto controller = fixture(stages);
        auto stop = qScopeGuard([&] { stages->released = 2; });
        const auto first = controller->createSession(directory.path()).toStdString();
        const auto second = controller->createSession(directory.path()).toStdString();
        QVERIFY(!first.empty() && first != second);
        ConversationSourceView view;
        view.resize(940, 790);
        view.show();
        bindMaiAgentConversation(view, *controller, "test", first);
        auto* input = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
        auto* send = view.findChild<QPushButton*>("conversationSourceSend");
        QVERIFY(input && send);
        input->setPlainText("test steps");
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QTRY_COMPARE(stages->entered.load(), 1);
        QTRY_VERIFY(content(view).contains("Progress A: inspect local inputs."));
        QTRY_VERIFY(input->toPlainText().isEmpty());
        stages->released = 1;
        QTRY_COMPARE(stages->entered.load(), 2);
        QTRY_VERIFY(content(view).contains("Progress B: validate observed results."));
        QTRY_COMPARE(toolRows(view), 2);
        QCOMPARE(view.findChildren<QFrame*>("conversationToolRun").size(), 0);
        bindMaiAgentConversation(view, *controller, "test", second);
        stages->released = 2;
        QTRY_VERIFY(!controller->agent().isBusy(first));
        QVERIFY(!content(view).contains("Progress A: inspect local inputs."));
        bindMaiAgentConversation(view, *controller, "test", first);
        QTRY_VERIFY(content(view).contains("Final C: both local checks completed."));
        QTRY_COMPARE(toolRows(view), 2);
        QCOMPARE(view.findChildren<QFrame*>("conversationToolRun").size(), 0);
        QCOMPARE(content(view).count("Progress A: inspect local inputs."), 1);
        QCOMPARE(content(view).count("Progress B: validate observed results."), 1);
        if (const auto path = qEnvironmentVariable("MAICHAT_MAIAGENT_CAPTURE"); !path.isEmpty()) {
            QTest::qWait(180);
            QVERIFY(view.grab().save(path));
        }
    }

    void onlyConsecutiveToolsFoldInsideOneOwner() {
        auto state = std::make_shared<IntermediateProgressState>();
        state->released = 2;
        AgentController controller(std::make_unique<IntermediateProgressModel>(true), QString(),
                                   [state](MaiToolRegistry& tools) {
                                       tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                       tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                                   });
        QTemporaryDir directory;
        auto id = controller.createSession(directory.path());
        QVERIFY(controller.sendPrompt(id, "two tools in one message"));
        QTRY_VERIFY(!controller.agent().isBusy(id.toStdString()));
        ConversationSourceView view;
        view.show();
        bindMaiAgentConversation(view, controller, "owner", id.toStdString());
        QTRY_COMPARE(view.findChildren<QFrame*>("conversationToolRun").size(), 1);
        QTRY_VERIFY(content(view).contains("Final C: both local checks completed."));
    }
    void sourcePagesLargeToolInputAtUtf8Boundaries() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        auto store = makeMaiMemoryStore();
        MaiSession session;
        session.id = "owned";
        session.directory = directory.path().toStdString();
        store->putSession(session);
        MaiMessage message;
        message.id = message.turnId = "turn";
        message.role = MaiRole::Assistant;
        MaiToolPart tool;
        tool.tool = "exec_command";
        tool.callId = "call";
        tool.state = MaiToolState::Completed;
        tool.input = std::string(4095, 'x') + "中" + std::string(200, 'y');
        message.parts.push_back({"part", tool, 1});
        store->putMessage(session.id, message);
        AgentController controller(AgentController::ModelConfig{}, QString(), std::move(store), {});
        std::vector<MaiConversationToolPage> pages;
        DesktopMaiAgentConversationSource source(controller, "test", session.id);
        MaiConversationScope scope{{"maiagent", "test", session.id}, 1};
        source.open(scope, [&](auto event) {
            if (auto* page = std::get_if<MaiConversationToolPage>(&event.body)) pages.push_back(*page);
        });
        QTRY_VERIFY(source.capabilities().toolDetails);
        MaiConversationToolRead read;
        read.messageId = read.turnId = message.id;
        read.partId = "part";
        read.field = MaiConversationToolField::Input;
        source.dispatch({scope, "first", read});
        QTRY_COMPARE(pages.size(), size_t(1));
        QCOMPARE(pages.front().text.size(), size_t(4095));
        QVERIFY(pages.front().hasMore && !pages.front().nextCursor.empty());
        read.cursor = pages.front().nextCursor;
        source.dispatch({scope, "next", read});
        QTRY_COMPARE(pages.size(), size_t(2));
        QCOMPARE(pages[0].revision, pages[1].revision);
        QCOMPARE(pages[0].text + pages[1].text, tool.input);
        QVERIFY(!pages[1].hasMore && pages[1].nextCursor.empty());
    }

    void bothSubscribersUseOriginalIdsAndSingleInvocation() {
        QTemporaryDir directory;
        auto stages = std::make_shared<IntermediateProgressState>();
        auto controller = fixture(stages);
        auto stop = qScopeGuard([&] { stages->released = 2; });
        const auto id = controller->createSession(directory.path()).toStdString();
        auto source = std::make_shared<DesktopMaiAgentConversationSource>(*controller, "test", id);
        std::vector<MaiConversationEventBody> local, remote;
        MaiConversationSession session({"maiagent", "test", id}, source);
        auto ui = session.port(MaiConversationSession::Access::Local);
        auto sync = session.port(MaiConversationSession::Access::SameAccount);
        MaiConversationScope ls{session.identity(), 41}, rs{session.identity(), 42};
        ui->open(ls, [&](auto e) { local.push_back(std::move(e.body)); });
        sync->open(rs, [&](auto e) { remote.push_back(std::move(e.body)); });
        QTRY_VERIFY(ui->capabilities().send);
        const MaiConversationSend body{"check id", {}, {}};
        ui->dispatch({ls, "owned", body});
        QTRY_COMPARE(stages->entered.load(), 1);
        QTRY_COMPARE(countOf<MaiConversationInputReceipt>(local), 1);
        const auto turn = controller->agent().activeTurnId(id);
        QVERIFY(!turn.empty());
        for (const auto& event : local)
            if (auto receipt = std::get_if<MaiConversationInputReceipt>(&event)) {
                MaiMessage stored;
                QVERIFY(controller->agent().getMessage(id, receipt->messageId, stored));
                QCOMPARE(stored.role, MaiRole::User);
                QCOMPARE(stored.text(), body.text);
                QVERIFY(stored.id != turn);
                QCOMPARE(stored.turnId, turn);
            }
        sync->dispatch({rs, "owned", body});
        QTRY_COMPARE(countOf<MaiConversationInputReceipt>(remote), 1);
        stages->released = 2;
        QTRY_COMPARE(countOf<MaiConversationTurnOutcome>(local), 1);
        QTRY_COMPARE(countOf<MaiConversationTurnOutcome>(remote), 1);
        QCOMPARE(controller->agent().listMessages(id).size(), size_t(2));
        for (auto* events : {&local, &remote}) {
            std::vector<std::string> order;
            for (const auto& e : *events)
                if (auto m = std::get_if<MaiConversationMessage>(&e); m && m->turnId == turn) {
                    order.clear();
                    for (const auto& p : m->parts)
                        order.push_back(p.kind == MaiConversationPartKind::Tool ? p.toolName : p.text);
                }
            QCOMPARE(order, (std::vector<std::string>{"Progress A: inspect local inputs.", "progress_probe_x",
                                                      "Progress B: validate observed results.", "progress_probe_y",
                                                      "Final C: both local checks completed."}));
        }
        ui->dispatch({ls, "history", MaiConversationHistoryRead{{}, 1}});
        QTRY_COMPARE(countOf<MaiConversationHistoryResult>(local), 1);
        QCOMPARE(countOf<MaiConversationHistoryResult>(remote), 0);
        for (const auto& e : local)
            if (auto page = std::get_if<MaiConversationHistoryResult>(&e)) {
                QVERIFY(page->hasMore);
                QCOMPARE(page->nextCursor, turn);
            }
    }
};

QTEST_MAIN(MaiAgentConversationSourceTest)
#include "MaiAgentConversationSourceTest.moc"
