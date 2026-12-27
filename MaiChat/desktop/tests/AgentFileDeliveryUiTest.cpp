// Exercise real file receipts in the common transcript and thumbnail decoding
// separately. Opening the session again must never execute delivery twice.
#include <QFile>
#include <QLabel>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include "agent/AgentController.h"
#include "agent/AgentDocumentThumbnailView.h"
#include "agent/DesktopMaiAgentConversationSource.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"
#include "ui/ConversationSourceView.h"

namespace {
class FileDeliveringModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0 && sink.onToolCall) {
            sink.onToolCall({"owned-pdf", "agent_send_file", R"({"file_path":"report.pdf","caption":"本轮报告"})"});
            sink.onToolCall(
                {"owned-archive", "agent_send_file", R"({"file_path":"archive.zip","caption":"本轮附件"})"});
        } else if (sink.onText) {
            sink.onText("Owned files delivered");
        }
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::atomic<int> calls_{0};
};

QStringList renderedToolParts(ConversationSourceView& view) {
    QStringList result;
    for (auto* widget : view.findChild<MarkdownView*>()->orderedWidgets())
        if (auto* row = dynamic_cast<ConversationMessageView*>(widget)) result += row->toolPartIds();
    return result;
}

bool delivered(ConversationSourceView& view) {
    for (auto* body : view.findChildren<MarkdownLabel*>("messageMarkdownView"))
        if (body->isVisibleTo(&view) && body->markdown() == "Owned files delivered") return true;
    return false;
}
}  // namespace

class AgentFileDeliveryUiTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void thumbnailRecoversAfterFailedDecode() {
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        QFile markdown(workspace.filePath(QStringLiteral("report.md")));
        QVERIFY(markdown.open(QIODevice::WriteOnly));
        QVERIFY(markdown.write("# Owned loading document\n\nFirst screen remains readable.\n") > 0);
        markdown.close();
        QFile corrupt(workspace.filePath(QStringLiteral("corrupt.md")));
        QVERIFY(corrupt.open(QIODevice::WriteOnly));
        QCOMPARE(corrupt.write(QByteArray::fromHex("c080eda080")), qint64(5));
        corrupt.close();
        QWidget host;
        AgentDocumentThumbnailView view(&host, {});
        view.resize(312, 192);
        host.show();
        AgentDocumentThumbnailRequest request;
        request.allowedRoot = workspace.path();
        request.mimeType = "text/markdown";
        for (const auto& file : {markdown.fileName(), corrupt.fileName(), markdown.fileName()}) {
            request.path = file;
            view.setDocument(request);
            QCOMPARE(view.property("agentThumbnailState").toString(), "loading");
            const bool valid = file == markdown.fileName();
            QTRY_COMPARE(view.property("agentThumbnailState").toString(), valid ? "ready" : "unavailable");
            QCOMPARE(view.thumbnail().isNull(), !valid);
            QCOMPARE(view.isVisible(), valid);
            if (valid) QCOMPARE(view.sourcePath(), file);
        }
    }

    void currentReplyAndRestoredHistoryShareFileReceipts() {
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        {
            QPdfWriter pdf(workspace.filePath(QStringLiteral("report.pdf")));
            QPainter painter(&pdf);
            painter.drawText(100, 100, QStringLiteral("Owned current-reply file preview"));
        }
        QFile archive(workspace.filePath(QStringLiteral("archive.zip")));
        QVERIFY(archive.open(QIODevice::WriteOnly));
        QCOMPARE(archive.write("PK-owned-fixture"), qint64(16));
        archive.close();

        AgentController controller(std::make_unique<FileDeliveringModel>(), QString());
        const auto session = controller.createSession(workspace.path());
        QStringList ids;
        for (bool replay : {false, true}) {
            ConversationSourceView view;
            view.resize(900, 720);
            view.show();
            bindMaiAgentConversation(view, controller, "fixture", session.toStdString());
            if (!replay) QVERIFY(controller.sendPrompt(session, QStringLiteral("交付本轮已有文件")));
            QTRY_VERIFY(delivered(view));
            QTRY_VERIFY(!controller.agent().isBusy(session.toStdString()));
            QVERIFY(controller.agent().listPendingPermissions().empty());
            QStringList current;
            for (const auto& message : controller.agent().listMessages(session.toStdString())) {
                for (const auto& part : message.parts) {
                    if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                        QCOMPARE(tool->tool, std::string("agent_send_file"));
                        QCOMPARE(tool->state, MaiToolState::Completed);
                        current << QString::fromStdString(part.id);
                    }
                }
            }
            QCOMPARE(current.size(), 2);
            if (!replay) ids = current;
            QCOMPARE(current, ids);
            QTRY_VERIFY(view.findChild<QFrame*>("conversationToolRun"));
            auto* run = view.findChild<QFrame*>("conversationToolRun")->findChild<QPushButton*>("agentToolGroupDisclosure");
            QVERIFY(run);
            QCOMPARE(run->property("toolGroupCount").toInt(), 2);
            run->click();
            QTRY_COMPARE(renderedToolParts(view), ids);
            const auto other = controller.createSession(workspace.path());
            bindMaiAgentConversation(view, controller, "fixture", other.toStdString());
            QTRY_VERIFY(!delivered(view) && renderedToolParts(view).isEmpty());
        }
    }
};

QTEST_MAIN(AgentFileDeliveryUiTest)
#include "AgentFileDeliveryUiTest.moc"
