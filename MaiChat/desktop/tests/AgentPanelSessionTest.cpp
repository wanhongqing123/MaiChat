#include <QContextMenuEvent>
#include <QToolButton>
// 文件作用：验证桌面端创作中心会话切换、工作区选择及跨会话状态隔离。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <QApplication>
#include <QChildEvent>
#include <QClipboard>
#include <QDir>
#include <QDataStream>
#include <QDebug>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QLineEdit>
#include <QElapsedTimer>
#include "../../../MaiAgent/third_party/sqlite/sqlite3.h"
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QFutureWatcher>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QStyleOptionButton>
#include <QFontDatabase>
#include "support/BundledUiFonts.h"
#include <QPointer>
#include <QRegularExpression>
#include <QSemaphore>
#include <QScrollBar>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSet>
#include <QSignalSpy>
#include <QSplitter>
#include <QSplitterHandle>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTextBlock>
#include <QTextCursor>
#include <QThreadPool>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <QUrl>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <stdexcept>
#include <thread>
#include <variant>

#if defined(Q_OS_WIN)
#include <qt_windows.h>
#include <psapi.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

#include "MaiSqliteStore.h"
#include "MaiAppendFile.h"
#include "MaiFileSystem.h"
#include "MaiIMHistoryFormat.h"
#include "MaiCloudDriveTools.h"
#include "MaiSessionTitler.h"
#include "MaiMemoryStore.h"
#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "ui/MainWindow.h"
#include "ui/MaiFfplayVideoDialog.h"
#include "agent/AgentChatPanel.h"
#include "CreatorMessageRowTestHelpers.h"
#include "agent/AgentController.h"
#include "agent/AgentSessionList.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/DesktopSessionSyncHost.h"
#include "MaiChatTools/DesktopMediaTools.h"
#include "markdown/MarkdownView.h"
#include "ui/ComposerTextEdit.h"
#include "ui/DesktopRasterImage.h"
#include "ui/DesktopAudioPlayback.h"
#include "ui/ImagePreviewDialog.h"
#include "ui/MessageImageLoader.h"
#include "ui/UiZoom.h"

// AI 面板：**别的会话说的话不能灌进这个会话的界面**。
//
// 子 Agent 是并发跑在另一个会话里的。面板以前每个事件处理都忽略 sessionId——
// 那时候只有一个会话在跑，无害；子 Agent 一来就不是了：
//
//   正文   子的回答会接进父的答案里，用户看到「AI 说了些我没问的话」
//   状态   子跑完会把发送按钮从「停止」翻回「发送」，而父还在跑
//   标题   子的任务名会顶掉头部那一行
//
// 授权和提问是**例外**，那两样刻意不过滤：子 Agent 没有自己的界面，
// 滤掉的话它会永远挂在闸门上等一个不会来的点头。

namespace {
qint64 fixturePrivateBytes() {
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                               sizeof(counters))) return static_cast<qint64>(counters.PrivateUsage);
#endif
    return -1;
}

// 走普通 MIME 插入入口，不读取或覆盖操作系统剪贴板。
class MimeComposer final : public ComposerTextEdit {
public:
    using ComposerTextEdit::canInsertFromMimeData;
    using ComposerTextEdit::insertFromMimeData;
};

QString ownedComposerText() {
    return QString::fromUtf8("OWNED: https://example.invalid/issue/42\nChange-Id: I0123456789 中文 🙂 **literal**");
}

QString ownedComposerHtml() {
    return QStringLiteral("<p style=\"background-color:#111111\"><span style=\"color:#c5c5c5;"
                          "background-color:#111111;font-family:'Courier New';font-size:28px;font-weight:700\">"
                          "OWNED: <a href=\"https://example.invalid/issue/42\">https://example.invalid/issue/42</a>"
                          "<br>Change-Id: I0123456789 中文 🙂 **literal**</span></p>");
}

void dropOwnedComposerMime(QTextEdit& editor, const QMimeData& mime) {
    auto* target = editor.viewport();
    const QPointF position(target->width() / 2.0, target->height() / 2.0);
    QDragEnterEvent enter(position.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &enter);
    QDragMoveEvent move(position.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &move);
    QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &drop);
}

// 有声播放控件的回归只用本次临时目录中的静音文件，不打开用户媒体或发起模型网络请求。
bool writeInlineAudioFixture(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    constexpr quint32 sampleRate = 8000;
    constexpr quint32 bytes = sampleRate * 5 * 2;
    stream.writeRawData("RIFF", 4);
    stream << quint32(36 + bytes);
    stream.writeRawData("WAVEfmt ", 8);
    stream << quint32(16) << quint16(1) << quint16(1) << sampleRate << sampleRate * 2 << quint16(2) << quint16(16);
    stream.writeRawData("data", 4);
    stream << bytes;
    return stream.status() == QDataStream::Ok && file.write(QByteArray(bytes, '\0')) == bytes;
}

// Capture only isolated local fixtures; no user history or model request is involved.
bool captureAgentFixture(QWidget& panel, const QString& name) {
    const QString output = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (output.isEmpty()) return true;
    if (!QDir().mkpath(output)) return false;
    QTest::qWait(80);
    return panel.grab().save(QDir(output).filePath(name + QStringLiteral(".png")));
}

// Await only the worker's first projection opportunity. A coarse 50ms poll can
// miss the bounded first-owner frame and observe later queued batches instead.
bool waitForCreatorItem(MarkdownView& view, const QString& id) {
    QElapsedTimer deadline;
    deadline.start();
    while (!view.contains(id) && deadline.elapsed() < 5000) QTest::qWait(1);
    return view.contains(id);
}

void requestEarlierCreatorHistory(MarkdownView& view) {
    view.verticalScrollBar()->setValue(0);
    const QPointF point(view.viewport()->rect().center());
    QWheelEvent wheel(point, view.viewport()->mapToGlobal(point.toPoint()), {}, QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view.viewport(), &wheel);
}

// 一个什么都不说的模型。这份用例不需要真跑起来的回答——
// 事件是直接往总线上发的，那才是要测的路径。
class SilentModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        (void)request;
        (void)sink;
        (void)cancel;
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
};

class CapturingModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        (void)cancel;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            request_ = request;
        }
        if (sink.onText) sink.onText("done");
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
    MaiModelRequest request() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return request_;
    }

private:
    mutable std::mutex mutex_;
    MaiModelRequest request_;
};

class PdfGeneratingModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0) {
            if (sink.onToolCall)
                sink.onToolCall(MaiToolInvocation{"pdf-call", "generate_pdf",
                                                  R"({"content":"# Preview test","output_path":"preview.pdf"})"});
        } else if (sink.onText) {
            sink.onText("PDF created");
        }
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::atomic<int> calls_{0};
};

class MediaDeliveringModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0) {
            if (sink.onToolCall) {
                sink.onToolCall(MaiToolInvocation{"media-call-1", "agent_send_media",
                                                  R"({"file_path":"sample.mp4","type":"video"})"});
                sink.onToolCall(MaiToolInvocation{"media-call-2", "agent_send_media",
                                                  R"({"file_path":"second.mp4","type":"video"})"});
            }
        } else if (sink.onText) {
            sink.onText("Video delivered");
        }
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::atomic<int> calls_{0};
};

class AudioDeliveringModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0) {
            if (sink.onToolCall)
                sink.onToolCall(MaiToolInvocation{"audio-call", "agent_send_media",
                                                  R"({"file_path":"sample.wav","type":"audio"})"});
        } else if (sink.onText) {
            sink.onText("Audio delivered");
        }
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::atomic<int> calls_{0};
};

class DelayedFirstChunkModel final : public MaiModelClient {
public:
    explicit DelayedFirstChunkModel(bool reasoning, int warmupCalls = 0)
        : reasoning_(reasoning), warmupCalls_(warmupCalls) {}

    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>& cancel) override {
        if (calls_.fetch_add(1) < warmupCalls_) {
            std::string answer;
            for (int i = 0; i < 500; ++i) answer += "previous answer ";
            if (sink.onText) sink.onText(answer);
            return {};
        }
        entered_.store(true);
        gate_.tryAcquire(1, 3000);
        if (cancel.load()) return {};
        if (reasoning_ && sink.onReasoning) sink.onReasoning("Thinking");
        if (sink.onText) sink.onText("Answer");
        return {};
    }

    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
    void release() {
        gate_.release();
    }
    bool entered() const {
        return entered_.load();
    }

private:
    QSemaphore gate_;
    std::atomic<bool> entered_{false};
    std::atomic<int> calls_{0};
    bool reasoning_ = false;
    int warmupCalls_ = 0;
};

class ApprovalModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0) {
            if (sink.onToolCall)
                sink.onToolCall(MaiToolInvocation{"call-send", "maichat_send_text",
                                                  R"({"peer_id":"house-multi-ai-code","text":"hello"})"});
        } else if (sink.onText) {
            sink.onText("done");
        }
        return {};
    }

    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::atomic<int> calls_{0};
};

class ApprovalTool final : public MaiTool {
public:
    explicit ApprovalTool(std::atomic<int>& executed) : executed_(executed) {}
    std::string name() const override {
        return "maichat_send_text";
    }
    std::string description() const override {
        return "Send a test message.";
    }
    std::string parametersSchema() const override {
        return R"({"type":"object"})";
    }
    bool requiresApproval(const std::string&) const override {
        return true;
    }
    bool requiresPerCallApproval(const std::string&) const override {
        return true;
    }
    MaiToolResult execute(const std::string&, const MaiToolContext&) override {
        ++executed_;
        return MaiToolResult::success("queued");
    }

private:
    std::atomic<int>& executed_;
};

class QuestionModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0) {
            if (sink.onToolCall)
                sink.onToolCall(MaiToolInvocation{"call-question", "question", R"({"question":"Choose A or B"})"});
        } else if (sink.onText) {
            sink.onText("answered");
        }
        return {};
    }

    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::atomic<int> calls_{0};
};

class PartialReasoningModel final : public MaiModelClient {
public:
    std::atomic<bool> release{false};

    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>& cancel) override {
        if (sink.onReasoning) sink.onReasoning("partial reasoning");
        while (!release.load() && !cancel.load()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (sink.onReasoning && !cancel.load()) sink.onReasoning(" completed");
        return {};
    }

    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
};

// 只生成固定的可见发言；门控工具阻塞期间，Qt 事件循环继续渲染真实面板。
// 不经过任何供应商、用户账号或付费任务。
struct IntermediateProgressState {
    std::atomic<int> entered{0};
    std::atomic<int> released{0};
};

class IntermediateProgressModel final : public MaiModelClient {
public:
    explicit IntermediateProgressModel(bool consecutiveTools = false) : consecutiveTools_(consecutiveTools) {}
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        const int step = calls_++;
        const bool finished = step >= (consecutiveTools_ ? 1 : 2);
        const std::string text = step == 0   ? "Progress A: inspect local inputs."
                                 : !finished ? "Progress B: validate observed results."
                                             : "Final C: both local checks completed.";
        MaiModelTextItem item;
        item.id = "fixture-message-" + std::to_string(step);
        item.index = 0;
        item.phase = finished ? MaiModelTextPhase::FinalAnswer : MaiModelTextPhase::Commentary;
        if (sink.onTextItemStarted) sink.onTextItemStarted(item);
        if (sink.onTextItemDelta)
            sink.onTextItemDelta(item, text);
        else if (sink.onText)
            sink.onText(text);
        if (sink.onTextItemCompleted) sink.onTextItemCompleted(item);
        if (!finished && sink.onToolCall) {
            sink.onToolCall(
                MaiToolInvocation{step == 0 ? "X" : "Y", step == 0 ? "progress_probe_x" : "progress_probe_y", "{}"});
            if (consecutiveTools_) sink.onToolCall(MaiToolInvocation{"Y", "progress_probe_y", "{}"});
        }
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    int calls_ = 0;
    bool consecutiveTools_ = false;
};

class IntermediateProgressTool final : public MaiTool {
public:
    IntermediateProgressTool(std::shared_ptr<IntermediateProgressState> state, int stage)
        : state_(std::move(state)), stage_(stage) {}
    std::string name() const override {
        return stage_ == 1 ? "progress_probe_x" : "progress_probe_y";
    }
    std::string description() const override {
        return "Read-only deterministic UI check.";
    }
    std::string parametersSchema() const override {
        return R"({"type":"object"})";
    }
    MaiToolResult execute(const std::string&, const MaiToolContext& context) override {
        state_->entered.store(stage_);
        while (state_->released.load() < stage_ && !context.cancel->load())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return MaiToolResult::success("Observed local fixture stage " + std::to_string(stage_));
    }

private:
    std::shared_ptr<IntermediateProgressState> state_;
    int stage_;
};

struct StoppingComposerState {
    std::atomic<bool> entered{false};
    std::atomic<bool> canceled{false};
    std::atomic<bool> release{false};
};

class StoppingComposerModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0 && sink.onToolCall)
            sink.onToolCall(MaiToolInvocation{"composer-hold", "composer_hold", "{}"});
        else if (sink.onText)
            sink.onText("Completed fixture work.");
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    int calls_ = 0;
};

class StoppingComposerTool final : public MaiTool {
public:
    explicit StoppingComposerTool(std::shared_ptr<StoppingComposerState> state) : state_(std::move(state)) {}
    std::string name() const override {
        return "composer_hold";
    }
    std::string description() const override {
        return "Hold a local composer fixture.";
    }
    std::string parametersSchema() const override {
        return R"({"type":"object"})";
    }
    MaiToolResult execute(const std::string&, const MaiToolContext& context) override {
        state_->entered = true;
        while (!state_->release.load()) {
            if (context.cancel->load()) state_->canceled = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return MaiToolResult::success("Fixture released.");
    }

private:
    std::shared_ptr<StoppingComposerState> state_;
};

QString selectedDocumentText(MarkdownView& view) {
    return CreatorMessageRowTestHelpers::documentText(view);
}

QList<ConversationMessageView*> actualMediaRows(const AgentChatPanel& panel,
                                                const QString& control) {
    QList<ConversationMessageView*> result;
    const auto* view = panel.findChild<MarkdownView*>();
    if (!view) return result;
    for (auto* row : CreatorMessageRowTestHelpers::rows(*view))
        if (row->findChild<QWidget*>(control)) result.append(row);
    return result;
}

// An ordinary owned embedding supplies preview only, using the same loader and
// ImagePreviewDialog as the real host. It never supplies a message/widget factory.
void bindOwnedImagePreviewHost(AgentChatPanel& panel) {
    const QPointer<AgentChatPanel> owner(&panel);
    panel.setConversationHostBinder([owner](ConversationMessageView* row,
                                            ConversationMessageView::Actions source,
                                            ConversationMessageView::ForwardPreparer) {
        const QPointer<ConversationMessageView> entity(row);
        source.previewImage = [owner, entity](const QString& path, QWidget*) {
            if (!owner || !entity) return;
            const auto lease = entity->actionLease();
            if (!lease()) return;
            MessageImageLoader::instance().load(
                path, QSize(1200, 900), entity, [owner, lease](const QPixmap& pixels) {
                    if (!owner || !lease()) return;
                    auto* dialog = new ImagePreviewDialog(pixels, owner);
                    dialog->setAttribute(Qt::WA_DeleteOnClose);
                    dialog->show();
                });
        };
        row->updateActions(std::move(source));
    });
}

QWidget* progressToolGroup(AgentChatPanel& panel, const QString& tool) {
    const auto* view = panel.findChild<MarkdownView*>();
    if (!view) return nullptr;
    for (auto* row : CreatorMessageRowTestHelpers::rows(*view))
        if (auto* card = row->findChild<RemoteIMToolCardWidget*>();
            card && card->containsTool(tool))
            return row;
    return nullptr;
}

// QWidget::grab 只渲染本测试创建的 Qt 子树，不裁剪桌面，因此不会带入被覆盖的用户窗口。
bool captureProgressFixture(AgentChatPanel& panel, const QString& name) {
    const QString directory = qEnvironmentVariable("MAICHAT_AGENT_PROGRESS_EVIDENCE_DIR");
    if (directory.isEmpty()) return true;
    if (!QDir().mkpath(directory)) return false;
    return panel.grab().save(QDir(directory).filePath(name + QStringLiteral(".png")));
}

QString mediaImportPendingText(const AgentChatPanel& panel) {
    QStringList pending;
    const auto* tray = panel.findChild<QScrollArea*>(QStringLiteral("agentMediaDraftTray"));
    if (!tray) return {};
    for (const auto* label : tray->findChildren<QLabel*>())
        if (label->text().startsWith(QStringLiteral("正在导入媒体"))) pending.push_back(label->text());
    return pending.join(QStringLiteral(" | "));
}

// Block only this test's media worker and retain its state until the worker exits.
// Every assertion-return path releases it and restores the original capacity;
// never use waitForDone(), which could wait for unrelated work in the same pool.
class ScopedComposerImportBlocker {
public:
    explicit ScopedComposerImportBlocker(QThreadPool* pool)
        : pool_(pool), previousMax_(pool->maxThreadCount()), gate_(std::make_shared<Gate>()) {
        pool_->setMaxThreadCount(1);
        blocker_ = QtConcurrent::run(pool_, [gate = gate_] {
            gate->entered.release();
            gate->release.acquire();
        });
    }
    ~ScopedComposerImportBlocker() {
        release();
    }
    bool waitUntilEntered() {
        return gate_->entered.tryAcquire(1, 1000);
    }
    bool isBlocked() const {
        return !blocker_.isFinished();
    }
    void release() {
        if (released_) return;
        released_ = true;
        gate_->release.release();
        pool_->setMaxThreadCount(previousMax_);
        blocker_.waitForFinished();
    }

private:
    struct Gate {
        QSemaphore entered;
        QSemaphore release;
    };
    QThreadPool* pool_;
    int previousMax_;
    std::shared_ptr<Gate> gate_;
    QFuture<void> blocker_;
    bool released_ = false;
};

enum class MediaImportTermination { Cancel, Deadline };

void verifyMediaImportTermination(MediaImportTermination termination) {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("terminal-import.png"));
    QImage image(32, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath, "PNG"));
    auto model = std::make_unique<CapturingModel>();
    CapturingModel* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel, 1000));
    panel.openSession(controller.createSession(directory.path()));
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor && send);
    const auto pasteFixture = [editor, imagePath] {
        auto* mime = new QMimeData;
        mime->setUrls({QUrl::fromLocalFile(imagePath)});
        QApplication::clipboard()->setMimeData(mime);
        editor->paste();
    };
    // A normal completed import creates the production pool. Clear its marker
    // before blocking that pool, so only the second import can affect this case.
    pasteFixture();
    QTRY_VERIFY_WITH_TIMEOUT(editor->toPlainText().contains(QChar(0xFFFC)), 1000);
    editor->clear();
    QTRY_VERIFY_WITH_TIMEOUT(mediaImportPendingText(panel).isEmpty(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(
        panel.findChildren<QFutureWatcherBase*>(QStringLiteral("agentMediaImportWatcher")).isEmpty(), 1000);
    auto* pool = qApp->findChild<QThreadPool*>(QStringLiteral("agentComposerMediaImportPool"));
    QVERIFY2(pool, "The ordinary composer import must expose its named diagnostic pool.");
    ScopedComposerImportBlocker blocker(pool);
    QVERIFY(blocker.waitUntilEntered());
    const QString text = QStringLiteral("Keep this text while media imports.");
    editor->setPlainText(text);
    pasteFixture();
    QTRY_VERIFY_WITH_TIMEOUT(!mediaImportPendingText(panel).isEmpty(), 1000);
    QCOMPARE(editor->toPlainText(), text);
    const QString capturePrefix = QString::fromUtf8(qgetenv("MAICHAT_CAPTURE_MEDIA_IMPORT_PREFIX"));
    const QString captureKind = termination == MediaImportTermination::Cancel
                                    ? QStringLiteral("-cancel") : QStringLiteral("-deadline");
    if (!capturePrefix.isEmpty())
        QVERIFY(panel.grab().save(capturePrefix + captureKind + QStringLiteral("-pending.png")));
    auto* watcher = panel.findChild<QFutureWatcherBase*>(QStringLiteral("agentMediaImportWatcher"));
    QVERIFY(watcher);
    auto* deadline = watcher->findChild<QTimer*>(QStringLiteral("agentMediaImportDeadline"));
    QVERIFY(deadline);
    QVERIFY(deadline->isActive());
    QVERIFY(deadline->interval() > 0 && deadline->interval() <= 60000);
    QSignalSpy importFinished(watcher, &QFutureWatcherBase::finished);
    if (termination == MediaImportTermination::Cancel) {
        auto* cancel = panel.findChild<QPushButton*>(QStringLiteral("agentCancelMediaImports"));
        QVERIFY(cancel && cancel->isEnabled());
        cancel->click();
    } else {
        // Exercise the real production timer and event delivery, with no clock
        // substitute or test-only cancellation API.
        deadline->start(20);
    }
    QTRY_VERIFY_WITH_TIMEOUT(mediaImportPendingText(panel).isEmpty(), 1000);
    QCOMPARE(editor->toPlainText(), text);
    if (!capturePrefix.isEmpty())
        QVERIFY(panel.grab().save(capturePrefix + captureKind + QStringLiteral("-recovered.png")));
    QVERIFY(blocker.isBlocked());
    QCOMPARE(importFinished.count(), 0);
    QVERIFY(send->isEnabled());
    QSignalSpy turnFinished(&controller, &AgentController::turnFinished);
    send->click();
    QTRY_COMPARE_WITH_TIMEOUT(turnFinished.count(), 1, 1000);
    const MaiModelRequest request = captured->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(QString::fromStdString(request.messages.back().content), text);
    QVERIFY(request.messages.back().images.empty());
    const QString laterDraft = QStringLiteral("New text after the import was released.");
    editor->setPlainText(laterDraft);
    blocker.release();
    QTRY_COMPARE_WITH_TIMEOUT(importFinished.count(), 1, 1000);
    QCOMPARE(editor->toPlainText(), laterDraft);
    QVERIFY(!editor->toPlainText().contains(QChar(0xFFFC)));
    QVERIFY(mediaImportPendingText(panel).isEmpty());
}

}  // namespace

class AgentPanelSessionTest : public QObject {
    Q_OBJECT

private slots:
    void headerProviderFollowsEffectiveSessionModel();
    void toolGroupArrowIsLargerAndKeepsItsClickTarget_data();
    void toolGroupArrowIsLargerAndKeepsItsClickTarget();
    void taskManagementEntryUsesOrdinaryApiAndClosesOnSessionChange();
    void contextPercentageUsesProviderUsageAndNotEstimator();
    void injectedContextStatusLifecycleIsVisibleAndIsolated_data();
    void injectedContextStatusLifecycleIsVisibleAndIsolated();
    void preservedDialogueOverflowFailsWithoutSummarizingOrReplacingHistory();
    void newSessionAvoidsFilesystemRoot();
    void emptySessionShowsWelcomeAndFirstMessageHidesIt();
    void welcomeToolRowsExplainEveryCategoryAndWrapAtNarrowWidths();
    void welcomeToolRowsOnlyAppendSessionDrafts();
    void welcomeToolRowsHideInternalGenerationAndCoverPublicRegistry_data();
    void welcomeToolRowsHideInternalGenerationAndCoverPublicRegistry();
    void welcomeToolRowsFollowCurrentSessionModel();
    void welcomeToolRowsUseModelIdsInsteadOfStatusLabels_data();
    void welcomeToolRowsUseModelIdsInsteadOfStatusLabels();
    void newSessionUsesAppWorkspaceInsteadOfProcessDirectory();
    void toolGroupCategoriesStayWithinTheirOwnGroup();
    void execSessionSurvivesAnOrdinaryTurnAndContinuesThroughApproval();
    void qrCodeToolProducesOneImageLiveAndAfterReplay_data();
    void qrCodeToolProducesOneImageLiveAndAfterReplay();
    void newSessionOffersWorkspaceChoice();
    void chosenWorkspaceKeepsCurrentSession();
    void explicitNewSessionUsesChosenDirectory();
    void chosenWorkspaceRejectsBusySession();
    void sessionToolEventsRefreshListAndRecoverDeletedSelection();
    void localSessionMenuOffersDelete();
    void answerFromAnotherSessionDoesNotLeakIn();
    void anotherSessionFailingDoesNotShowAnError();
    void failedTurnNoticeSurvivesColdReplay_data();
    void failedTurnNoticeSurvivesColdReplay();
    void previousFailureIsClearedByNewTurn_data();
    void previousFailureIsClearedByNewTurn();
    void newInputDismissesOnlyItsFailure_data();
    void newInputDismissesOnlyItsFailure();
    void restoringDraftDoesNotDismissFailure_data();
    void restoringDraftDoesNotDismissFailure();
    void inputDismissalBeforeOutcomeCommitSurvivesIdle();
    void anotherSessionTitleDoesNotRenameTheHeader();
    void currentSessionTitleStaysInTheSessionList();
    void subAgentCardsKeepTaskAndStreamedLatestLineVisible();
    void subAgentCardsUseConsistentWidthAndExpandableSummary();
    void subAgentCardsStayBesideTheirSpawnPartsAcrossReplay_data();
    void subAgentCardsStayBesideTheirSpawnPartsAcrossReplay();
    void subAgentCardsWaitForTheirHistoryPage();
    void approvalFromAnotherSessionIsStillShown();
    void pendingApprovalIsRestoredAfterSessionSwitch();
    void approvedChildToolCompletesWhileParentPageIsCached();
    void childToolsStayInTheirSession();
    void pendingQuestionIsRestoredOnlyInItsSession();
    void questionAnswerOnVerifiedRestoredPageKeepsItsOwner();
    void questionUsesNormalTranscriptAndSurvivesColdReplay();
    void childQuestionUsesParentComposerWithoutConsumingMedia();
    void childQuestionKeepsItsPositionBetweenParentParts();
    void nestedQuestionsFollowOrderAndReleaseAfterCancellation();
    void rootQuestionAfterSteeringKeepsItsPartPosition();
    void stoppedQuestionReleasesComposerWithoutLosingDraft();
    void externalQuestionAnswerReleasesComposerWithoutLosingDraft();
    void expiredQuestionKeepsDraftUntilExplicitResend();
    void composerDraftsStayInTheirSessions();
    void waitingIndicatorSurvivesSwitchingAwayAndBack();
    void reasoningStatusSurvivesSwitchBeforeCheckpoint();
    void thinkingContentNeverRendersLiveOrAfterRestore();
    void intermediateProgressStaysVisibleAcrossToolsAndHistoryRestore();
    void consecutiveToolsShareDisclosureWithoutChangingReceipts();
    void busyComposerAcceptsOrderedSteeringWithoutStopping();
    void backgroundPreparationBoundsOwnersAndMessages();
    void coldHistoryYieldsAfterOneSlowOwner();
    void coldHistoryAppearsInBatchesWithoutLosingMessageParts_data();
    void coldHistoryAppearsInBatchesWithoutLosingMessageParts();
    void coldHistoryBatchSwitchDoesNotLeakAndCachedPageResumes();
    void coldHistoryBatchesPreserveScrollPosition_data();
    void coldHistoryBatchesPreserveScrollPosition();
    void coldHistoryBatchCallbacksCannotRestoreClearedMessages();
    void coldHistoryUpwardGestureFinishesPendingPage_data();
    void coldHistoryUpwardGestureFinishesPendingPage();
    void coldHistoryBatchReadsRevisedPendingMessageFromStore();
    void deferredHistoryRestoreDoesNotOverrideNewUserScroll();
    void pendingHistoryWorkspaceChangeRefreshesAuthoritativeMetadata();
    void historyOpensLatestPageAndPrependsWithoutMovingReadingAnchor();
    void sessionSwitchRetainsUnchangedRenderedMessages_data();
    void sessionSwitchRetainsUnchangedRenderedMessages();
    void cachedSessionAddsBackgroundMessagesWithoutReplacingHistory();
    void clearedCachedSessionDoesNotRestoreRemovedHistory();
    void boundedSessionPagesPreserveComposerDrafts();
    void pageBudgetReleasesOversizedPendingMediaWithoutLosingDraft();
    void answeredCachedQuestionDoesNotReclaimComposer();
    void emptyCachedSessionCanLoadEarlierBackgroundHistory();
    void changedCompletedMessageRefreshesItsCachedPage();
    void collapsedToolDetailsAreFormattedOnlyOnDisclosure();
    void commandReceiptsShowReadableOutputWithoutChangingHistory_data();
    void commandReceiptsShowReadableOutputWithoutChangingHistory();
    void stopKeepsUnacceptedDraftAndInputEditable();
    void quoteActionFollowsStreamedOwnerAfterSessionRestore();
    void waitingIndicatorAppearsBeforeFirstModelChunk();
    void waitingIndicatorClearsWhenModelHasNoReasoning();
    void unconfiguredModelOpensConfigurationInsteadOfFailingTurn();
    void recoverableCredentialSendOwnsOnePromptAndStopPreservesNextDraft();
    void desktopAgentSuppliesMarkdownSystemPrompt();
    void composerMatchesImLayoutAndUsesEmbeddedSendAction();
    void composerTextMimeUsesOnlyLiteralText_data();
    void composerTextMimeUsesOnlyLiteralText();
    void composerMimeHandlerAndInlineImagesKeepTheirExistingPath();
    void normalAgentComposerDropsSourceFormattingAndSendsLiteralText();
    void localFileDropKeepsDraftAndSendsReferences_data();
    void localFileDropKeepsDraftAndSendsReferences();
    void localDirectoryDropKeepsDraftAndSendsReferences_data();
    void localDirectoryDropKeepsDraftAndSendsReferences();
    void directoryReferenceMissingBeforeSendKeepsDraft();
    void dollarPathsRemainLiteralReferences_data();
    void dollarPathsRemainLiteralReferences();
    void fileDraftValidationAndRemovalNeverDeleteSources();
    void fileDraftSurvivesQuestionAnswer();
    void fileDropWhileBusyWaitsForExplicitSteering();
    void filePickerUsesTheSameAttachmentPath();
    void localFileDropsNegotiateCopyWithoutMovingSources_data();
    void localFileDropsNegotiateCopyWithoutMovingSources();
    void boundedFileProbeKeepsMediaCandidates_data();
    void boundedFileProbeKeepsMediaCandidates();
    void largeDocumentsRemainReferencesWithinAttachmentBudget();
    void conversationAndComposerUseResizableSplitter();
    void composerResizeHandleAlignsWithEditorBorder();
    void composerPlaceholderFitsAtMinimumHeight();
    void conversationUsesAvailableWidth();
    void pastedImageUsesTheSharedComposerAndReachesTheModel();
    void sentImagesOpenNormalPreviewLiveAndAfterRestore();
    void mediaImportDoesNotWaitForUnrelatedGlobalPoolWork();
    void cancelingMediaImportKeepsTextAndIgnoresLateCompletion();
    void mediaImportDeadlineReleasesTheComposer();
    void cancelingCompletedImportThenDestroyingPanelCleansOwnedCopy();
    void pastedVideoDraftSurvivesSessionSwitchAndReachesModel();
    void videoImportFinishesInItsOriginalSession();
    void actionPanelMatchesMobileModelAndPolicyFlow();
    void mainModelChoicesStaySeparateFromReasoningEffort();
    void mainModelEffortOptionsFollowTheSelectedModel_data();
    void mainModelEffortOptionsFollowTheSelectedModel();
    void mainModelValueFollowsTheSelectedSession();
    void firstModelSelectionPreservesTheBlankPageDraft();
    void newAgentOutputDoesNotInterruptReadingHistory();
    void switchingSessionsShowsLatestMessage();
    void inlineMediaBubblesRespectMessageBoundary();
    void completedPdfToolShowsPreviewCardAfterRestore();
    void videoArtifactUsesCompactPlayBadge();
    void audioArtifactUsesCompactPlaybackCard();
    void inlineAudioPausesWhenSwitchingSessions();
    void quotedMessageIsSentAndShownInTheComposer();
    void messageMenuReplyUsesExistingQuoteAndPreservesDraft();
    void importedHistoryShowsPassiveOriginalTextAcrossRestore();
    void importedHistoryUnavailableNeverShowsInternalEnvelope();
    void ordinaryHistoryLookalikeRemainsLiveUserText();
    void remotePromptAppearsInOpenOwnerSession();
    void answerIsDisplayedOnlyWhenCommitted();
    void localPromptKeepsOneBubbleAfterUserMessageEvent();
};

namespace {

// 一套跑起来的面板 + 它背后的核心。
struct Harness {
    std::unique_ptr<AgentController> controller;
    std::unique_ptr<AgentChatPanel> panel;
    QString mine;
    QString other;

    Harness() {
        // 空的数据库路径 = 内存库，用例之间互不影响。
        controller = std::make_unique<AgentController>(std::make_unique<SilentModel>(), QString());
        panel = std::make_unique<AgentChatPanel>(*controller);
        panel->resize(700, 500);
        panel->show();
        mine = controller->createSession(QDir::currentPath());
        other = controller->createSession(QDir::currentPath());
        panel->openSession(mine);
    }

    MarkdownView* view() const {
        return panel->findChild<MarkdownView*>();
    }

    QPushButton* sendButton() const {
        return panel->findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    }

    // 直接往事件总线上发一条，模拟另一个会话（子 Agent）在动。
    void publishFromOther(MaiEventType type, const QString& detail = QString()) {
        MaiEvent event;
        event.id = "evt_test";
        event.type = type;
        event.sessionId = other.toUtf8().constData();
        event.messageId = "msg_other";
        event.partId = "prt_other";
        event.field = "text";
        event.delta = detail.toUtf8().constData();
        event.detail = detail.toUtf8().constData();
        controller->agent().eventBus().publish(event);
        // 事件是排队送到主线程的，等它到。
        QTest::qWait(120);
    }
};

QSet<QString> welcomeToolNames(const AgentChatPanel& panel) {
    QSet<QString> names;
    for (const auto* row : panel.findChildren<QPushButton*>(QStringLiteral("agentWelcomeFeature")))
        for (const QString& name : row->property("toolNames").toStringList()) names.insert(name);
    return names;
}

}  // namespace

void AgentPanelSessionTest::emptySessionShowsWelcomeAndFirstMessageHidesIt() {
    Harness harness;
    harness.panel->resize(1100, 800);
    QCoreApplication::processEvents();
    auto* welcome = harness.panel->findChild<QWidget*>(QStringLiteral("agentWelcomeView"));
    auto* heading = harness.panel->findChild<QLabel*>(QStringLiteral("agentWelcomeHeading"));
    auto* editor = harness.panel->findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(welcome != nullptr && heading != nullptr && editor != nullptr);
    QCOMPARE(heading->text(), QStringLiteral("从这里开始创作"));
    QVERIFY(welcome->isVisibleTo(harness.panel.get()));
    QVERIFY(harness.view()->isEmpty());
    const QString capture = qEnvironmentVariable("MAICHAT_WELCOME_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(harness.panel->grab().save(capture));
    harness.panel->resize(700, 500);
    QCoreApplication::processEvents();
    auto* scroll = qobject_cast<QScrollArea*>(welcome);
    QVERIFY(scroll != nullptr);
    QVERIFY(!scroll->horizontalScrollBar()->isVisible());
    QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
    const QString compactCapture = qEnvironmentVariable("MAICHAT_WELCOME_COMPACT_CAPTURE");
    if (!compactCapture.isEmpty()) QVERIFY(harness.panel->grab().save(compactCapture));
    harness.panel->resize(550, 500);
    QCoreApplication::processEvents();
    QVERIFY(scroll->verticalScrollBar()->maximum() > 0);

    editor->setPlainText(QStringLiteral("检查欢迎页切换"));
    harness.sendButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(!welcome->isVisibleTo(harness.panel.get()), 3000);
    QVERIFY(!harness.view()->isEmpty());

    harness.panel->openSession(harness.other);
    QTRY_VERIFY_WITH_TIMEOUT(welcome->isVisibleTo(harness.panel.get()), 3000);
    harness.panel->openSession(harness.mine);
    QTRY_VERIFY_WITH_TIMEOUT(!welcome->isVisibleTo(harness.panel.get()), 3000);
}

void AgentPanelSessionTest::welcomeToolRowsHideInternalGenerationAndCoverPublicRegistry_data() {
    QTest::addColumn<QString>("model");
    QTest::addColumn<QString>("expectedModel");
    QTest::addColumn<bool>("imageToolsAvailable");
    QTest::newRow("default-image-model") << QString() << QStringLiteral("glm-5.4") << true;
    QTest::newRow("explicit-flagship-image-model") << QStringLiteral("glm-5.4") << QStringLiteral("glm-5.4") << true;
    QTest::newRow("explicit-image-model") << QStringLiteral("glm-5.3-flash") << QStringLiteral("glm-5.3-flash") << true;
}

void AgentPanelSessionTest::welcomeToolRowsHideInternalGenerationAndCoverPublicRegistry() {
    QFETCH(QString, model);
    QFETCH(QString, expectedModel);
    QFETCH(bool, imageToolsAvailable);
    // Capture the production registry at its ordinary host-registration boundary.
    // Its lifetime belongs to Controller's Agent. Read declarations for the
    // actual Session model, not a different hard-coded model's capabilities.
    // Reading declarations does not execute media tools or submit a model turn.
    MaiToolRegistry* tools = nullptr;
    QWidget mediaHost;
    AgentController controller(std::make_unique<SilentModel>(), QString(),
                               [&tools, &mediaHost](MaiToolRegistry& registry) {
                                   registerDesktopMediaTools(registry, &mediaHost);
                                   registerMaiCloudDriveTools(registry, {});
                                   tools = &registry;
                               });
    AgentChatPanel panel(controller);
    panel.resize(700, 700);
    panel.show();
    const QString sessionId = controller.createSession(QDir::currentPath());
    if (!model.isEmpty()) QVERIFY(controller.setModel(sessionId, model));
    panel.openSession(sessionId);
    AgentController::SessionModelConfiguration configuration;
    QVERIFY(controller.sessionModelConfiguration(sessionId, configuration));
    QCOMPARE(configuration.model, expectedModel);
    auto* welcome = panel.findChild<QScrollArea*>(QStringLiteral("agentWelcomeView"));
    QVERIFY(welcome);
    const auto rows = welcome->findChildren<QPushButton*>(QStringLiteral("agentWelcomeFeature"));
    QSet<QString> listed;
    QString allText;
    for (const auto* row : rows) {
        allText += row->accessibleName() + row->accessibleDescription();
        QVERIFY(row->accessibleName() != QStringLiteral("图片创作"));
        for (const QString& name : row->property("toolNames").toStringList()) {
            QVERIFY2(!listed.contains(name), qPrintable(name));
            listed.insert(name);
            QVERIFY2(row->accessibleDescription().contains(name), qPrintable(name));
        }
    }
    for (const QString& name :
         {QStringLiteral("wan_video"), QStringLiteral("seedance_video"), QStringLiteral("minimax_video"),
          QStringLiteral("kling_bailian_video"), QStringLiteral("wan_image"), QStringLiteral("seedream_image"),
          QStringLiteral("glm_image"), QStringLiteral("minimax_image"), QStringLiteral("kling_bailian_image")}) {
        QVERIFY(!listed.contains(name));
        QVERIFY(!allText.contains(name));
    }
    QSet<QString> expected;
    QVERIFY(tools);
    // 暂停必须作用于模型真实可调用的注册表，不能只从欢迎页隐藏；
    // 内部实例继续供已提交任务恢复使用，不允许新建付费任务。
    for (const char* name : {"minimax_video", "kling_bailian_video"}) {
        QVERIFY(tools->find(name));
        QVERIFY(!tools->findForModel(name, configuration.model.toStdString()));
        QVERIFY(!tools->findForModel(name));
    }
    for (const MaiToolSpec& tool : tools->specs(configuration.model.toStdString()))
        expected.insert(QString::fromStdString(tool.name));
    QCOMPARE(listed, expected);
    // Existing files and local media remain independently available while paid
    // creation tools are hidden; no provider selection is implied by the guide.
    QCOMPARE(listed.contains(QStringLiteral("view_image")), imageToolsAvailable);
    QCOMPARE(listed.contains(QStringLiteral("screenshot")), imageToolsAvailable);
    QVERIFY(listed.contains(QStringLiteral("agent_send_media")));
    QVERIFY(listed.contains(QStringLiteral("agent_send_file")));
    QVERIFY(listed.contains(QStringLiteral("maichat_play_video")));
    QVERIFY(listed.contains(QStringLiteral("maichat_play_local_music")));
    QVERIFY(listed.contains(QStringLiteral("maichat_cloud_drive_upload_media")));
    QVERIFY(listed.contains(QStringLiteral("maichat_cloud_drive_download_media")));
    QVERIFY(listed.contains(QStringLiteral("exec_command")));
    QVERIFY(listed.contains(QStringLiteral("write_stdin")));
    for (const char* name : {"shell", "shell_input", "desktop_process_start", "desktop_process_read", "desktop_process_write", "desktop_process_stop", "desktop_browser"}) {
        QVERIFY2(!tools->find(name), name);
        QVERIFY2(!listed.contains(QString::fromLatin1(name)), name);
    }
    QVERIFY(controller.agent().listMessages(panel.sessionId().toStdString()).empty());

    // This fixture registers the real cloud/media families. Exercise their long
    // tool-name list here; the base layout Harness intentionally has no cloud
    // host tools and cannot prove that this multi-line row fits narrow widths.
    QPushButton* cloudRow = nullptr;
    for (auto* row : rows) {
        if (row->property("toolNames").toStringList().contains(
                QStringLiteral("maichat_cloud_drive_list_pending_uploads")))
            cloudRow = row;
    }
    QVERIFY(cloudRow);
    auto* cloudTools = cloudRow->findChild<QLabel*>(QStringLiteral("agentWelcomeFeatureTools"));
    QVERIFY(cloudTools);
    const QStringList cloudToolNames = cloudRow->property("toolNames").toStringList();
    QVERIFY(cloudToolNames.size() >= 16);
    QVERIFY(cloudTools->wordWrap());
    for (const QString& name : cloudToolNames) QVERIFY(cloudTools->text().contains(name));
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    for (const int width : {1100, 700, 550}) {
        panel.resize(width, 700);
        QCoreApplication::processEvents();
        welcome->ensureWidgetVisible(cloudTools, 0, 0);
        QCoreApplication::processEvents();
        QCOMPARE(welcome->horizontalScrollBar()->maximum(), 0);
        QVERIFY(!welcome->horizontalScrollBar()->isVisible());
        QVERIFY(cloudTools->height() > cloudTools->fontMetrics().lineSpacing());
        const QRect viewportRow(cloudRow->mapTo(welcome->viewport(), QPoint()), cloudRow->size());
        QVERIFY(viewportRow.left() >= 0 && viewportRow.right() < welcome->viewport()->width());
        for (auto* label : cloudRow->findChildren<QLabel*>()) {
            QVERIFY(label->isVisibleTo(cloudRow));
            QVERIFY(cloudRow->rect().contains(QRect(label->mapTo(cloudRow, QPoint()), label->size())));
            const QRect textRect = label->fontMetrics().boundingRect(
                QRect(0, 0, label->contentsRect().width(), 10000), Qt::TextWordWrap, label->text());
            QVERIFY2(textRect.height() <= label->contentsRect().height(),
                     qPrintable(QStringLiteral("Cloud-drive label clipped at width %1: %2")
                                    .arg(width).arg(label->objectName())));
        }
        QVERIFY(captureAgentFixture(panel,
                    QStringLiteral("welcome-cloud-tools-%1-%2").arg(configuration.model).arg(width)));
    }
}

void AgentPanelSessionTest::headerProviderFollowsEffectiveSessionModel() {
    Harness harness;
    auto* provider = harness.panel->findChild<QLabel*>(QStringLiteral("agentModelProvider"));
    QVERIFY(provider);
    QVERIFY(!provider->wordWrap());
    const QList<QPair<QString, QString>> cases{
        {QStringLiteral("gpt-6.1-sol"), QStringLiteral("OpenAI")},
        {QStringLiteral("deepseek-flash"), QStringLiteral("DeepSeek")},
        {QStringLiteral("glm-5.4"), QStringLiteral("智谱 GLM")},
        {QStringLiteral("gpt-6.2-sol"), QStringLiteral("OpenAI")},
        {QStringLiteral("owned-custom-model"), QStringLiteral("提供商未确认")}};
    for (const auto& item : cases) {
        QVERIFY(harness.controller->setModel(harness.mine, item.first));
        harness.panel->refreshModelConfiguration();
        QTRY_COMPARE(provider->text(), item.second);
        QVERIFY(provider->isVisibleTo(harness.panel.get()));
        QVERIFY(provider->toolTip().contains(item.first));
    }
    QVERIFY(harness.controller->setModel(harness.other, QStringLiteral("gpt-6.1-sol")));
    harness.panel->openSession(harness.other);
    QTRY_COMPARE(provider->text(), QStringLiteral("OpenAI"));
    harness.panel->setModelLabel(QStringLiteral("正在连接模型"), false);
    QTRY_COMPARE(provider->text(), QStringLiteral("OpenAI"));
    harness.panel->openSession(harness.mine);
    QTRY_COMPARE(provider->text(), QStringLiteral("提供商未确认"));
    harness.panel->openSession(harness.other);
    const QString evidence = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QDir().mkpath(evidence);
        QVERIFY(harness.panel->grab().save(QDir(evidence).filePath(QStringLiteral("model-provider-header.png"))));
    }
}

void AgentPanelSessionTest::taskManagementEntryUsesOrdinaryApiAndClosesOnSessionChange() {
    Harness harness;
    auto* tasks = harness.panel->findChild<QPushButton*>(QStringLiteral("agentTasksButton"));
    QVERIFY(tasks);
    QVERIFY(!tasks->isVisible());
    QJsonObject created;
    harness.controller->manageSessionTasks(harness.mine,
        {{"action", "session_task_create"}, {"requestId", "owned-entry-create"}, {"title", "Owned task"},
         {"instruction", "Owned scheduled instruction"},
         {"execute_at_utc_ms", double(QDateTime::currentMSecsSinceEpoch() + 3600000)}},
        this, [&](const QJsonObject& result) { created = result; });
    QTRY_VERIFY(created.value("ok").toBool());
    QTRY_VERIFY(tasks->isVisible() && tasks->isEnabled());
    harness.panel->raise();
    harness.panel->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(harness.panel.get()));
    tasks->click();
    QPointer<QDialog> dialog = harness.panel->findChild<QDialog*>(QStringLiteral("agentSessionTaskDialog"));
    QVERIFY(dialog && dialog->isVisible());
    QPointer<QListWidget> list = dialog->findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QVERIFY(list);
    // Native focus changes can dismiss a tool window while this asynchronous read completes.
    QTRY_VERIFY(list && list->count() == 1);
    QVERIFY(!dialog->findChild<QPushButton*>(QStringLiteral("agentScheduledTaskNew")));
    QVERIFY(harness.controller->agent().listMessages(harness.mine.toStdString()).empty());
    harness.panel->openSession(harness.other);
    QTRY_VERIFY(harness.panel->findChild<QDialog*>(QStringLiteral("agentSessionTaskDialog")) == nullptr);
    QVERIFY(harness.controller->agent().listMessages(harness.other.toStdString()).empty());
    QVERIFY(!tasks->isVisible());
}

void AgentPanelSessionTest::toolGroupArrowIsLargerAndKeepsItsClickTarget_data() {
    QVERIFY(registerBundledUiFonts());
    QTest::addColumn<QString>("family");
    QTest::addColumn<QString>("preset");
    QTest::addColumn<qreal>("zoom");
    // Exercise the real preference path: a child with its own QSS can retain
    // the application font despite setFont() on its parent fixture.
    const auto families = UiZoom::availableFontFamilyIds();
    for (int index = 0; index < families.size(); ++index)
        for (const auto& preset : {QStringLiteral("standard"), QStringLiteral("extraLarge")})
            for (qreal zoom : {0.8, 1.0, 2.0}) {
                const auto name = QStringLiteral("font%1-%2-zoom%3").arg(index).arg(preset).arg(zoom).toLatin1();
                QTest::newRow(name.constData()) << families[index] << preset << zoom;
            }
}

void AgentPanelSessionTest::toolGroupArrowIsLargerAndKeepsItsClickTarget() {
    QFETCH(QString, family);
    QFETCH(QString, preset);
    QFETCH(qreal, zoom);
    const qreal oldZoom = UiZoom::factor();
    const QString oldPreset = UiZoom::textPreset();
    const QString oldFamily = UiZoom::fontFamilyId();
    const QFont oldAppFont = qApp->font();
    const auto restore = qScopeGuard([oldZoom, oldPreset, oldFamily, oldAppFont] {
        UiZoom::setFactor(oldZoom);
        UiZoom::setTextPreset(oldPreset);
        UiZoom::setFontFamilyId(oldFamily);
        qApp->setFont(oldAppFont);
        UiZoom::refreshText();
    });
    UiZoom::setFactor(zoom);
    UiZoom::setTextPreset(preset);
    UiZoom::setFontFamilyId(family);
    QFont appFont = qApp->font();
    appFont.setHintingPreference(QFont::PreferNoHinting);
    qApp->setFont(appFont);
    UiZoom::refreshText();
    AgentToolGroupWidget group(QStringLiteral("owned-disclosure"));
    group.setTitle(QStringLiteral("Shell 执行 3 次 · 已完成"));
    group.addDetail(new QLabel(QStringLiteral("Owned tool output")));
    group.show();
    QVERIFY(QTest::qWaitForWindowExposed(&group));
    auto* button = group.disclosureButton();
    QCOMPARE(button->font().family(), UiZoom::fontFamilies().first());
    auto* arrow = group.findChild<QWidget*>(QStringLiteral("agentToolGroupChevron"));
    QVERIFY(arrow);
    QVERIFY(arrow->width() >= UiZoom::s(24));
    QVERIFY(arrow->testAttribute(Qt::WA_TransparentForMouseEvents));
    QVERIFY(button->height() >= UiZoom::s(30));
    QVERIFY(!group.isExpanded());
    QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, arrow->mapTo(button, arrow->rect().center()));
    QVERIFY(group.isExpanded());
    QTest::mouseClick(button, Qt::LeftButton);
    QVERIFY(!group.isExpanded());
    const QString evidence = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    const QString tag = QString::fromLatin1(QTest::currentDataTag());
    if (!evidence.isEmpty()) {
        QDir().mkpath(evidence);
        QVERIFY(group.grab().save(QDir(evidence).filePath(QStringLiteral("larger-tool-disclosure-%1.png").arg(tag))));
    }
    // The button paints its own text while the chevron is a child widget.
    // Its text size hint does not include that child's layout footprint.
    QStyleOptionButton option;
    option.initFrom(button);
    option.text = button->text();
    const QRect content = button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button);
    const QRect ink = button->fontMetrics().boundingRect(content,
        Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, button->text());
    const QRect chevron(arrow->mapTo(button, QPoint()), arrow->size());
    const qreal dpr = button->devicePixelRatioF();
    QImage textOnly(button->size() * dpr, QImage::Format_ARGB32_Premultiplied);
    textOnly.setDevicePixelRatio(dpr);
    textOnly.fill(Qt::white);
    button->render(&textOnly, QPoint(), QRegion(), QWidget::DrawWindowBackground);
    QImage withChildren(textOnly.size(), textOnly.format());
    withChildren.setDevicePixelRatio(dpr);
    withChildren.fill(Qt::white);
    button->render(&withChildren);
    int erasedInk = 0;
    for (int y = 0; y < textOnly.height(); ++y)
        for (int x = 0; x < textOnly.width(); ++x)
            if (textOnly.pixelColor(x, y).lightness() < 200 &&
                withChildren.pixelColor(x, y).lightness() > 230) ++erasedInk;
    qInfo() << "tool-summary" << button->size() << button->font() << "content" << content
            << "ink" << ink << "chevron" << chevron << "erased-ink" << erasedInk;
    if (!evidence.isEmpty()) {
        QVERIFY(textOnly.save(QDir(evidence).filePath(QStringLiteral("tool-summary-text-only-%1.png").arg(tag))));
        QVERIFY(withChildren.save(QDir(evidence).filePath(QStringLiteral("tool-summary-with-chevron-%1.png").arg(tag))));
    }
    QVERIFY2(ink.right() + UiZoom::s(4) <= chevron.left(),
             "Summary text and chevron must have separate layout space");
    QVERIFY2(content.contains(ink), "The entire summary text must fit the button's text content area");
    QCOMPARE(erasedInk, 0);
}

void AgentPanelSessionTest::welcomeToolRowsFollowCurrentSessionModel() {
    Harness harness;
    QVERIFY(harness.controller->setModel(harness.mine, QStringLiteral("deepseek-v4-pro")));
    QVERIFY(harness.controller->setModel(harness.other, QStringLiteral("glm-5.4")));
    harness.panel->refreshModelConfiguration();
    auto* editor = harness.panel->findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("Keep the text-only session draft."));
    const MaiApprovalPolicy policy = harness.controller->approvalPolicy();
    QVERIFY(!welcomeToolNames(*harness.panel).contains(QStringLiteral("view_image")));
    QVERIFY(!welcomeToolNames(*harness.panel).contains(QStringLiteral("screenshot")));
    QSet<QString> textOnlyExpected;
    for (const auto& tool : harness.controller->availableToolSpecs(QStringLiteral("deepseek-v4-pro")))
        textOnlyExpected.insert(QString::fromStdString(tool.name));
    QCOMPARE(welcomeToolNames(*harness.panel), textOnlyExpected);

    harness.panel->openSession(harness.other);
    QVERIFY(welcomeToolNames(*harness.panel).contains(QStringLiteral("view_image")));
    QSet<QString> visionExpected;
    for (const auto& tool : harness.controller->availableToolSpecs(QStringLiteral("glm-5.4")))
        visionExpected.insert(QString::fromStdString(tool.name));
    QCOMPARE(welcomeToolNames(*harness.panel), visionExpected);
    editor->setPlainText(QStringLiteral("Keep the image session draft."));

    harness.panel->openSession(harness.mine);
    QCOMPARE(welcomeToolNames(*harness.panel), textOnlyExpected);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep the text-only session draft."));
    harness.panel->openSession(harness.other);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep the image session draft."));
    QCOMPARE(harness.controller->approvalPolicy(), policy);
    QVERIFY(harness.controller->agent().listMessages(harness.mine.toStdString()).empty());
    QVERIFY(harness.controller->agent().listMessages(harness.other.toStdString()).empty());
}

void AgentPanelSessionTest::welcomeToolRowsUseModelIdsInsteadOfStatusLabels_data() {
    QTest::addColumn<QString>("label");
    QTest::addColumn<bool>("configured");
    QTest::addColumn<QString>("sessionModel");
    QTest::addColumn<QString>("expectedModel");
    struct LabelCase {
        const char* tag;
        QString label;
        bool configured;
        QString blankModel;
    };
    const QList<LabelCase> labels = {
        {"empty", QString(), false, QString()},
        {"unconfigured", QStringLiteral("未配置模型"), false, QString()},
        {"connecting", QStringLiteral("正在连接模型"), false, QString()},
        {"not-enabled", QStringLiteral("模型未开通"), false, QString()},
        {"connection-failed", QStringLiteral("模型连接失败"), false, QString()},
        {"text-model", QStringLiteral("glm-5.4"), true, QStringLiteral("glm-5.4")},
        {"image-model", QStringLiteral("glm-5.3-flash"), true, QStringLiteral("glm-5.3-flash")},
        {"deepseek-model", QStringLiteral("deepseek-flash"), true, QStringLiteral("deepseek-flash")},
        {"text-credentials-pending", QStringLiteral("glm-5.4"), false, QStringLiteral("glm-5.4")},
    };
    for (const auto& item : labels) {
        const QByteArray blankTag = QByteArray(item.tag) + "-blank";
        QTest::newRow(blankTag.constData()) << item.label << item.configured << QString() << item.blankModel;
        for (const QString& model : {QStringLiteral("glm-5.4"), QStringLiteral("glm-5.3-flash")}) {
            const QByteArray tag = QByteArray(item.tag) + "-session-" + model.toUtf8();
            QTest::newRow(tag.constData()) << item.label << item.configured << model << model;
        }
    }
}

void AgentPanelSessionTest::welcomeToolRowsUseModelIdsInsteadOfStatusLabels() {
    QFETCH(QString, label);
    QFETCH(bool, configured);
    QFETCH(QString, sessionModel);
    QFETCH(QString, expectedModel);
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    QString sessionId;
    if (!sessionModel.isEmpty()) {
        sessionId = controller.createSession(QDir::currentPath());
        QVERIFY(controller.setModel(sessionId, sessionModel));
        panel.openSession(sessionId);
    }
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* welcome = panel.findChild<QScrollArea*>(QStringLiteral("agentWelcomeView"));
    QVERIFY(editor && welcome);
    editor->setPlainText(QStringLiteral("Keep the pending draft and selected session."));
    const auto policy = controller.approvalPolicy();

    // MainWindow passes display-only connection states on the blank page. They
    // must preserve the public directory; existing Sessions always use their
    // own persisted model even if a different label arrives during refresh.
    panel.setModelLabel(label, configured);
    QSet<QString> expected;
    for (const auto& tool : controller.availableToolSpecs(expectedModel))
        expected.insert(QString::fromStdString(tool.name));
    QCOMPARE(welcomeToolNames(panel), expected);
    QCOMPARE(panel.sessionId(), sessionId);
    QCOMPARE(panel.findChild<QScrollArea*>(QStringLiteral("agentWelcomeView")), welcome);
    QCOMPARE(panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor")), editor);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep the pending draft and selected session."));
    QCOMPARE(controller.approvalPolicy(), policy);
    QVERIFY(controller.agent().listMessages(sessionId.toStdString()).empty());
    if (sessionId.isEmpty()) QVERIFY(controller.agent().listSessions().empty());
}

void AgentPanelSessionTest::welcomeToolRowsExplainEveryCategoryAndWrapAtNarrowWidths() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* welcome = harness.panel->findChild<QScrollArea*>(QStringLiteral("agentWelcomeView"));
    QVERIFY(welcome);
    QVERIFY(captureAgentFixture(*harness.panel, QStringLiteral("welcome-tool-directory")));
    const auto rows = welcome->findChildren<QPushButton*>(QStringLiteral("agentWelcomeFeature"));
    QVERIFY(!rows.isEmpty());
    auto* instruction = welcome->findChild<QLabel*>(QStringLiteral("agentWelcomeInstruction"));
    auto* boundary = welcome->findChild<QLabel*>(QStringLiteral("agentWelcomeBoundary"));
    QVERIFY(instruction && boundary);
    QVERIFY(instruction->text().contains(QStringLiteral("使用某工具帮我完成")));
    QVERIFY(instruction->text().contains(QStringLiteral("草稿")));
    QVERIFY(boundary->text().contains(QStringLiteral("不支持")));
    QVERIFY(boundary->text().contains(QStringLiteral("找不到")));

    // Walk the real scroll area at each width. Complete labels must stay inside
    // their single-column row and have enough height for their wrapped text.
    for (const int width : {1100, 700, 550}) {
        harness.panel->resize(width, 700);
        QCoreApplication::processEvents();
        QCOMPARE(welcome->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
        QVERIFY(welcome->verticalScrollBar()->maximum() > 0);
        QVERIFY(!welcome->horizontalScrollBar()->isVisible());
        QCOMPARE(welcome->horizontalScrollBar()->maximum(), 0);
        int previousBottom = -1;
        for (int index = 0; index < rows.size(); ++index) {
            auto* row = rows[index];
            auto* title = row->findChild<QLabel*>(QStringLiteral("agentWelcomeFeatureName"));
            auto* purpose = row->findChild<QLabel*>(QStringLiteral("agentWelcomeFeaturePurpose"));
            auto* example = row->findChild<QLabel*>(QStringLiteral("agentWelcomeFeatureExample"));
            QVERIFY(title && purpose && example);
            QCOMPARE(title->text(), row->accessibleName());
            QVERIFY(!purpose->text().isEmpty());
            QVERIFY(!example->text().isEmpty());
            QVERIFY(row->accessibleDescription().contains(purpose->text()));
            QVERIFY(row->accessibleDescription().contains(example->text()));
            QVERIFY(row->y() > previousBottom);
            previousBottom = row->geometry().bottom();
            welcome->ensureWidgetVisible(row, 0, 0);
            QCoreApplication::processEvents();
            QVERIFY(row->isVisibleTo(harness.panel.get()));
            const QRect viewportRow(row->mapTo(welcome->viewport(), QPoint()), row->size());
            QVERIFY(viewportRow.left() >= 0 && viewportRow.right() < welcome->viewport()->width());
            QVERIFY(viewportRow.intersects(welcome->viewport()->rect()));
            // Include all dynamically filtered tool-name labels. Cloud-drive
            // wrapping has a separate fixture with its real host registration.
            for (auto* label : row->findChildren<QLabel*>()) {
                QVERIFY(label->isVisibleTo(row));
                const QRect labelRect(label->mapTo(row, QPoint()), label->size());
                QVERIFY(row->rect().contains(labelRect));
                const QRect textRect = label->fontMetrics().boundingRect(
                    QRect(0, 0, label->contentsRect().width(), 10000), Qt::TextWordWrap, label->text());
                QVERIFY2(textRect.height() <= label->contentsRect().height(),
                         qPrintable(QStringLiteral("%1: clipped text at width %2").arg(row->accessibleName()).arg(width)));
            }
        }
        welcome->verticalScrollBar()->setValue(0);
        QCoreApplication::processEvents();
        QCOMPARE(welcome->verticalScrollBar()->value(), 0);
        QVERIFY(captureAgentFixture(*harness.panel, QStringLiteral("welcome-tool-list-%1").arg(width)));
    }
}

void AgentPanelSessionTest::welcomeToolRowsOnlyAppendSessionDrafts() {
    class CountingModel final : public MaiModelClient {
    public:
        MaiError stream(const MaiModelRequest&, const MaiStreamSink&, const std::atomic<bool>&) override {
            ++calls;
            return {};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
        std::atomic<int> calls{0};
    };
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    auto model = std::make_unique<CountingModel>();
    auto* counter = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString first = controller.createSession(workspace.path());
    const QString second = controller.createSession(workspace.path());
    panel.openSession(first);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* welcome = panel.findChild<QScrollArea*>(QStringLiteral("agentWelcomeView"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && welcome && view);
    const auto rows = welcome->findChildren<QPushButton*>(QStringLiteral("agentWelcomeFeature"));
    QVERIFY(!rows.isEmpty());
    const auto originalPolicy = controller.approvalPolicy();
    QSignalSpy userMessages(&controller, &AgentController::userMessageAdded);
    QSignalSpy completed(&controller, &AgentController::turnFinished);
    QSignalSpy configurations(&panel, &AgentChatPanel::modelConfigurationRequested);
    QString expected = QStringLiteral("Keep my original draft.");
    editor->setPlainText(expected);
    for (int index = 0; index < rows.size(); ++index) {
        welcome->ensureWidgetVisible(rows[index], 0, 0);
        QCoreApplication::processEvents();
        auto* example = rows[index]->findChild<QLabel*>(QStringLiteral("agentWelcomeFeatureExample"));
        QVERIFY(example);
        // Use window hit testing over the visible text, so a child label that
        // accidentally consumes pointer events cannot hide behind button::click.
        QTest::mouseClick(panel.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                          example->mapTo(&panel, example->rect().center()));
        expected += QLatin1Char('\n') + example->text();
        QCOMPARE(editor->toPlainText(), expected);
        QCOMPARE(panel.sessionId(), first);
        QVERIFY(welcome->isVisibleTo(&panel));
        QVERIFY(view->isEmpty());
        QVERIFY(controller.agent().listMessages(first.toStdString()).empty());
    }
    QTest::qWait(50);
    QCOMPARE(counter->calls.load(), 0);
    QCOMPARE(userMessages.count(), 0);
    QCOMPARE(completed.count(), 0);
    QCOMPARE(configurations.count(), 0);
    QCOMPARE(controller.approvalPolicy(), originalPolicy);

    // Returning to a conversation uses the ordinary composer draft store. The
    // example must not change another session or start a turn after navigation.
    panel.openSession(second);
    QCOMPARE(editor->toPlainText(), QString());
    editor->setPlainText(QStringLiteral("Independent second draft."));
    panel.openSession(first);
    QCOMPARE(editor->toPlainText(), expected);
    panel.openSession(second);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Independent second draft."));
    QCOMPARE(counter->calls.load(), 0);
    QCOMPARE(userMessages.count(), 0);
    QVERIFY(welcome->isVisibleTo(&panel));
}

void AgentPanelSessionTest::answerIsDisplayedOnlyWhenCommitted() {
    class Delayed final : public MaiModelClient {
    public:
        QSemaphore gate;
        MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            sink.onText("First ");
            gate.tryAcquire(1,5000);
            sink.onText("second");
            return {};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    };
    auto worker = std::make_unique<Delayed>();
    auto* model = worker.get();
    AgentController controller(std::move(worker),QString());
    QTemporaryDir folder;
    AgentChatPanel panel(controller);
    panel.resize(850,620);
    panel.show();
    const auto session = controller.createSession(folder.path());
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QSignalSpy delta(&controller,&AgentController::textDelta);
    QSignalSpy complete(&controller,&AgentController::textCommitted);
    QVERIFY(controller.sendPrompt(session,"owned request"));
    QTRY_VERIFY(!delta.isEmpty());
    const auto id = delta.first().at(2).toString();
    QTest::qWait(140);
    QVERIFY(!view->contains(id));
    model->gate.release();
    QTRY_VERIFY(!complete.isEmpty());
    QTRY_VERIFY(view->contains(id));
}

void AgentPanelSessionTest::remotePromptAppearsInOpenOwnerSession() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    auto model = std::make_unique<DelayedFirstChunkModel>(false);
    auto* controlled = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString sessionId = controller.createSession(workspace.path());
    panel.openSession(sessionId);
    auto* view = panel.findChild<MarkdownView*>();
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY(view && editor && stop);
    editor->setPlainText(QStringLiteral("Owned unsent local draft"));
    QSignalSpy accepted(&controller, &AgentController::turnStarted);
    QSignalSpy output(&controller, &AgentController::textDelta);
    DesktopSessionSyncHost host(controller);
    const QJsonObject result =
        host.applyCommand(sessionId, {{QStringLiteral("action"), QStringLiteral("prompt")},
                                      {QStringLiteral("text"), QStringLiteral("Owned message from another device")}});
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    const QString userId = result.value(QStringLiteral("user_message_id")).toString();
    QTRY_VERIFY_WITH_TIMEOUT(controlled->entered(), 1000);
    // Shared rows are mounted under a part ID. Compare the logical owner
    // when the backend returns the user message ID.
    QTRY_VERIFY_WITH_TIMEOUT(CreatorMessageRowTestHelpers::message(*view,userId), 1000);
    QTRY_COMPARE_WITH_TIMEOUT(accepted.count(), 1, 1000);
    QCOMPARE(output.count(), 0);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned unsent local draft"));
    auto visibleThinking = [&panel] {
        int count = 0;
        for (auto* widget : panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard")))
            if (widget->isVisibleTo(&panel)) ++count;
        return count;
    };
    QTRY_COMPARE_WITH_TIMEOUT(visibleThinking(), 1, 1000);
    QVERIFY(stop->isVisibleTo(&panel));
    const QString evidence = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QDir().mkpath(evidence);
        QVERIFY(panel.grab().save(QDir(evidence).filePath(QStringLiteral("remote-prompt-before-first-token.png"))));
    }
    const QString other = controller.createSession(workspace.path());
    panel.openSession(other);
    QCOMPARE(visibleThinking(), 0);
    panel.openSession(sessionId);
    QCOMPARE(visibleThinking(), 1);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned unsent local draft"));
    controlled->release();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(sessionId.toStdString()), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(visibleThinking(), 0, 1000);
      // Core 空闲与排队的 GUI 终态通知是两个观察边界，必须等真实控件完成更新。
      QTRY_VERIFY_WITH_TIMEOUT(!stop->isVisibleTo(&panel), 1000);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned unsent local draft"));
    if (!evidence.isEmpty())
        QVERIFY(panel.grab().save(QDir(evidence).filePath(QStringLiteral("remote-prompt-completed.png"))));
}

void AgentPanelSessionTest::localPromptKeepsOneBubbleAfterUserMessageEvent() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    const QString sessionId = controller.createSession(QDir::currentPath());
    panel.openSession(sessionId);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor != nullptr && send != nullptr && view != nullptr);
    editor->setPlainText(QStringLiteral("本机消息"));
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(sessionId.toStdString()), 3000);
    const auto messages = controller.agent().listMessagesPage(sessionId.toStdString(), "", 2);
    QCOMPARE(messages.size(), std::size_t(2));
    const QString userId = QString::fromStdString(messages.back().id);
    QCOMPARE(messages.back().role, MaiRole::User);
    QTRY_VERIFY_WITH_TIMEOUT(CreatorMessageRowTestHelpers::message(*view,userId), 3000);
    QCoreApplication::processEvents();  // Deliver queued MessageUpdated after the local button path.
    QVERIFY(view->contains(CreatorMessageRowTestHelpers::tailItem(*view, userId)));
    QVERIFY(!view->contains(QStringLiteral("local-1")));
    view->selectAll();
    QCOMPARE(CreatorMessageRowTestHelpers::documentText(*view).count(QStringLiteral("本机消息")),
             1);
    view->clearSelection();

    const QString otherSession = controller.createSession(QDir::currentPath());
    panel.openSession(otherSession);
    panel.openSession(sessionId);
    QTRY_VERIFY(CreatorMessageRowTestHelpers::message(*view,userId));
    view->selectAll();
    QCOMPARE(CreatorMessageRowTestHelpers::documentText(*view).count(QStringLiteral("本机消息")),
             1);
    view->clearSelection();
}

void AgentPanelSessionTest::completedPdfToolShowsPreviewCardAfterRestore() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(std::make_unique<PdfGeneratingModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    const QString session = controller.createSession(workspace.path());
    panel.openSession(session);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Create a PDF")));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().listPendingPermissions().empty(), 5000);
    const auto pending = controller.agent().listPendingPermissions();
    QVERIFY(controller.approvePermission(QString::fromStdString(pending.front().id)));
    controller.agent().waitIdle();
    QTRY_COMPARE_WITH_TIMEOUT(actualMediaRows(panel, QStringLiteral("messageFileButton")).size(), 1,
                              5000);
    QWidget* row = nullptr;
    QTRY_VERIFY((row = progressToolGroup(panel, QStringLiteral("generate_pdf"))));
    auto* card = row->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    int calls = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        for (const auto& part : message.parts)
            if (const auto* tool = std::get_if<MaiToolPart>(&part.body);
                tool && tool->tool == "generate_pdf")
                ++calls;
    QCOMPARE(calls, 1);
    QVERIFY(!card->isExpanded());
    for (const auto* fields : row->findChildren<QWidget*>(QStringLiteral("remoteAgentToolFields")))
        QVERIFY(!fields->isVisibleTo(&panel));
    const QString capturePath = qEnvironmentVariable("MAICHAT_AGENT_TOOL_CAPTURE");
    if (!capturePath.isEmpty()) QVERIFY(panel.grab().save(capturePath));
    card->disclosureButton()->click();
    QTRY_VERIFY(card->isExpanded());
    QVERIFY(QFile::exists(workspace.filePath(QStringLiteral("preview.pdf"))));
    panel.openSession(session);
    QTRY_COMPARE_WITH_TIMEOUT(actualMediaRows(panel, QStringLiteral("messageFileButton")).size(), 1,
                              5000);
}

void AgentPanelSessionTest::videoArtifactUsesCompactPlayBadge() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString firstPath = workspace.filePath(QStringLiteral("sample.mp4"));
    const QString secondPath = workspace.filePath(QStringLiteral("second.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_VIDEO_FIXTURE), firstPath));
    QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_VIDEO_FIXTURE), secondPath));
    // One real Host/Controller uses this owned authoritative backend. There is
    // no fake row, second store, old draft callback or test-built UI playlist.
    auto prepared = makeMaiMemoryStore();
    MaiSession sourceSession;
    sourceSession.id = "ses_owned_common_video_playlist";
    sourceSession.directory = workspace.path().toStdString();
    sourceSession.created = sourceSession.updated = 1000;
    prepared->putSession(sourceSession);
    MaiMessage source;
    source.id = "msg_owned_common_video_playlist";
    source.role = MaiRole::Assistant;
    source.created = source.completed = 1000;
    for (int index = 0; index < 2; ++index) {
        const QString relative =
            index == 0 ? QStringLiteral("sample.mp4") : QStringLiteral("second.mp4");
        MaiToolPart tool;
        tool.tool = "agent_send_media";
        tool.callId = "owned_video_call_" + std::to_string(index);
        tool.state = MaiToolState::Completed;
        tool.output =
            QJsonDocument(
                QJsonObject{{QStringLiteral("delivery"), QStringLiteral("current_ai_session")},
                            {QStringLiteral("type"), QStringLiteral("video")},
                            {QStringLiteral("path"), relative},
                            {QStringLiteral("mime_type"), QStringLiteral("video/mp4")}})
                .toJson(QJsonDocument::Compact)
                .toStdString();
        source.parts.push_back(
            {"prt_owned_common_video_" + std::to_string(index), std::move(tool), 1000 + index});
    }
    prepared->putMessage(sourceSession.id, source);
    RemoteIMApplication app(QStringLiteral("owned-common-video-account"),
                            std::make_unique<FakeRemoteIMClient>());
    MainWindow host(app);
    // Standalone SDK panel exercises the real host media binder without
    // requiring the desktop product to launch a second engine.
    AgentController controller(AgentController::ModelConfig{}, {}, std::move(prepared), {});
    AgentChatPanel local(controller);
    local.setConversationHostBinder([&host](auto* row, auto actions, auto prepare) {
        host.bindConversationHostActions(row, std::move(actions), std::move(prepare));
    });
    auto* panel = &local;
    panel->resize(1100, 850);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel));
    panel->openSession(QString::fromStdString(sourceSession.id));
    QTRY_COMPARE(panel->sessionId(), QString::fromStdString(sourceSession.id));
    QTRY_COMPARE_WITH_TIMEOUT(
        panel->findChildren<QPushButton*>(QStringLiteral("messageVideoButton")).size(), 2, 5000);
    auto* play = panel->findChildren<QPushButton*>(QStringLiteral("messageVideoButton")).first();
    QVERIFY(!play->icon().isNull());
    QVERIFY(play->width() > 48 && play->height() > 48);
    const QString capturePath = qEnvironmentVariable("MAICHAT_AGENT_VIDEO_CAPTURE");
    if (!capturePath.isEmpty()) QVERIFY(panel->grab().save(capturePath));
    const auto closePlayer = qScopeGuard([] {
        if (auto dialog = MaiFfplayVideoDialog::activeDialog()) dialog->close();
    });
    // This is the ordinary production HostBinder/private-preview entry, not a
    // capture callback that fabricates the playlist expected by the assertion.
    QTest::mouseClick(play, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(MaiFfplayVideoDialog::activeDialog(), 5000);
    auto player = MaiFfplayVideoDialog::activeDialog();
    QVERIFY(player && player->parentWidget() == &host);
    QTRY_VERIFY_WITH_TIMEOUT(player->isStarted(), 5000);
    auto* next = player->findChild<QPushButton*>(QStringLiteral("ffplayNextItemButton"));
    QVERIFY(next);
    // Two actual same-session source videos: next exists, a third does not,
    // and previous returns to the first. The fixture never calls setPlaylist.
    QVERIFY2(!next->isHidden() && next->isEnabled(),
             "The actual ordinary Host player lost the source session's two-video playlist");
    QVERIFY(player->navigateVideo(1));
    QVERIFY(!player->navigateVideo(1));
    QVERIFY(player->navigateVideo(-1));
    MaiMessage unchanged;
    QVERIFY(
        controller.agent().getMessage(sourceSession.id, source.id, unchanged));
    QCOMPARE(unchanged.parts.size(), std::size_t(2));
    for (std::size_t index = 0; index < source.parts.size(); ++index) {
        QCOMPARE(unchanged.parts[index].id, source.parts[index].id);
        QCOMPARE(std::get<MaiToolPart>(unchanged.parts[index].body).output,
                 std::get<MaiToolPart>(source.parts[index].body).output);
    }
}

void AgentPanelSessionTest::audioArtifactUsesCompactPlaybackCard() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_AUDIO_FIXTURE), workspace.filePath(QStringLiteral("sample.wav"))));
    AgentController controller(std::make_unique<AudioDeliveringModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(workspace.path());
    panel.openSession(session);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Show the audio")));
    controller.agent().waitIdle();
    QTRY_VERIFY_WITH_TIMEOUT(panel.findChild<QPushButton*>(QStringLiteral("agentMediaAudioPlay")) != nullptr, 5000);
    auto* play = panel.findChild<QPushButton*>(QStringLiteral("agentMediaAudioPlay"));
    QCOMPARE(play->size(), QSize(240, 58));
    QCOMPARE(play->accessibleName(), QStringLiteral("播放音频"));
    QVERIFY(panel.findChild<QLabel*>(QStringLiteral("agentMediaAudioDuration")) != nullptr);
    const QString capturePath = qEnvironmentVariable("MAICHAT_AGENT_AUDIO_CAPTURE");
    if (!capturePath.isEmpty()) QVERIFY(panel.grab().save(capturePath));
}

void AgentPanelSessionTest::inlineAudioPausesWhenSwitchingSessions() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    QVERIFY(writeInlineAudioFixture(workspace.filePath(QStringLiteral("sample.wav"))));
    AgentController controller(std::make_unique<AudioDeliveringModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString first = controller.createSession(workspace.path());
    panel.openSession(first);
    QVERIFY(controller.sendPrompt(first, QStringLiteral("Show the audio")));
    controller.agent().waitIdle();
    QTRY_VERIFY_WITH_TIMEOUT(panel.findChild<QPushButton*>(QStringLiteral("messageVoiceButton")),
                             5000);
    auto* play = panel.findChild<QPushButton*>(QStringLiteral("messageVoiceButton"));
    // Establish the real shared entity/button before testing the existing
    // in-process playback capability. Never click an OS-launch fallback.
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    ConversationMessageView* owner = nullptr;
    for (auto* row : CreatorMessageRowTestHelpers::rows(*view))
        if (row->findChild<QPushButton*>(QStringLiteral("messageVoiceButton")) == play) owner = row;
    QVERIFY(owner);
    QPointer<DesktopAudioPlayback> audio = panel.findChild<DesktopAudioPlayback*>();
    QVERIFY2(
        audio,
        "The concrete shared audio row must retain the real inline DesktopAudioPlayback backend");
    const auto durationText = [owner, play] {
        QString text = play->text();
        for (const auto* label : owner->findChildren<QLabel*>())
            text += QLatin1Char(' ') + label->text();
        return text;
    };
    QElapsedTimer resumeClock;
    resumeClock.start();
    const QPointer<ConversationMessageView> tracedOwner(owner);
    const QPointer<QPushButton> tracedButton(play);
    std::function<bool()> frozenOwnerLease = owner->actionLease();
    int readyEvents = 0;
    const auto traceResume = [&](const char* phase) {
        if (!audio || !tracedOwner || !tracedButton) {
            qInfo("owned_audio_resume phase=%s ms=%lld audio_alive=%d row_alive=%d button_alive=%d",
                  phase, resumeClock.elapsed(), audio ? 1 : 0, tracedOwner ? 1 : 0,
                  tracedButton ? 1 : 0);
            return;
        }
        qInfo(
            "owned_audio_resume phase=%s ms=%lld state=%d position=%lld duration=%lld "
            "remaining=%lld current_owner=%d frozen_owner=%d row_visible=%d "
            "button_enabled=%d button_visible=%d button_play=%d ready=%d selected_first=%d",
            phase, resumeClock.elapsed(), int(audio->state()), audio->positionUs(),
            audio->durationUs(), audio->durationUs() - audio->positionUs(),
            owner->actionLease()() ? 1 : 0, frozenOwnerLease && frozenOwnerLease() ? 1 : 0,
            owner->isVisibleTo(&panel) ? 1 : 0, play->isEnabled() ? 1 : 0,
            play->isVisibleTo(&panel) ? 1 : 0,
            play->accessibleName() == QStringLiteral("播放音频") ? 1 : 0, readyEvents,
            panel.sessionId() == first ? 1 : 0);
    };
    QObject observations;
    connect(audio.data(), &DesktopAudioPlayback::stateChanged, &observations,
            [&](DesktopAudioPlayback::State) { traceResume("state-change"); });
    connect(&panel, &AgentChatPanel::historyPageReady, &observations, [&](const QString&) {
        ++readyEvents;
        traceResume("page-ready");
    });
    QTRY_VERIFY_WITH_TIMEOUT(durationText().contains(QStringLiteral("0:05")), 3000);
    traceResume("before-initial-play");
    play->click();
    traceResume("after-initial-play");
    QTRY_VERIFY_WITH_TIMEOUT(audio && audio->state() == DesktopAudioPlayback::State::Playing &&
                                 audio->positionUs() > 100000,
                             3000);
    const QString second = controller.createSession(workspace.path());
    panel.openSession(second);
    QVERIFY(audio);
    QTRY_COMPARE_WITH_TIMEOUT(audio->state(), DesktopAudioPlayback::State::Paused, 1500);
    const qint64 pausedAt = audio->positionUs();
    traceResume("paused-on-other-page");
    QTest::qWait(150);
    QVERIFY(qAbs(audio->positionUs() - pausedAt) < 60000);
    panel.openSession(first);
    frozenOwnerLease = tracedOwner ? tracedOwner->actionLease() : std::function<bool()>{};
    traceResume("returned-before-manual-resume");
    QVERIFY(audio);
    QCOMPARE(audio->state(), DesktopAudioPlayback::State::Paused);
    QCOMPARE(panel.findChild<QPushButton*>(QStringLiteral("messageVoiceButton"))->accessibleName(),
             QStringLiteral("播放音频"));
    play->click();
    traceResume("after-manual-resume");
    QTRY_VERIFY_WITH_TIMEOUT(audio->state() == DesktopAudioPlayback::State::Playing &&
                                 audio->positionUs() > pausedAt + 50000,
                             2000);
    audio->stop();
}

void AgentPanelSessionTest::quotedMessageIsSentAndShownInTheComposer() {
    AgentController controller(std::make_unique<CapturingModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(800, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr && send != nullptr);
    editor->setPlainText(QStringLiteral("first"));
    send->click();
    controller.agent().waitIdle();
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QTRY_VERIFY_WITH_TIMEOUT(!CreatorMessageRowTestHelpers::ownerRows(panel).isEmpty(), 3000);
    auto* quote = CreatorMessageRowTestHelpers::ownerRows(panel).first();
    const QString quotedId = quote->property("sourceMessageId").toString();
    QVERIFY(!quotedId.isEmpty());
    QVERIFY(CreatorMessageRowTestHelpers::reply(*quote));
    auto* strip = panel.findChild<QWidget*>(QStringLiteral("agentQuoteStrip"));
    QTRY_VERIFY(strip != nullptr && strip->isVisible());
    const QString capturePath = qEnvironmentVariable("MAICHAT_AGENT_QUOTE_CAPTURE");
    if (!capturePath.isEmpty()) QVERIFY(panel.grab().save(capturePath));
    editor->setPlainText(QStringLiteral("second"));
    send->click();
    controller.agent().waitIdle();
    QTRY_VERIFY(!strip->isVisible());
    bool saved = false;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User)
            for (const MaiMessagePart& part : message.parts)
                if (const auto* quoted = std::get_if<MaiQuotePart>(&part.body))
                    saved |= QString::fromStdString(quoted->messageId) == quotedId;
    QVERIFY(saved);
}

void AgentPanelSessionTest::messageMenuReplyUsesExistingQuoteAndPreservesDraft() {
    AgentController controller(std::make_unique<CapturingModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(800, 650);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && send && view);
    editor->setPlainText(QStringLiteral("Owned original message"));
    send->click();
    controller.agent().waitIdle();
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QTRY_VERIFY(!CreatorMessageRowTestHelpers::ownerRows(panel).isEmpty());
    const auto* source = CreatorMessageRowTestHelpers::ownerRows(panel).first();
    const QString id = source->logicalMessageId();
    qInfo("owned_reply_source logical_nonempty=%d legacy_property_empty=%d part_nonempty=%d",
          id.isEmpty() ? 0 : 1, source->property("messageId").toString().isEmpty() ? 1 : 0,
          source->property("sourcePartId").toString().isEmpty() ? 0 : 1);
    QVERIFY(CreatorMessageRowTestHelpers::owner(panel, id));
    editor->setPlainText(QStringLiteral("Owned retained draft"));
    bool offered = false;
    bool captured = true;
    QTimer driver;
    driver.setSingleShot(true);
    connect(&driver, &QTimer::timeout, [&] {
        auto* popup = QApplication::activePopupWidget();
        if (!popup) return;
        for (auto* button : popup->findChildren<QToolButton*>()) {
            if (button->text() != QStringLiteral("回复")) continue;
            offered = true;
            captured = captureAgentFixture(*popup, QStringLiteral("reply-menu-local"));
            button->click();
            return;
        }
        popup->close();
    });
    driver.start(80);
    auto* sourceRow = CreatorMessageRowTestHelpers::owner(panel, id);
    auto* body = sourceRow->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    const QPoint point = body->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, body->mapToGlobal(point));
    QApplication::sendEvent(body, &event);
    QVERIFY(offered);
    QVERIFY(captured);
    auto* strip = panel.findChild<QWidget*>(QStringLiteral("agentQuoteStrip"));
    QTRY_VERIFY(strip && strip->isVisible());
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned retained draft"));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("reply-composer-local")));
    send->click();
    controller.agent().waitIdle();
    QTRY_VERIFY(!strip->isVisible());
    bool referenced = false;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User)
            for (const auto& part : message.parts)
                if (const auto* quote = std::get_if<MaiQuotePart>(&part.body))
                    referenced |= QString::fromStdString(quote->messageId) == id;
    QVERIFY(referenced);
}

void AgentPanelSessionTest::importedHistoryShowsPassiveOriginalTextAcrossRestore() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString referenced = workspace.filePath(QStringLiteral("metadata-only-reference.png"));
    const QString mentioned = workspace.filePath(QStringLiteral("historical-text-reference.png"));
    QImage image(2, 2, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(referenced));
    QVERIFY(image.save(mentioned));
    AgentController controller(std::make_unique<SilentModel>(), QString());
    MaiIMHistorySource source;
    source.profile = MaiIMHistoryProfile::Desktop;
    source.ownerUserId = "owned-history-owner";
    source.peerUserId = "owned-history-peer";
    source.provenance = "owner_only_legacy";
    source.coverage = "local_persisted";
    MaiIMHistoryRecord original;
    original.rowId = "owned-history-row";
    original.fromUserId = source.ownerUserId;
    original.toUserId = source.peerUserId;
    original.direction = MaiIMHistoryDirection::Outgoing;
    original.createdAtMillis = 123456789;
    original.kind = "text";
    original.text = std::string("Owned original message\nSecond line\n") +
                    R"(literal \n remains literal)" + "\n" + mentioned.toUtf8().toStdString();
    original.media.push_back({"image", "metadata-only-reference.png", "image/png",
                              referenced.toUtf8().toStdString(), {}, 4, 0, 2, 2, true, false});
    const auto formatted = maiFormatIMHistoryContextRecord(original, source);
    QVERIFY(formatted);
    const auto oldTitle = MaiSessionTitler{}.makeTitle(formatted.value().text);
    const QString session = controller.createSession(workspace.path(), QString::fromStdString(oldTitle));
    const auto begun = controller.agent().beginContextImport(
        {session.toStdString(), "im:" + std::string(64, 'a'), "owned-history-snapshot", "Owned history"});
    QVERIFY(begun);
    std::vector<MaiContextImportRecord> history{formatted.value()};
    for (int index = 1; index < 40; ++index) {
        auto extra = original;
        extra.rowId = "owned-extra-history-" + std::to_string(index);
        extra.text = "Owned older background message";
        extra.kind = "text";
        extra.media.clear();
        const auto record = maiFormatIMHistoryContextRecord(extra, source);
        QVERIFY(record);
        history.push_back(record.value());
    }
    QVERIFY(controller.agent().appendContextImport(begun.value().importId, 0, history));
    QVERIFY(controller.agent().commitContextImport(begun.value().importId));
    const auto stored = controller.agent().listMessages(session.toStdString());
    QCOMPARE(stored.size(), std::size_t(40));
    const QString id = QString::fromStdString(stored.front().id);
    const std::string modelEnvelope = stored.front().text();
    QVERIFY(modelEnvelope.find("Imported conversation context.") == 0);
    AgentChatPanel panel(controller);
    panel.resize(850, 650);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(view->contains(id));
    view->selectAll();
    const QString shown = CreatorMessageRowTestHelpers::documentText(*view);
    QVERIFY(shown.contains(QStringLiteral("Owned original message\nSecond line")));
    QVERIFY(shown.contains(QStringLiteral("literal \\n remains literal")));
    QVERIFY(!shown.contains(QStringLiteral("Imported conversation context.")));
    QVERIFY(!shown.contains(QStringLiteral("historical_record")));
    QVERIFY(!shown.contains(QStringLiteral("owner_user_id")));
    QVERIFY(!shown.contains(referenced));
    QVERIFY(panel.findChildren<QPushButton*>(QStringLiteral("agentTextMediaBubble")).isEmpty());
    for (auto* quote : CreatorMessageRowTestHelpers::ownerRows(panel))
        QVERIFY(quote->property("messageId").toString() != id);
    const QString other = controller.createSession(workspace.path());
    panel.openSession(other);
    panel.openSession(session);
    view->selectAll();
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(
        QStringLiteral("Imported conversation context.")));
    MaiMessage unchanged;
    QVERIFY(controller.agent().getMessage(session.toStdString(), stored.front().id, unchanged));
    QCOMPARE(unchanged.text(), modelEnvelope);
    QCOMPARE(unchanged.role, MaiRole::User);
    AgentSessionList sessions(controller);
    connect(&controller, &AgentController::sessionStructureChanged, &sessions, &AgentSessionList::refresh);
    sessions.refresh();
    auto* rows = sessions.findChild<QListWidget*>();
    QVERIFY(rows);
    const auto projected = [&] {
        for (int index = 0; index < rows->count(); ++index)
            if (rows->item(index)->data(Qt::UserRole).toString() == session)
                return rows->item(index)->text() == QStringLiteral("新对话");
        return false;
    };
    QTRY_VERIFY(projected());
    MaiSession unchangedSession;
    QVERIFY(controller.agent().getSession(session.toStdString(), unchangedSession));
    QCOMPARE(unchangedSession.title, oldTitle);
    view->verticalScrollBar()->setValue(0);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("imported-history-passive-display")));
    QVERIFY(controller.sendPrompt(session, QStringLiteral("First actual current request")));
    controller.agent().waitIdle();
    const auto liveTitle = [&] {
        for (int index = 0; index < rows->count(); ++index)
            if (rows->item(index)->data(Qt::UserRole).toString() == session)
                return rows->item(index)->text() == QStringLiteral("First actual current request");
        return false;
    };
    QTRY_VERIFY(liveTitle());
    QVERIFY(controller.agent().getSession(session.toStdString(), unchangedSession));
    QCOMPARE(unchangedSession.title, oldTitle);
}

void AgentPanelSessionTest::importedHistoryUnavailableNeverShowsInternalEnvelope() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString session = controller.createSession(QDir::currentPath());
    const auto begun = controller.agent().beginContextImport(
        {session.toStdString(), "im:" + std::string(64, 'b'), "owned-bad-history", "Owned history"});
    QVERIFY(begun);
    const std::string raw = "Imported conversation context. INTERNAL-BROKEN-RECORD";
    QVERIFY(controller.agent().appendContextImport(begun.value().importId, 0, {{"owned-invalid", raw, 1}}));
    QVERIFY(controller.agent().commitContextImport(begun.value().importId));
    AgentChatPanel panel(controller);
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    view->selectAll();
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(
        QStringLiteral("INTERNAL-BROKEN-RECORD")));
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(
        QStringLiteral("Imported conversation context.")));
    QVERIFY(!view->isEmpty());
    QVERIFY(CreatorMessageRowTestHelpers::ownerRows(panel).isEmpty());
}

void AgentPanelSessionTest::ordinaryHistoryLookalikeRemainsLiveUserText() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString session = controller.createSession(QDir::currentPath());
    const std::string raw = "Imported conversation context. {\"historical_record\":{\"text\":\"not an import\"}}";
    QVERIFY(controller.sendPrompt(session, QString::fromStdString(raw)));
    controller.agent().waitIdle();
    AgentChatPanel panel(controller);
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    view->selectAll();
    QVERIFY(CreatorMessageRowTestHelpers::documentText(*view).contains(
        QStringLiteral("Imported conversation context.")));
    QVERIFY(!CreatorMessageRowTestHelpers::ownerRows(panel).isEmpty());
}

void AgentPanelSessionTest::newSessionAvoidsFilesystemRoot() {
    struct RestoreCurrentDirectory {
        QString original = QDir::currentPath();
        ~RestoreCurrentDirectory() {
            QDir::setCurrent(original);
        }
    } restore;
    QVERIFY(QDir::setCurrent(QDir::rootPath()));

    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    panel.openSession(QString());
    const auto sessions = controller.agent().listSessions();
    QCOMPARE(sessions.size(), std::size_t(1));
    QVERIFY(QString::fromStdString(sessions.front().directory) != QDir::rootPath());
}

void AgentPanelSessionTest::newAgentOutputDoesNotInterruptReadingHistory() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* view = harness.view();
    auto publish = [&](const char* partId, const QString& text) {
        MaiEvent event;
        event.id = "evt_scroll_test";
        event.type = MaiEventType::MessagePartDelta;
        event.sessionId = harness.mine.toUtf8().constData();
        event.messageId = "msg_scroll_test";
        event.partId = partId;
        event.field = "text";
        event.delta = text.toUtf8().constData();
        harness.controller->agent().eventBus().publish(event);
        QTest::qWait(120);
    };
    publish("part_history", QStringLiteral("history line\n").repeated(250));
    auto* bar = view->verticalScrollBar();
    QVERIFY(bar->maximum() > 0);
    bar->setValue(qMax(0, bar->maximum() / 3));
    QVERIFY(!view->isAtBottom());
    const int position = bar->value();

    publish("part_new", QStringLiteral("A new answer arrived while reading history"));
    QCOMPARE(bar->value(), position);
    publish("part_new", QStringLiteral(" and it kept streaming"));
    QCOMPARE(bar->value(), position);
}

void AgentPanelSessionTest::switchingSessionsShowsLatestMessage() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    QVERIFY(harness.controller->sendPrompt(harness.mine, QStringLiteral("历史消息\n").repeated(250)));
    harness.controller->agent().waitIdle();
    harness.panel->openSession(harness.mine);
    auto* view = harness.view();
    QVERIFY(view != nullptr);
    auto* bar = view->verticalScrollBar();
    QTRY_VERIFY(bar->maximum() > 0);
    bar->setValue(0);
    QVERIFY(!view->isAtBottom());

    harness.panel->openSession(harness.other);
    harness.panel->openSession(harness.mine);
    QTRY_VERIFY(view->isAtBottom());
}

// 同一消息中的媒体提及按数量决定是否生成气泡；跨消息不合并数量，避免正文里的文件名变成错误附件。
void AgentPanelSessionTest::inlineMediaBubblesRespectMessageBoundary() {
    class ListingModel final : public MaiModelClient {
    public:
        MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            std::string prompt;
            for (auto it = request.messages.rbegin(); it != request.messages.rend(); ++it)
                if (it->role == MaiModelRole::User) {
                    prompt = it->content;
                    break;
                }
            const char* reply = prompt == "first"    ? "clip.mp4 voice.wav"
                                : prompt == "second" ? "third.mp4 fourth.mp4 fifth.mp4"
                                                     : "clip.mp4 voice.wav third.mp4 fourth.mp4 fifth.mp4";
            if (sink.onText) sink.onText(reply);
            return {};
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }
    };

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    for (const QString& name : {QStringLiteral("clip.mp4"), QStringLiteral("voice.wav"), QStringLiteral("third.mp4"),
                                QStringLiteral("fourth.mp4"), QStringLiteral("fifth.mp4")}) {
        QFile file(directory.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("test", 4) == 4);
    }
    AgentController controller(std::make_unique<ListingModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QString openedVideo;
    QStringList videoPlaylist;
    panel.setOpenVideoCallback([&](const QString& path, const QStringList& paths) {
        openedVideo = path;
        videoPlaylist = paths;
    });
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("first")));
    controller.agent().waitIdle();
    QTRY_COMPARE(panel.findChildren<QPushButton*>(QStringLiteral("agentTextMediaBubble")).size(), 2);
    for (QPushButton* bubble : panel.findChildren<QPushButton*>(QStringLiteral("agentTextMediaBubble"))) {
        if (bubble->text().contains(QStringLiteral("clip.mp4"))) QTest::mouseClick(bubble, Qt::LeftButton);
    }
    // 回调返回解析过符号链接的路径；/var 与 /private/var 仍必须指向同一个已创建文件。
    QCOMPARE(QFileInfo(openedVideo).canonicalFilePath(),
             QFileInfo(directory.filePath(QStringLiteral("clip.mp4"))).canonicalFilePath());
    QVERIFY(videoPlaylist.contains(openedVideo));
    QVERIFY(controller.sendPrompt(session, QStringLiteral("second")));
    controller.agent().waitIdle();
    QTRY_COMPARE(panel.findChildren<QPushButton*>(QStringLiteral("agentTextMediaBubble")).size(), 5);

    const QString listing = controller.createSession(directory.path());
    panel.openSession(listing);
    QVERIFY(controller.sendPrompt(listing, QStringLiteral("listing")));
    controller.agent().waitIdle();
    // Retained pages keep their media controls alive. Only controls belonging
    // to the selected page may be visible over this five-file text listing.
    const auto noVisibleMediaBubble = [&panel] {
        for (QPushButton* bubble : panel.findChildren<QPushButton*>(QStringLiteral("agentTextMediaBubble")))
            if (bubble->isVisible()) return false;
        return true;
    };
    QTRY_VERIFY(noVisibleMediaBubble());
}

void AgentPanelSessionTest::answerFromAnotherSessionDoesNotLeakIn() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    MarkdownView* view = harness.view();
    QVERIFY(view != nullptr);
    const int before = view->itemCount();

    harness.publishFromOther(MaiEventType::MessagePartDelta, QStringLiteral("这是子 Agent 说的话"));

    // 一条都不该多出来。多出来的话用户会以为 AI 自己说了些没问过的东西。
    QCOMPARE(view->itemCount(), before);
    view->selectAll();
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(
        QStringLiteral("子 Agent 说的话")));
}

void AgentPanelSessionTest::actionPanelMatchesMobileModelAndPolicyFlow() {
    Harness harness;
    QVERIFY(harness.controller->setModel(harness.mine, QStringLiteral("deepseek-flash")));
    harness.panel->setModelLabel(QStringLiteral("deepseek-flash"));
    harness.panel->setReasoningEffortLabel(QStringLiteral("high"));
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    QPushButton* chip = harness.panel->findChild<QPushButton*>(QStringLiteral("agentModelChip"));
    QPushButton* policy = harness.panel->findChild<QPushButton*>(QStringLiteral("agentApprovalPolicy"));
    QPushButton* more = harness.panel->findChild<QPushButton*>(QStringLiteral("agentMoreActions"));
    auto* title = harness.panel->findChild<QLabel*>(QStringLiteral("agentHeaderTitle"));
    QVERIFY(chip != nullptr);
    QVERIFY(policy && more);
    QVERIFY(!title);
    QVERIFY(!chip->isVisible());
    QVERIFY(!policy->isVisible());
    QTest::mouseClick(more, Qt::LeftButton);
    auto* actions = harness.panel->findChild<QWidget*>(QStringLiteral("agentActionPanel"));
    QVERIFY(actions && actions->isVisible());
    auto* modelSection = actions->findChild<QPushButton*>(QStringLiteral("agentEffortSection"));
    QVERIFY(modelSection);
    QLabel* selectedValue = nullptr;
    for (QLabel* label : modelSection->findChildren<QLabel*>()) {
        if (label->text() == QStringLiteral("高")) selectedValue = label;
    }
    QVERIFY(selectedValue);
    const QPoint valueCenter = selectedValue->mapTo(actions, selectedValue->rect().center());
    const QString hoverCapture = qEnvironmentVariable("MAICHAT_AGENT_UI_HOVER_CAPTURE");
    if (!hoverCapture.isEmpty()) QVERIFY(actions->grab().save(hoverCapture));
    // The remote macOS runner cannot put its system cursor inside the popup.
    // Check the composited row instead of sampling the transparent child button.
    const QImage actionImage = actions->grab().toImage();
    QVERIFY(actionImage.rect().contains(valueCenter));
    QCOMPARE(actionImage.pixelColor(valueCenter).alpha(), 255);
    QTest::mouseClick(modelSection, Qt::LeftButton);
    const QString capturePath = qEnvironmentVariable("MAICHAT_AGENT_UI_CAPTURE");
    if (!capturePath.isEmpty()) {
        QVERIFY(harness.panel->grab().save(capturePath));
        QVERIFY(actions->grab().save(capturePath + QStringLiteral(".popup.png")));
    }
    auto* option = actions->findChild<QPushButton*>(QStringLiteral("agentEffortOption-max"));
    QVERIFY(option && option->isVisible());
    auto* selectedOption = actions->findChild<QPushButton*>(QStringLiteral("agentEffortOption-high"));
    QVERIFY(selectedOption && selectedOption->isChecked());
    QSignalSpy selected(harness.panel.get(), &AgentChatPanel::reasoningEffortChangeRequested);
    QTest::mouseClick(option, Qt::LeftButton);
    QCOMPARE(selected.count(), 1);
    QCOMPARE(selected.first().first().toString(), QStringLiteral("max"));
    MaiSession session;
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.model), QStringLiteral("deepseek-flash"));
    QVERIFY(harness.panel->applySelectedModel(QStringLiteral("glm-5.3-flash")));
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.model), QStringLiteral("glm-5.3-flash"));
}

void AgentPanelSessionTest::mainModelChoicesStaySeparateFromReasoningEffort() {
    Harness harness;
    QVERIFY(harness.controller->setModel(harness.mine, QStringLiteral("deepseek-flash")));
    harness.panel->setModelLabel(QStringLiteral("deepseek-flash"));
    harness.panel->setReasoningEffortLabel(QStringLiteral("high"));
    connect(
        harness.panel.get(), &AgentChatPanel::modelChangeRequested, harness.panel.get(),
        [&harness](const QString& model) { QVERIFY(harness.panel->applySelectedModel(model)); });
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* more = harness.panel->findChild<QPushButton*>(QStringLiteral("agentMoreActions"));
    QVERIFY(more);
    QTest::mouseClick(more, Qt::LeftButton);
    auto* actions = harness.panel->findChild<QWidget*>(QStringLiteral("agentActionPanel"));
    QVERIFY(actions && actions->isVisible());
    auto* models = actions->findChild<QPushButton*>(QStringLiteral("agentModelSection"));
    auto* effort = actions->findChild<QPushButton*>(QStringLiteral("agentEffortSection"));
    QVERIFY2(models, "The main-model row must be available alongside reasoning effort.");
    QVERIFY(effort);
    QTest::mouseClick(effort, Qt::LeftButton);
    auto* high = actions->findChild<QPushButton*>(QStringLiteral("agentEffortOption-high"));
    QTRY_VERIFY(high && high->isVisible() && high->isChecked());
    QTest::mouseClick(models, Qt::LeftButton);
    QVERIFY(!high->isVisible());
    const QStringList ids{QStringLiteral("glm-5.4"),
                          QStringLiteral("glm-5.3-flash"),
                          QStringLiteral("deepseek-flash"),
                          QStringLiteral("deepseek-v4-pro"),
                          QStringLiteral("gpt-6.2-astra"),
                          QStringLiteral("gpt-6.2-sol"), QStringLiteral("gpt-6.1-sol")};
    QVERIFY(!actions->findChild<QPushButton*>(QStringLiteral("agentModelOption-anthropic/claude-fable-5.2")));
    QVERIFY(!actions->findChild<QPushButton*>(QStringLiteral("agentModelOption-anthropic/claude-opus-5.5")));
    for (const QString& id : ids) {
        auto* option = actions->findChild<QPushButton*>(QStringLiteral("agentModelOption-") + id);
        QVERIFY2(option && option->isVisible(), qPrintable(id));
        QCOMPARE(option->isChecked(), id == QStringLiteral("deepseek-flash"));
    }
    const QString capture = qEnvironmentVariable("MAICHAT_SESSION_MODEL_CAPTURE");
    if (!capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(actions->grab().save(capture));
    }
    QVERIFY(captureAgentFixture(*actions, QStringLiteral("openai-sol-model-choices")));
    QSignalSpy modelChanged(harness.panel.get(), &AgentChatPanel::modelChangeRequested);
    QSignalSpy effortChanged(harness.panel.get(), &AgentChatPanel::reasoningEffortChangeRequested);
    auto* pro = actions->findChild<QPushButton*>(QStringLiteral("agentModelOption-gpt-6.2-astra"));
    QTest::mouseClick(pro, Qt::LeftButton);
    QCOMPARE(modelChanged.count(), 1);
    QCOMPARE(modelChanged.first().first().toString(), QStringLiteral("gpt-6.2-astra"));
    QCOMPARE(effortChanged.count(), 0);
    QVERIFY(!actions->isVisible());
    MaiSession session;
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.model), QStringLiteral("gpt-6.2-astra"));
    auto* value = actions->findChild<QLabel*>(QStringLiteral("agentModelValue"));
    QVERIFY(value);
    QTRY_COMPARE(value->text(), QStringLiteral("GPT-6.2 Astra"));
    QTest::mouseClick(more, Qt::LeftButton);
    auto* sol62 = actions->findChild<QPushButton*>(QStringLiteral("agentModelOption-gpt-6.2-sol"));
    QVERIFY(sol62);
    if (!sol62->isVisible()) QTest::mouseClick(models, Qt::LeftButton);
    QVERIFY(sol62->isVisible());
    QTest::mouseClick(sol62, Qt::LeftButton);
    QCOMPARE(modelChanged.count(), 2);
    QCOMPARE(modelChanged.last().first().toString(), QStringLiteral("gpt-6.2-sol"));
    QCOMPARE(effortChanged.count(), 0);
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.model), QStringLiteral("gpt-6.2-sol"));
    QTest::mouseClick(more, Qt::LeftButton);
    auto* sol = actions->findChild<QPushButton*>(QStringLiteral("agentModelOption-gpt-6.1-sol"));
    QVERIFY(sol);
    if (!sol->isVisible()) QTest::mouseClick(models, Qt::LeftButton);
    QVERIFY(sol->isVisible());
    QCOMPARE(sol->text(), QStringLiteral("GPT-6.1 Sol"));
    QTest::mouseClick(sol, Qt::LeftButton);
    QCOMPARE(modelChanged.count(), 3);
    QCOMPARE(modelChanged.last().first().toString(), QStringLiteral("gpt-6.1-sol"));
    QCOMPARE(effortChanged.count(), 0);
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.model), QStringLiteral("gpt-6.1-sol"));
    QTRY_COMPARE(value->text(), QStringLiteral("GPT-6.1 Sol"));
}

void AgentPanelSessionTest::mainModelEffortOptionsFollowTheSelectedModel_data() {
    QTest::addColumn<QString>("model");
    QTest::newRow("astra") << QStringLiteral("gpt-6.2-astra");
    QTest::newRow("openai-sol") << QStringLiteral("gpt-6.1-sol");
}

void AgentPanelSessionTest::mainModelEffortOptionsFollowTheSelectedModel() {
    QFETCH(QString, model);
    Harness harness;
    QVERIFY(harness.controller->setSessionModelConfiguration(harness.mine, model, QStringLiteral("medium")));
    harness.panel->openSession(harness.mine);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    // Session history and its model metadata reach the panel asynchronously.
    auto* selected = harness.panel->findChild<QPushButton*>(QStringLiteral("agentModelOption-") + model);
    QTRY_VERIFY(selected && selected->isChecked());
    if (model == QStringLiteral("gpt-6.1-sol")) {
        auto* value = harness.panel->findChild<QLabel*>(QStringLiteral("agentModelValue"));
        auto* option = harness.panel->findChild<QPushButton*>(QStringLiteral("agentModelOption-gpt-6.1-sol"));
        QVERIFY(value && option);
        QTRY_COMPARE(value->text(), QStringLiteral("GPT-6.1 Sol"));
        QCOMPARE(option->text(), QStringLiteral("GPT-6.1 Sol"));
        QVERIFY(option->isChecked());
    }
    auto* more = harness.panel->findChild<QPushButton*>(QStringLiteral("agentMoreActions"));
    QVERIFY(more);
    QTest::mouseClick(more, Qt::LeftButton);
    auto* actions = harness.panel->findChild<QWidget*>(QStringLiteral("agentActionPanel"));
    auto* section = harness.panel->findChild<QPushButton*>(QStringLiteral("agentEffortSection"));
    QVERIFY(actions && actions->isVisible() && section);
    QTest::mouseClick(section, Qt::LeftButton);
    const QList<QPair<QString, QString>> efforts{{QStringLiteral("low"), QStringLiteral("低")},
                                                 {QStringLiteral("medium"), QStringLiteral("中")},
                                                 {QStringLiteral("high"), QStringLiteral("高")},
                                                 {QStringLiteral("xhigh"), QStringLiteral("超高")},
                                                 {QStringLiteral("max"), QStringLiteral("最高")}};
    for (const auto& effort : efforts) {
        auto* option = actions->findChild<QPushButton*>(QStringLiteral("agentEffortOption-") + effort.first);
        QVERIFY2(option && option->isVisible(), qPrintable(effort.first));
        QCOMPARE(option->text(), effort.second);
        QCOMPARE(option->isChecked(), effort.first == QStringLiteral("medium"));
    }
    QTRY_COMPARE(section->accessibleName(), QStringLiteral("思考强度：中"));
    if (model == QStringLiteral("gpt-6.1-sol"))
        QVERIFY(captureAgentFixture(*actions, QStringLiteral("openai-sol-five-efforts")));
    QVERIFY(harness.controller->setSessionModelConfiguration(harness.mine, model, QStringLiteral("xhigh")));
    harness.panel->refreshModelConfiguration();
    QTRY_COMPARE(section->accessibleName(), QStringLiteral("思考强度：超高"));
    QVERIFY(harness.panel->applySelectedModel(QStringLiteral("deepseek-flash")));
    auto* high = actions->findChild<QPushButton*>(QStringLiteral("agentEffortOption-high"));
    QTRY_VERIFY(high && high->isVisible() && high->isChecked());
    QTRY_COMPARE(section->accessibleName(), QStringLiteral("思考强度：高"));
    for (const auto& effort : {QStringLiteral("medium"), QStringLiteral("xhigh")}) {
        auto* option = actions->findChild<QPushButton*>(QStringLiteral("agentEffortOption-") + effort);
        QVERIFY(!option || !option->isVisible());
    }
}

void AgentPanelSessionTest::mainModelValueFollowsTheSelectedSession() {
    Harness harness;
    QVERIFY(harness.controller->setModel(harness.mine, QStringLiteral("glm-5.3-flash")));
    QVERIFY(harness.controller->setModel(harness.other, QStringLiteral("deepseek-v4-pro")));
    harness.panel->openSession(harness.mine);
    auto* value = harness.panel->findChild<QLabel*>(QStringLiteral("agentModelValue"));
    QVERIFY2(value, "The main-model value must be projected from the selected session.");
    QTRY_COMPARE(value->text(), QStringLiteral("glm-5.3-flash"));
    harness.panel->openSession(harness.other);
    QTRY_COMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    harness.panel->openSession(harness.mine);
    QTRY_COMPARE(value->text(), QStringLiteral("glm-5.3-flash"));

    // An explicit future-session default must not copy the just-selected page.
    QVERIFY(harness.controller->setDefaultModel(QStringLiteral("deepseek-flash")));
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    harness.panel->openNewSessionInDirectory(workspace.path());
    QVERIFY(harness.panel->sessionId() != harness.mine &&
            harness.panel->sessionId() != harness.other);
    QTRY_COMPARE(value->text(), QStringLiteral("deepseek-flash"));
    MaiSession first, other;
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), first));
    QVERIFY(harness.controller->agent().getSession(harness.other.toStdString(), other));
    QCOMPARE(QString::fromStdString(first.model), QStringLiteral("glm-5.3-flash"));
    QCOMPARE(QString::fromStdString(other.model), QStringLiteral("deepseek-v4-pro"));
}

void AgentPanelSessionTest::firstModelSelectionPreservesTheBlankPageDraft() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    panel.setDefaultWorkspaceDirectory(workspace.path());
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    QVERIFY(panel.sessionId().isEmpty());
    const QString draft = QStringLiteral("Unsent first-page draft before selecting a model");
    editor->setPlainText(draft);
    QVERIFY(panel.applySelectedModel(QStringLiteral("glm-5.3-flash")));
    QVERIFY(!panel.sessionId().isEmpty());
    QCOMPARE(editor->toPlainText(), draft);
    MaiSession session;
    QVERIFY(controller.agent().getSession(panel.sessionId().toStdString(), session));
    QCOMPARE(QString::fromStdString(session.model), QStringLiteral("glm-5.3-flash"));
}

void AgentPanelSessionTest::failedTurnNoticeSurvivesColdReplay_data() {
    QTest::addColumn<int>("errorCode");
    QTest::addColumn<bool>("reopenStore");
    QTest::addColumn<bool>("emptyMessage");
    for (const auto code : {MaiErrorCode::Network, MaiErrorCode::RateLimited, MaiErrorCode::Protocol}) {
        for (const bool reopen : {false, true}) {
            const auto name = QByteArray(code == MaiErrorCode::Network ? "network"
                                         : code == MaiErrorCode::RateLimited ? "quota" : "protocol") +
                              (reopen ? "-store-reopen" : "-panel-rebuild");
            QTest::newRow(name.constData()) << int(code) << reopen << false;
        }
    }
    QTest::newRow("empty-quota-panel-rebuild") << int(MaiErrorCode::RateLimited) << false << true;
    QTest::newRow("empty-quota-store-reopen") << int(MaiErrorCode::RateLimited) << true << true;
}

void AgentPanelSessionTest::failedTurnNoticeSurvivesColdReplay() {
    QFETCH(int, errorCode);
    QFETCH(bool, reopenStore);
    QFETCH(bool, emptyMessage);
    const auto expected = emptyMessage ? QStringLiteral("请求失败")
                                       : QStringLiteral("OWNED_PROVIDER_QUOTA_REFUSAL");
    class RefusedModel final : public MaiModelClient {
    public:
        RefusedModel(MaiErrorCode value, bool empty) : code(value), emptyMessage(empty) {}
        std::atomic<int> calls{0};
        MaiErrorCode code;
        bool emptyMessage;
        MaiError stream(const MaiModelRequest&, const MaiStreamSink&,
                        const std::atomic<bool>&) override {
            ++calls;
            return {code, emptyMessage ? "" : "OWNED_PROVIDER_QUOTA_REFUSAL"};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto database = reopenStore ? directory.filePath(QStringLiteral("owned.sqlite")) : QString();
    auto model = std::make_unique<RefusedModel>(MaiErrorCode(errorCode), emptyMessage);
    auto* observed = model.get();
    auto controller = std::make_unique<AgentController>(std::move(model), database);
    QVERIFY2(controller->openError().isEmpty(), qPrintable(controller->openError()));
    QVERIFY(controller->setDefaultModel(QStringLiteral("gpt-6.1-sol")));
    const auto session = controller->createSession(directory.path(), QStringLiteral("Owned failed turn"));
    const auto other = controller->createSession(directory.path(), QStringLiteral("Owned other session"));
    auto panel = std::make_unique<AgentChatPanel>(*controller);
    panel->resize(760, 540);
    panel->show();
    panel->openSession(session);
    QSignalSpy failed(controller.get(), &AgentController::turnFailed);
    QSignalSpy idle(controller.get(), &AgentController::turnFinished);
    QString liveSnapshot;
    connect(controller.get(), &AgentController::turnFailed, panel.get(),
            [&](const QString& failedSession, const QString&) {
                if (failedSession == session)
                    liveSnapshot = selectedDocumentText(*panel->findChild<MarkdownView*>());
            });
    QVERIFY(controller->sendPrompt(session, QStringLiteral("Owned quota fixture only.")));
    QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
    QCOMPARE(liveSnapshot.count(expected), 1);
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller->agent().isBusy(session.toStdString()), 5000);
    QCOMPARE(observed->calls.load(), 1);
    QCOMPARE(selectedDocumentText(*panel->findChild<MarkdownView*>()).count(
                 expected), 1);
    // A new QWidget must use the recorded outcome, not the old transient page.
    panel.reset();
    if (reopenStore) {
        controller.reset();
        auto replacement = std::make_unique<RefusedModel>(MaiErrorCode(errorCode), emptyMessage);
        observed = replacement.get();
        controller = std::make_unique<AgentController>(std::move(replacement), database);
        QVERIFY2(controller->openError().isEmpty(), qPrintable(controller->openError()));
    }
    panel = std::make_unique<AgentChatPanel>(*controller);
    panel->resize(760, 540);
    panel->show();
    panel->openSession(session);
    auto* view = panel->findChild<MarkdownView*>();
    QVERIFY(view);
    QCOMPARE(selectedDocumentText(*view).count(expected), 1);
    panel->openSession(session);
    QCOMPARE(selectedDocumentText(*view).count(expected), 1);
    panel->openSession(other);
    QVERIFY(!selectedDocumentText(*view).contains(expected));
    panel->openSession(session);
    QCOMPARE(selectedDocumentText(*view).count(expected), 1);
    QCOMPARE(observed->calls.load(), reopenStore ? 0 : 1);
    QVERIFY(captureAgentFixture(*panel, QStringLiteral("restored-quota-error")));
}

void AgentPanelSessionTest::previousFailureIsClearedByNewTurn_data() {
    QTest::addColumn<bool>("cancelSecond");
    QTest::newRow("successful-next-turn") << false;
    QTest::newRow("interrupted-next-turn") << true;
}

void AgentPanelSessionTest::previousFailureIsClearedByNewTurn() {
    QFETCH(bool, cancelSecond);
    struct State {
        std::atomic<int> calls{0};
        std::atomic<bool> release{false};
    };
    class RecoveringModel final : public MaiModelClient {
    public:
        explicit RecoveringModel(std::shared_ptr<State> value) : state(std::move(value)) {}
        std::shared_ptr<State> state;
        MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink,
                        const std::atomic<bool>& cancel) override {
            if (++state->calls == 1) return {MaiErrorCode::RateLimited, "OWNED_PREVIOUS_QUOTA_ERROR"};
            while (!state->release && !cancel) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (cancel) return {MaiErrorCode::Canceled, "Owned second turn canceled."};
            if (sink.onText) sink.onText("Owned recovery completed.");
            return {};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto state = std::make_shared<State>();
    AgentController controller(std::make_unique<RecoveringModel>(state), QString());
    QVERIFY(controller.setDefaultModel(QStringLiteral("gpt-6.1-sol")));
    const auto session = controller.createSession(directory.path(), QStringLiteral("Owned recovery"));
    AgentChatPanel panel(controller);
    panel.resize(760, 540);
    panel.show();
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy failed(&controller, &AgentController::turnFailed);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Owned initial rejection.")));
    QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QTRY_VERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_PREVIOUS_QUOTA_ERROR")));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY(stop && stop->isHidden());
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Owned subsequent request.")));
    QTRY_COMPARE_WITH_TIMEOUT(state->calls.load(), 2, 5000);
    QTRY_VERIFY(!stop->isHidden());
    QTRY_VERIFY(!selectedDocumentText(*view).contains(QStringLiteral("OWNED_PREVIOUS_QUOTA_ERROR")));
    AgentChatPanel fresh(controller);
    fresh.openSession(session);
    auto* freshView = fresh.findChild<MarkdownView*>();
    QVERIFY(freshView);
    QVERIFY(!selectedDocumentText(*freshView).contains(QStringLiteral("OWNED_PREVIOUS_QUOTA_ERROR")));
    // Exercise the actual UI event boundary while the latest stored outcome is
    // still Running. A live error cannot wait for finishOutcome persistence.
    MaiEvent early;
    early.type = MaiEventType::SessionError;
    early.sessionId = session.toStdString();
    early.turnId = controller.agent().activeTurnId(early.sessionId);
    early.detail = "OWNED_LIVE_ERROR_BEFORE_OUTCOME";
    QVERIFY(QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection,
                                      Q_ARG(MaiEvent, early)));
    // The panel projects this event after its worker read, while the second turn
    // is still blocked above. It must not need a later finish event to recover.
    QTRY_VERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_LIVE_ERROR_BEFORE_OUTCOME")));
    if (cancelSecond) QVERIFY(controller.interrupt(session));
    else state->release = true;
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    const auto outcome = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(outcome);
    QCOMPARE(outcome.value().status, cancelSecond ? MaiTurnStatus::Interrupted : MaiTurnStatus::Completed);
    panel.openSession(session);
    fresh.openSession(session);
    for (auto* target : {view, freshView}) {
        const auto rendered = selectedDocumentText(*target);
        QVERIFY(!rendered.contains(QStringLiteral("OWNED_PREVIOUS_QUOTA_ERROR")));
        QVERIFY(!rendered.contains(QStringLiteral("OWNED_LIVE_ERROR_BEFORE_OUTCOME")));
    }
    QCOMPARE(state->calls.load(), 2);
}

void AgentPanelSessionTest::newInputDismissesOnlyItsFailure_data() {
    QTest::addColumn<QString>("inputMode");
    QTest::newRow("typing") << QStringLiteral("typing");
    QTest::newRow("mime-text") << QStringLiteral("mime");
    QTest::newRow("mime-remote-url") << QStringLiteral("url");
    QTest::newRow("mime-null-image") << QStringLiteral("null-image");
    QTest::newRow("ime-commit") << QStringLiteral("ime");
}

void AgentPanelSessionTest::newInputDismissesOnlyItsFailure() {
    QFETCH(QString, inputMode);
    class RefusedModel final : public MaiModelClient {
    public:
        std::atomic<int> calls{0};
        MaiError stream(const MaiModelRequest&, const MaiStreamSink&,
                        const std::atomic<bool>&) override {
            ++calls;
            return {MaiErrorCode::Protocol, "OWNED_DISMISSIBLE_FAILURE"};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto model = std::make_unique<RefusedModel>();
    auto* observed = model.get();
    AgentController controller(std::move(model), QString());
    const auto session = controller.createSession(directory.path(), QStringLiteral("Owned first session"));
    const auto other = controller.createSession(directory.path(), QStringLiteral("Owned second session"));
    AgentChatPanel panel(controller);
    panel.resize(760, 540);
    panel.show();
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(view && editor);
    QSignalSpy idle(&controller, &AgentController::turnFinished);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Owned initial rejection.")));
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 1, 5000);
    const auto firstOutcome = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(firstOutcome && firstOutcome.value().status == MaiTurnStatus::Failed);
    const auto visible = [&] { return selectedDocumentText(*view).contains(QStringLiteral("OWNED_DISMISSIBLE_FAILURE")); };
    QVERIFY(visible());
    // Programmatic document changes and formatting are not a new user input.
    editor->setPlainText(QStringLiteral("Owned programmatic draft"));
    QTextCursor cursor = editor->textCursor();
    cursor.select(QTextCursor::Document);
    QTextCharFormat format;
    format.setFontWeight(QFont::Bold);
    cursor.mergeCharFormat(format);
    QVERIFY(visible());
    editor->selectAll();
    QTest::keyClick(editor, Qt::Key_Backspace);
    QVERIFY(editor->document()->isEmpty());
    QVERIFY(visible());
    QInputMethodEvent preedit(QStringLiteral("owned"), {});
    QApplication::sendEvent(editor, &preedit);
    QVERIFY(visible());
    QInputMethodEvent clearPreedit;
    QApplication::sendEvent(editor, &clearPreedit);
    const auto draft = inputMode == QStringLiteral("url")
                           ? QStringLiteral("https://example.invalid/owned-input")
                           : QStringLiteral("Owned next input");
    if (inputMode == QStringLiteral("typing")) QTest::keyClicks(editor, draft);
    else if (inputMode == QStringLiteral("mime") || inputMode == QStringLiteral("url") ||
             inputMode == QStringLiteral("null-image")) {
        QMimeData mime;
        mime.setText(draft);
        if (inputMode == QStringLiteral("url")) mime.setUrls({QUrl(draft)});
        if (inputMode == QStringLiteral("null-image")) mime.setImageData(QImage());
        dropOwnedComposerMime(*editor, mime);
    } else {
        QInputMethodEvent commit;
        commit.setCommitString(draft);
        QApplication::sendEvent(editor, &commit);
    }
    QCOMPARE(editor->toPlainText(), draft);
    QVERIFY(!visible());
    QCOMPARE(observed->calls.load(), 1); // Editing does not submit or retry.
    panel.openSession(session);
    QVERIFY(!visible());
    QVERIFY(controller.sendPrompt(other, QStringLiteral("Owned independent rejection.")));
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 2, 5000);
    QVERIFY(!visible());
    panel.openSession(other);
    QVERIFY(visible());
    panel.openSession(session);
    QCOMPARE(editor->toPlainText(), draft);
    QVERIFY(!visible());
    const auto unchanged = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(unchanged);
    QCOMPARE(unchanged.value().turnId, firstOutcome.value().turnId);
    QCOMPARE(unchanged.value().status, MaiTurnStatus::Failed);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("failure-dismissed-by-input")));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(send);
    send->click();
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 3, 5000);
    QVERIFY(visible()); // A later failed turn must be shown again.
    QCOMPARE(selectedDocumentText(*view).count(QStringLiteral("OWNED_DISMISSIBLE_FAILURE")), 1);
    const auto latest = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(latest && latest.value().turnId != firstOutcome.value().turnId);
    QCOMPARE(observed->calls.load(), 3);
}

void AgentPanelSessionTest::restoringDraftDoesNotDismissFailure_data() {
    QTest::addColumn<bool>("evictPage");
    QTest::newRow("warm-draft-restore") << false;
    QTest::newRow("evicted-page-draft-restore") << true;
}

void AgentPanelSessionTest::restoringDraftDoesNotDismissFailure() {
    QFETCH(bool, evictPage);
    class RefusedModel final : public MaiModelClient {
    public:
        MaiError stream(const MaiModelRequest&, const MaiStreamSink&,
                        const std::atomic<bool>&) override {
            return {MaiErrorCode::Protocol, "OWNED_UNDISMISSED_FAILURE"};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AgentController controller(std::make_unique<RefusedModel>(), QString());
    const auto session = controller.createSession(directory.path());
    AgentChatPanel panel(controller);
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && view);
    const auto draft = QStringLiteral("Owned draft written before the failure");
    editor->setPlainText(draft);
    QSignalSpy idle(&controller, &AgentController::turnFinished);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Owned request outside composer.")));
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 1, 5000);
    for (int index = 0; index < (evictPage ? 20 : 1); ++index)
        panel.openSession(controller.createSession(directory.path()));
    panel.openSession(session);
    QCOMPARE(editor->toPlainText(), draft);
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_UNDISMISSED_FAILURE")));
    // The completion of old asynchronous document work is not new typing.
    QTimer::singleShot(0, editor, [editor] { editor->insertPlainText(QStringLiteral(" old import completion")); });
    QTest::qWait(30);
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_UNDISMISSED_FAILURE")));
    // Invalid image data can force the plain-text branch. Empty plain text
    // still wins over Markdown, so this combination inserts no new text.
    const auto beforeMixed = editor->toPlainText();
    QMimeData mixed;
    mixed.setText(QString());
    mixed.setData("text/markdown", "OWNED_IGNORED_MARKDOWN");
    mixed.setImageData(QImage());
    dropOwnedComposerMime(*editor, mixed);
    QCOMPARE(editor->toPlainText(), beforeMixed);
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_UNDISMISSED_FAILURE")));
    QImage image(8, 8, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QMimeData validImage;
    validImage.setText(QStringLiteral("Ignored caption for a valid image payload"));
    validImage.setImageData(image);
    dropOwnedComposerMime(*editor, validImage);
    QTRY_VERIFY_WITH_TIMEOUT(editor->toPlainText().contains(QChar(0xFFFC)), 5000);
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_UNDISMISSED_FAILURE")));
    const auto filePath = directory.filePath(QStringLiteral("owned-file-reference.txt"));
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("Owned file reference only."), qint64(26));
    file.close();
    QMimeData localFile;
    localFile.setUrls({QUrl::fromLocalFile(filePath)});
    dropOwnedComposerMime(*editor, localFile);
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_UNDISMISSED_FAILURE")));
}

void AgentPanelSessionTest::inputDismissalBeforeOutcomeCommitSurvivesIdle() {
    struct State { std::atomic<bool> release{false}; std::atomic<int> calls{0}; };
    class DelayedFailure final : public MaiModelClient {
    public:
        explicit DelayedFailure(std::shared_ptr<State> value) : state(std::move(value)) {}
        std::shared_ptr<State> state;
        MaiError stream(const MaiModelRequest&, const MaiStreamSink&,
                        const std::atomic<bool>& cancel) override {
            ++state->calls;
            while (!state->release && !cancel) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (cancel) return {MaiErrorCode::Canceled, "Owned fixture canceled."};
            return {MaiErrorCode::Protocol, "OWNED_EARLY_DISMISSAL_FAILURE"};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto state = std::make_shared<State>();
    AgentController controller(std::make_unique<DelayedFailure>(state), QString());
    const auto session = controller.createSession(directory.path());
    AgentChatPanel panel(controller);
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && view);
    QSignalSpy idle(&controller, &AgentController::turnFinished);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Owned early-event request.")));
    QTRY_COMPARE_WITH_TIMEOUT(state->calls.load(), 1, 5000);
    const auto turn = controller.agent().activeTurnId(session.toStdString());
    QVERIFY(!turn.empty());
    MaiEvent event;
    event.type = MaiEventType::SessionError;
    event.sessionId = session.toStdString();
    event.turnId = turn;
    event.detail = "OWNED_EARLY_DISMISSAL_FAILURE";
    QVERIFY(QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection, Q_ARG(MaiEvent, event)));
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_EARLY_DISMISSAL_FAILURE")));
    QTest::keyClicks(editor, QStringLiteral("Owned next draft before persistence"));
    QVERIFY(!selectedDocumentText(*view).contains(QStringLiteral("OWNED_EARLY_DISMISSAL_FAILURE")));
    state->release = true;
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 1, 5000);
    QVERIFY(!selectedDocumentText(*view).contains(QStringLiteral("OWNED_EARLY_DISMISSAL_FAILURE")));
    panel.openSession(session);
    QVERIFY(!selectedDocumentText(*view).contains(QStringLiteral("OWNED_EARLY_DISMISSAL_FAILURE")));
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Owned later failed turn.")));
    QTRY_COMPARE_WITH_TIMEOUT(idle.count(), 2, 5000);
    QVERIFY(selectedDocumentText(*view).contains(QStringLiteral("OWNED_EARLY_DISMISSAL_FAILURE")));
}

void AgentPanelSessionTest::anotherSessionFailingDoesNotShowAnError() {
    // 子 Agent 跑挂了是**它自己的事**：父那边会从 wait_agent 拿到结果，
    // 该怎么应对由模型决定。直接在父的界面上弹一条红字的话，用户会以为
    // 自己刚才那句话出错了。
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    MarkdownView* view = harness.view();
    QVERIFY(view != nullptr);
    const int before = view->itemCount();

    harness.publishFromOther(MaiEventType::SessionError, QStringLiteral("子 Agent 炸了"));

    QCOMPARE(view->itemCount(), before);
    view->selectAll();
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(QStringLiteral("炸了")));
}

void AgentPanelSessionTest::anotherSessionTitleDoesNotRenameTheHeader() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));

    QVERIFY(!harness.panel->findChild<QLabel*>(QStringLiteral("agentHeaderTitle")));
    auto* context = harness.panel->findChild<QLabel*>(QStringLiteral("agentContextStatus"));
    QVERIFY(context);
    const QString contextBefore = context->text();

    harness.publishFromOther(MaiEventType::SessionUpdated, QStringLiteral("子任务的名字"));
    QCOMPARE(context->text(), contextBefore);

    // A 发起改名后用户可能已经切到 B；持久化标题的事件仍须刷新整个侧栏，
    // 同时不能切走当前选择、替换当前页头部或插入另一会话的消息。
    AgentSessionList sessions(*harness.controller);
    connect(harness.panel.get(), &AgentChatPanel::sessionListChanged, &sessions, [&] {
        sessions.refresh();
        sessions.setCurrent(harness.panel->sessionId());
    });
    sessions.setCurrent(harness.mine);
    auto* list = sessions.findChild<QListWidget*>();
    QVERIFY(list != nullptr);
    const int messageItems = harness.view()->itemCount();
    const QString renamed = QStringLiteral("已改名的后台对话");
    const auto result = harness.controller->agent().submit(
        MaiUpdateSession{harness.other.toStdString(), renamed.toStdString(), "", "", ""});
    QVERIFY(result);
    QTRY_COMPARE(list->findItems(renamed, Qt::MatchExactly).size(), 1);
    QVERIFY(list->currentItem() != nullptr);
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), harness.mine);
    QCOMPARE(harness.panel->sessionId(), harness.mine);
    QCOMPARE(context->text(), contextBefore);
    QCOMPARE(harness.view()->itemCount(), messageItems);
}

void AgentPanelSessionTest::currentSessionTitleStaysInTheSessionList() {
    Harness harness;
    const QString titled =
        harness.controller->createSession(QDir::currentPath(), QStringLiteral("A named conversation"));
    QVERIFY(!titled.isEmpty());
    harness.panel->openSession(titled);
    auto* title = harness.panel->findChild<QLabel*>(QStringLiteral("agentHeaderTitle"));
    QVERIFY(!title);
    MaiSession stored;
    QVERIFY(harness.controller->agent().getSession(titled.toStdString(), stored));
    QCOMPARE(QString::fromStdString(stored.title), QStringLiteral("A named conversation"));
}

void AgentPanelSessionTest::subAgentCardsKeepTaskAndStreamedLatestLineVisible() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    QVERIFY(harness.controller->sendPrompt(harness.mine, QStringLiteral("Review fixture")));
    harness.controller->agent().waitIdle();
    harness.panel->openSession(harness.mine);
    const QString task = QStringLiteral("logic-func-reviewer");
    const auto spawned = harness.controller->agent().spawnSubAgent(harness.mine.toStdString(), task.toStdString(),
                                                                   "Read-only fixture task");
    QVERIFY(spawned);
    harness.controller->agent().waitIdle();
    const auto publish = [&](const QString& delta, const char* partId = "prt_sub_card_layout") {
        MaiEvent event;
        event.id = "evt_sub_card_layout";
        event.type = MaiEventType::MessagePartDelta;
        event.sessionId = spawned.value();
        event.messageId = "msg_sub_card_layout";
        event.partId = partId;
        event.field = "text";
        event.delta = delta.toStdString();
        harness.controller->agent().eventBus().publish(event);
        QCoreApplication::processEvents();
    };
    publish(QStringLiteral("代码审查已完成，发现两个需要核实的问题"));
    publish(QStringLiteral("。"));
    QTRY_VERIFY(harness.panel->findChild<QFrame*>(QStringLiteral("agentSubTaskCard")));
    auto* card = harness.panel->findChild<QFrame*>(QStringLiteral("agentSubTaskCard"));
    auto* name = card->findChild<QLabel*>("agentSubTaskTitle");
    auto* latest = card->findChild<QLabel*>("agentSubTaskSummary");
    QVERIFY(name && name->text().startsWith(QStringLiteral("子任务")));
    QTRY_VERIFY(name->width() >= name->fontMetrics().horizontalAdvance(name->text()));
    QVERIFY(latest != nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(latest->text(), QStringLiteral("代码审查已完成，发现两个需要核实的问题。"), 2000);
    QTRY_VERIFY(latest->width() >= latest->fontMetrics().horizontalAdvance(latest->text()));
    QVERIFY(card->rect().contains(name->geometry()));
    QVERIFY(card->rect().contains(latest->geometry()));
    QCOMPARE(harness.panel->sessionId(), harness.mine);
    const QString capture = qEnvironmentVariable("MAICHAT_SUB_AGENT_CARD_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(harness.panel->grab().save(capture));
    // 工具执行后的新正文片段、后续轮次都重新开始摘要，不能拼接上一片段的尾巴。
    publish(QStringLiteral("新的检查开始"), "prt_sub_card_next");
    publish(QStringLiteral("。"), "prt_sub_card_next");
    QTRY_COMPARE(latest->text(), QStringLiteral("新的检查开始。"));
}

void AgentPanelSessionTest::subAgentCardsUseConsistentWidthAndExpandableSummary() {
    struct RestoreFont {
        QFont previous = QApplication::font();
        ~RestoreFont() {
            QApplication::setFont(previous);
        }
    } restoreFont;
    QFont font;
    font.setFamilies({QStringLiteral("Segoe UI"), QStringLiteral("Microsoft YaHei UI")});
    font.setPixelSize(13);
    QApplication::setFont(font);
    Harness harness;
    harness.panel->resize(1050, 760);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    const QStringList tasks{QStringLiteral("code-spec-reviewer"), QStringLiteral("code-safety-reviewer"),
                            QStringLiteral("logic-func-reviewer")};
    QStringList childIds;
    for (int index = 0; index < tasks.size(); ++index) {
        const auto child = harness.controller->agent().spawnSubAgent(
            harness.mine.toStdString(), tasks[index].toStdString(), "Read-only local fixture");
        QVERIFY(child);
        childIds << QString::fromStdString(child.value());
        harness.controller->agent().waitIdle();
        MaiEvent delta;
        delta.id = "evt_child_style_" + std::to_string(index);
        delta.type = MaiEventType::MessagePartDelta;
        delta.sessionId = child.value();
        delta.messageId = "msg_child_style_" + std::to_string(index);
        delta.partId = "prt_child_style_" + std::to_string(index);
        delta.field = "text";
        const QString text =
            index == 0 ? QStringLiteral("规范检查完成。")
                       : QStringLiteral("审查已完成，以下是最近的检查进展。\n") +
                             QStringLiteral("已核对任务归属、后台状态和长内容展示，没有访问外部服务。\n").repeated(7) +
                             QStringLiteral("最终摘要：当前检查项已完成，可展开查看保留的进展内容。");
        delta.delta = text.toStdString();
        harness.controller->agent().eventBus().publish(delta);
        QCoreApplication::processEvents();
    }
    QTRY_COMPARE_WITH_TIMEOUT(harness.panel->findChildren<QFrame*>(QStringLiteral("agentSubTaskCard")).size(), 3, 2500);
    const auto cards = harness.panel->findChildren<QFrame*>(QStringLiteral("agentSubTaskCard"));
    QTRY_COMPARE(cards[0]->width(), cards[1]->width());
    QTRY_COMPARE(cards[1]->width(), cards[2]->width());
    QVERIFY(cards[0]->width() >= harness.view()->viewport()->width() - 2 * UiZoom::s(48) - 2);
    auto* summary = cards[1]->findChild<QLabel*>(QStringLiteral("agentSubTaskSummary"));
    auto* disclosure = cards[1]->findChild<QPushButton*>(QStringLiteral("agentSubTaskDisclosure"));
    auto* title = cards[1]->findChild<QLabel*>(QStringLiteral("agentSubTaskTitle"));
    auto* state = cards[1]->findChild<QLabel*>(QStringLiteral("agentSubTaskState"));
    QVERIFY(summary && disclosure && title && state);
    auto* welcome = harness.panel->findChild<QWidget*>(QStringLiteral("agentWelcomeView"));
    QVERIFY(welcome);
    QTRY_VERIFY(!welcome->isVisible());
    QTRY_VERIFY(disclosure->isVisible());
    QVERIFY(title->geometry().right() < state->geometry().left());
    const int collapsedHeight = cards[1]->height();
    QVERIFY(summary->height() <= summary->fontMetrics().lineSpacing() * 3);
    QVERIFY(captureAgentFixture(*harness.panel, QStringLiteral("sub-task-cards-collapsed")));
    QTest::mouseClick(disclosure, Qt::LeftButton);
    QTRY_VERIFY(cards[1]->height() > collapsedHeight);
    QVERIFY(summary->text().contains(QStringLiteral("审查已完成")));
    QVERIFY(summary->text().contains(QStringLiteral("最终摘要")));
    QCOMPARE(summary->textFormat(), Qt::PlainText);
    QVERIFY(summary->textInteractionFlags() & Qt::TextSelectableByMouse);
    QVERIFY(captureAgentFixture(*harness.panel, QStringLiteral("sub-task-card-expanded")));
    harness.panel->resize(650, 760);
    // Offscreen controls intentionally keep their old physical geometry until
    // visible again. The view's content frames are authoritative for all rows.
    const auto frame = [&](int index) { return harness.view()->itemRect(QStringLiteral("sub-") + childIds[index]); };
    QTRY_COMPARE(frame(0).width(), frame(1).width());
    QTRY_VERIFY(summary->width() < 600);
    if (summary->hasHeightForWidth()) QTRY_VERIFY(summary->height() >= summary->heightForWidth(summary->width()));
    QTRY_VERIFY(frame(0).bottom() < frame(1).top());
    QTRY_VERIFY(frame(1).bottom() < frame(2).top());
    QVERIFY(captureAgentFixture(*harness.panel, QStringLiteral("sub-task-card-expanded-narrow")));
    harness.panel->resize(1050, 760);
    QTRY_VERIFY(summary->width() > 600);
    QTest::mouseClick(disclosure, Qt::LeftButton);
    QTRY_COMPARE(cards[1]->height(), collapsedHeight);
}

// Child event delivery can lag behind the parent stream. Persisted spawn receipts,
// rather than the arrival time of child output, own the cards' transcript position.
void AgentPanelSessionTest::subAgentCardsStayBesideTheirSpawnPartsAcrossReplay_data() {
    QTest::addColumn<bool>("receiptInitiallyReady");
    QTest::newRow("receipt-before-child") << true;
    QTest::newRow("child-output-and-question-before-receipt") << false;
}

void AgentPanelSessionTest::subAgentCardsStayBesideTheirSpawnPartsAcrossReplay() {
    QFETCH(bool, receiptInitiallyReady);
    const QString evidenceSuffix = receiptInitiallyReady ? QString() : QStringLiteral("-late-receipt");
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("sub-agent-timeline.db"));
    const QString root = QStringLiteral("ses_timeline_root");
    const QStringList children{QStringLiteral("ses_timeline_child_a"), QStringLiteral("ses_timeline_child_b"),
                               QStringLiteral("ses_timeline_child_c"), QStringLiteral("ses_timeline_child_d")};
    const QStringList tasks{QStringLiteral("first-code-review"), QStringLiteral("first-spec-review"),
                            QStringLiteral("second-code-review"), QStringLiteral("second-spec-review")};
    const QStringList before{QStringLiteral("prt_timeline_001_before"), QStringLiteral("prt_timeline_011_before")};
    const QStringList spawn{QStringLiteral("prt_timeline_002_spawn"), QStringLiteral("prt_timeline_003_spawn"),
                            QStringLiteral("prt_timeline_012_spawn"), QStringLiteral("prt_timeline_013_spawn")};
    const QStringList after{QStringLiteral("prt_timeline_004_after"), QStringLiteral("prt_timeline_014_after")};
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = root.toStdString();
        session.directory = storage.path().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        for (int batch = 0; batch < 2; ++batch) {
            MaiMessage message;
            message.id = "msg_timeline_" + std::to_string(batch + 1);
            message.role = MaiRole::Assistant;
            message.created = 100 * (batch + 1);
            // A receipt still in flight belongs to an unfinished parent turn;
            // changing an already terminal message would intentionally replace
            // its retained page and would test history edits instead of delivery.
            message.completed = receiptInitiallyReady ? message.created + 10 : 0;
            message.parts.push_back({before[batch].toStdString(),
                                     MaiTextPart{batch == 0 ? "阶段一：派发第一批子任务" : "阶段二：派发第二批子任务"},
                                     message.created});
            for (int index = 2 * batch; index < 2 * batch + 2; ++index) {
                MaiToolPart tool;
                tool.tool = "spawn_agent";
                tool.callId = "call_" + spawn[index].toStdString();
                tool.input = "{\"task_name\":\"" + tasks[index].toStdString() +
                             "\",\"prompt\":\"Local timeline fixture\"}";
                if (receiptInitiallyReady) tool.output = "Started sub-agent " + children[index].toStdString() + " for \"" +
                              tasks[index].toStdString() +
                              "\". Use wait_agent with that id when you need its answer.";
                tool.state = receiptInitiallyReady ? MaiToolState::Completed : MaiToolState::Running;
                message.parts.push_back({spawn[index].toStdString(), std::move(tool), message.created + index + 1});
            }
            message.parts.push_back({after[batch].toStdString(),
                                     MaiTextPart{batch == 0 ? "阶段一：整理第一批结果" : "阶段二：整理第二批结果"},
                                     message.created + 9});
            store->putMessage(session.id, message);
        }
        QVERIFY(!store->lastWriteError().hasError());
    }
    QStringList expectedOrder;
    for (int batch = 0; batch < 2; ++batch)
        // Spawn receipts are standalone rows keyed by part ID, each followed by its own card.
        expectedOrder << before[batch] << spawn[2 * batch] << QStringLiteral("sub-") + children[2 * batch]
                      << spawn[2 * batch + 1] << QStringLiteral("sub-") + children[2 * batch + 1] << after[batch];
    const auto orderFailure = [&expectedOrder](MarkdownView* view) {
        QString previous;
        for (const QString& id : expectedOrder) {
            if (!view->contains(id) || view->itemRect(id).height() <= 0)
                return QStringLiteral("Missing timeline item: %1").arg(id);
            if (!previous.isEmpty() && view->itemRect(previous).bottom() > view->itemRect(id).top())
                return QStringLiteral("%1 at %2 must precede %3 at %4")
                    .arg(previous).arg(view->itemRect(previous).bottom()).arg(id).arg(view->itemRect(id).top());
            previous = id;
        }
        return QString();
    };
    {
        AgentController controller(std::make_unique<SilentModel>(), database);
        QVERIFY2(controller.openError().isEmpty(), qPrintable(controller.openError()));
        if (!receiptInitiallyReady) {
            // Startup correctly recovers tools left Running by a previous
            // process. This case represents a current in-flight parent instead,
            // so publish its active checkpoint after the controller is alive.
            auto opened = makeMaiSqliteStore(database.toStdString());
            QVERIFY(opened);
            auto store = std::move(opened.value());
            for (int batch = 0; batch < 2; ++batch) {
                MaiMessage message;
                QVERIFY(store->getMessage(root.toStdString(), "msg_timeline_" + std::to_string(batch + 1), message));
                message.completed = 0;
                for (auto& part : message.parts)
                    if (auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                        tool->state = MaiToolState::Running;
                        tool->output.clear();
                        tool->error.clear();
                    }
                store->putMessage(root.toStdString(), message);
            }
            QVERIFY(!store->lastWriteError().hasError());
        }
        AgentChatPanel panel(controller);
        panel.resize(1100, 1000);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.openSession(root);
        auto* view = panel.findChild<MarkdownView*>();
        QVERIFY(view);
        QTRY_VERIFY(view->contains(after.last()));
        // Metadata and first output arrive after both parent batches were rendered.
        // This is an external store writer, not a paid model or an in-memory child mock.
        {
            auto opened = makeMaiSqliteStore(database.toStdString());
            QVERIFY(opened);
            auto store = std::move(opened.value());
            for (int index = 0; index < children.size(); ++index) {
                MaiSession child;
                child.id = children[index].toStdString();
                child.title = tasks[index].toStdString();
                child.directory = storage.path().toStdString();
                child.parentId = root.toStdString();
                child.depth = 1;
                child.created = child.updated = 1000 + index;
                store->putSession(child);
                MaiMessage report;
                report.id = "msg_" + child.id;
                report.role = MaiRole::Assistant;
                report.created = report.completed = 2000 + index;
                report.parts.push_back({"prt_" + child.id, MaiTextPart{"本地子任务检查结果"}, report.created});
                if (!receiptInitiallyReady && index == 0) {
                    MaiToolPart question;
                    question.tool = "question";
                    question.input = R"({"question":"Which local fixture should I inspect?"})";
                    question.output = "The current fixture";
                    question.state = MaiToolState::Completed;
                    report.parts.push_back({"prt_timeline_002x_question", std::move(question), 103});
                }
                store->putMessage(child.id, report);
            }
            QVERIFY(!store->lastWriteError().hasError());
        }
        QCOMPARE(controller.subAgents(root).size(), std::size_t(4));
        const auto publish = [&](int index, const std::string& text) {
            MaiEvent event;
            event.id = "evt_timeline_" + std::to_string(index);
            event.type = MaiEventType::MessagePartDelta;
            event.sessionId = children[index].toStdString();
            event.messageId = "msg_" + event.sessionId;
            event.partId = "prt_" + event.sessionId;
            event.field = "text";
            event.delta = text;
            controller.agent().eventBus().publish(event);
        };
        // Reverse arrival order must not reverse either batch or move batch one
        // below the later parent message and its independent batch two.
        for (int index = children.size() - 1; index >= 0; --index) publish(index, "本地子任务检查结果");
        QTRY_VERIFY_WITH_TIMEOUT(view->contains(QStringLiteral("sub-") + children.front()), 3000);
        if (!receiptInitiallyReady) {
            MaiEvent question;
            question.type = MaiEventType::MessagePartUpdated;
            question.sessionId = children.front().toStdString();
            question.messageId = "msg_" + question.sessionId;
            question.partId = "prt_timeline_002x_question";
            controller.agent().eventBus().publish(question);
            QTRY_VERIFY(view->contains(QStringLiteral("prt_timeline_002x_question-question")));
            auto opened = makeMaiSqliteStore(database.toStdString());
            QVERIFY(opened);
            auto store = std::move(opened.value());
            for (int batch = 0; batch < 2; ++batch) {
                MaiMessage message;
                QVERIFY(store->getMessage(root.toStdString(), "msg_timeline_" + std::to_string(batch + 1), message));
                for (int index = 2 * batch; index < 2 * batch + 2; ++index) {
                    auto* tool = std::get_if<MaiToolPart>(&message.parts[1 + index % 2].body);
                    QVERIFY(tool);
                    tool->output = "Started sub-agent " + children[index].toStdString() + " for \"" +
                                   tasks[index].toStdString() +
                                   "\". Use wait_agent with that id when you need its answer.";
                    tool->state = MaiToolState::Completed;
                }
                store->putMessage(root.toStdString(), message);
                for (int index = 2 * batch; index < 2 * batch + 2; ++index) {
                    MaiEvent updated;
                    updated.type = MaiEventType::MessagePartUpdated;
                    updated.sessionId = root.toStdString();
                    updated.messageId = message.id;
                    updated.partId = spawn[index].toStdString();
                    controller.agent().eventBus().publish(updated);
                }
            }
            QVERIFY(!store->lastWriteError().hasError());
        }
        QTRY_VERIFY2_WITH_TIMEOUT(orderFailure(view).isEmpty(), qPrintable(orderFailure(view)), 3000);
        if (!receiptInitiallyReady) {
            const QString question = QStringLiteral("prt_timeline_002x_question-question");
            QTRY_VERIFY(view->itemRect(QStringLiteral("sub-") + children.front()).bottom() <= view->itemRect(question).top());
            QTRY_VERIFY(view->itemRect(question).bottom() <= view->itemRect(spawn[1]).top());
        }
        QVERIFY(captureAgentFixture(panel, QStringLiteral("sub-agent-timeline-live") + evidenceSuffix));
        const auto originalCards = panel.findChildren<QFrame*>(QStringLiteral("agentSubTaskCard"));
        QCOMPARE(originalCards.size(), 4);
        // QObject creation order need not match the spawn order above. Check every
        // retained card against the active page and expose each before testing visibility.
        QList<QPointer<QFrame>> retained;
        for (auto* widget : view->orderedWidgets())
            if (originalCards.contains(qobject_cast<QFrame*>(widget))) retained.append(qobject_cast<QFrame*>(widget));
        QCOMPARE(retained.size(), children.size());
        const QString other = controller.createSession(storage.path(), QStringLiteral("Timeline warm page"));
        panel.openSession(other);
        publish(0, " late status while cached");
        QCoreApplication::processEvents();
        panel.openSession(root);
        QTRY_VERIFY2_WITH_TIMEOUT(orderFailure(view).isEmpty(), qPrintable(orderFailure(view)), 3000);
        for (int index = 0; index < retained.size(); ++index) {
            const auto card = retained.at(index);
            QVERIFY(card && view->orderedWidgets().contains(card.data()));
            view->verticalScrollBar()->setValue(qRound(view->itemRect(QStringLiteral("sub-") + children[index]).top()));
            QTRY_VERIFY(card && card->isVisible());
        }
        publish(0, " final status");
        QTRY_VERIFY2_WITH_TIMEOUT(orderFailure(view).isEmpty(), qPrintable(orderFailure(view)), 3000);
        QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("agentSubTaskCard")).size(), 4);
        QVERIFY(captureAgentFixture(panel, QStringLiteral("sub-agent-timeline-warm") + evidenceSuffix));
    }
    // New controller and panel reopen the actual SQLite file, with no retained
    // page, live child event cache, or active sub-agent process to preserve order.
    AgentController restored(std::make_unique<SilentModel>(), database);
    QVERIFY2(restored.openError().isEmpty(), qPrintable(restored.openError()));
    AgentChatPanel panel(restored);
    panel.resize(1100, 1000);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(root);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY2_WITH_TIMEOUT(orderFailure(view).isEmpty(), qPrintable(orderFailure(view)), 3000);
    QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("agentSubTaskCard")).size(), 4);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("sub-agent-timeline-cold") + evidenceSuffix));
}

void AgentPanelSessionTest::subAgentCardsWaitForTheirHistoryPage() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("sub-agent-paging.db"));
    const std::string root = "ses_sub_agent_paging_root";
    const QString childId = QStringLiteral("ses_sub_agent_paging_child");
    const QString before = QStringLiteral("prt_paging_000_before");
    const QString spawn = QStringLiteral("prt_paging_001_spawn");
    const QString after = QStringLiteral("prt_paging_002_after");
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = root;
        session.directory = storage.path().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        MaiSession child = session;
        child.id = childId.toStdString();
        child.parentId = root;
        child.title = "Earlier-page child";
        child.depth = 1;
        // An old assistant can spawn after >40 later steering inputs. Its
        // child's newer creation time must not fabricate a visible tail anchor.
        child.created = child.updated = 10000;
        store->putSession(child);
        for (int index = 0; index < 45; ++index) {
            MaiMessage message;
            message.id = QStringLiteral("msg_sub_agent_paging_%1").arg(index, 4, 10, QLatin1Char('0')).toStdString();
            message.role = index == 0 ? MaiRole::Assistant : MaiRole::User;
            message.created = index + 1;
            message.completed = index == 0 ? 0 : message.created;
            if (index == 0) {
                MaiToolPart tool;
                tool.tool = "spawn_agent";
                tool.callId = "call_earlier_spawn";
                tool.input = R"({"task_name":"Earlier-page child","prompt":"Local fixture"})";
                tool.output = "Started sub-agent " + child.id +
                              " for \"Earlier-page child\". Use wait_agent with that id when you need its answer.";
                tool.state = MaiToolState::Completed;
                message.parts.push_back({before.toStdString(), MaiTextPart{"Earlier parent before spawn"}, 1});
                message.parts.push_back({spawn.toStdString(), std::move(tool), 2});
                message.parts.push_back({after.toStdString(), MaiTextPart{"Earlier parent after spawn"}, 3});
            } else {
                message.parts.push_back({"prt_" + message.id, MaiTextPart{"Later parent message"}, index + 1});
            }
            store->putMessage(root, message);
        }
        QVERIFY(!store->lastWriteError().hasError());
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(QString::fromStdString(root));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
    QTRY_VERIFY(view->contains(QStringLiteral("prt_msg_sub_agent_paging_0005")));
    const QString card = QStringLiteral("sub-") + childId;
    QVERIFY(!view->contains(before));
    QVERIFY2(!view->contains(card), "A child whose spawn is outside the loaded history must not appear at the tail");
    requestEarlierCreatorHistory(*view);
    QTRY_VERIFY(view->contains(before));
    QTRY_VERIFY(view->contains(card));
    const QString group = spawn;
    QTRY_VERIFY(view->contains(group));
    QTRY_VERIFY(view->itemRect(before).bottom() <= view->itemRect(group).top());
    QTRY_VERIFY(view->itemRect(group).bottom() <= view->itemRect(card).top());
    QTRY_VERIFY(view->itemRect(card).bottom() <= view->itemRect(after).top());
    QTRY_VERIFY(view->itemRect(after).bottom() <= view->itemRect(QStringLiteral("prt_msg_sub_agent_paging_0001")).top());
    view->verticalScrollBar()->setValue(qMax(0, qRound(view->itemRect(before).top()) - 20));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("sub-agent-timeline-paged")));
}

void AgentPanelSessionTest::approvalFromAnotherSessionIsStillShown() {
    // **这条和上面几条方向相反，是故意的。**
    //
    // 子 Agent 没有自己的界面。它要审批时如果被过滤掉，它会永远挂在闸门上，
    // 而用户只看到「一直在跑」。所以授权和提问**不按会话过滤**。
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));

    QSignalSpy spy(harness.controller.get(), &AgentController::permissionAsked);
    MaiEvent asked;
    asked.id = "evt_perm";
    asked.type = MaiEventType::PermissionAsked;
    asked.sessionId = harness.other.toUtf8().constData();
    asked.messageId = "msg_other";
    asked.partId = "prt_other";
    asked.permissionId = "per_other";
    harness.controller->agent().eventBus().publish(asked);
    QTest::qWait(120);

    // 信号要到得了面板。面板拿这个 id 去核心查待裁决列表（那份列表是全局的，
    // 不分会话），所以子 Agent 的授权照样答得了。
    QCOMPARE(spy.count(), 1);
}

void AgentPanelSessionTest::newSessionUsesAppWorkspaceInsteadOfProcessDirectory() {
    QTemporaryDir processDirectory;
    QVERIFY(processDirectory.isValid());
    struct RestoreCurrentDirectory {
        QString original = QDir::currentPath();
        ~RestoreCurrentDirectory() {
            QDir::setCurrent(original);
        }
    } restore;
    QVERIFY(QDir::setCurrent(processDirectory.path()));

    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    panel.openSession();
    const auto sessions = controller.agent().listSessions();
    QCOMPARE(sessions.size(), std::size_t(1));
    const QString workspace = QString::fromStdString(sessions.front().directory);
    QVERIFY(workspace.endsWith(QStringLiteral("Workspace")));
    QVERIFY(workspace.startsWith(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).canonicalPath()));
    QVERIFY(QFileInfo(workspace).isWritable());
    QVERIFY(!QDir(workspace).isRoot());
    QVERIFY(QDir(workspace).canonicalPath() != processDirectory.path());
}

void AgentPanelSessionTest::newSessionOffersWorkspaceChoice() {
    Harness harness;
    auto* more = harness.panel->findChild<QPushButton*>(QStringLiteral("agentMoreActions"));
    auto* editor = harness.panel->findChild<ComposerTextEdit*>();
    auto* workspace = harness.panel->findChild<QPushButton*>(QStringLiteral("agentChooseWorkspaceButton"));
    auto* openWorkspace = harness.panel->findChild<QPushButton*>(QStringLiteral("agentOpenWorkspaceButton"));
    QVERIFY(more != nullptr);
    QVERIFY(editor != nullptr);
    QVERIFY(workspace != nullptr);
    QVERIFY(openWorkspace != nullptr);
    QVERIFY(more->menu() == nullptr);
    auto* actionPanel = harness.panel->findChild<QWidget*>(QStringLiteral("agentActionPanel"));
    QVERIFY(actionPanel != nullptr);
    QCOMPARE(workspace->parentWidget(), openWorkspace->parentWidget());
    QCOMPARE(workspace->parentWidget()->parentWidget(), actionPanel);
    QVERIFY(!workspace->isVisible());
    more->click();
    QTRY_VERIFY(workspace->isVisible());
    QVERIFY(openWorkspace->isVisible());
    const QString capturePath = qEnvironmentVariable("MAICHAT_WORKSPACE_MENU_CAPTURE");
    if (!capturePath.isEmpty()) QVERIFY(actionPanel->grab().save(capturePath));
    MaiSession session;
    QVERIFY(harness.controller->agent().getSession(harness.mine.toStdString(), session));
    QVERIFY(workspace->toolTip().contains(QDir::toNativeSeparators(QString::fromStdString(session.directory))));
    QVERIFY(!workspace->text().startsWith(QStringLiteral("工作目录 ·")));
    QCOMPARE(openWorkspace->accessibleName(), QStringLiteral("打开当前工作目录"));
    QVERIFY(openWorkspace->width() < workspace->width());
    auto* modelSection = actionPanel->findChild<QPushButton*>(QStringLiteral("agentEffortSection"));
    QVERIFY(modelSection != nullptr);
    QVERIFY(modelSection->accessibleName().startsWith(QStringLiteral("思考强度：")));
}

void AgentPanelSessionTest::chosenWorkspaceKeepsCurrentSession() {
    QTemporaryDir firstDirectory;
    QTemporaryDir secondDirectory;
    QVERIFY(firstDirectory.isValid());
    QVERIFY(secondDirectory.isValid());
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);

    panel.openSessionInDirectory(firstDirectory.path());
    const QString firstSession = panel.sessionId();
    QVERIFY(!firstSession.isEmpty());
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QVERIFY(controller.sendPrompt(firstSession, QStringLiteral("Keep this conversation")));
    QVERIFY(finished.wait(15000));
    const auto before = controller.agent().listMessages(firstSession.toStdString());
    QVERIFY(!before.empty());
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor != nullptr);
    editor->setPlainText(QStringLiteral("Keep the unsent draft"));
    panel.openSessionInDirectory(secondDirectory.path());
    const QString secondSession = panel.sessionId();
    QCOMPARE(secondSession, firstSession);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep the unsent draft"));
    QCOMPARE(controller.agent().listSessions().size(), std::size_t(1));
    QCOMPARE(controller.agent().listMessages(firstSession.toStdString()).size(), before.size());

    MaiSession current;
    QVERIFY(controller.agent().getSession(firstSession.toStdString(), current));
    QCOMPARE(QDir(QString::fromStdString(current.directory)).canonicalPath(),
             QDir(secondDirectory.path()).canonicalPath());
}

void AgentPanelSessionTest::explicitNewSessionUsesChosenDirectory() {
    QTemporaryDir firstDirectory;
    QTemporaryDir secondDirectory;
    QVERIFY(firstDirectory.isValid());
    QVERIFY(secondDirectory.isValid());
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    panel.openSessionInDirectory(firstDirectory.path());
    const QString firstSession = panel.sessionId();
    QVERIFY(!firstSession.isEmpty());

    panel.openNewSessionInDirectory(secondDirectory.path());
    const QString secondSession = panel.sessionId();
    QVERIFY(!secondSession.isEmpty());
    QVERIFY(secondSession != firstSession);
    QCOMPARE(controller.agent().listSessions().size(), std::size_t(2));
    MaiSession first;
    MaiSession second;
    QVERIFY(controller.agent().getSession(firstSession.toStdString(), first));
    QVERIFY(controller.agent().getSession(secondSession.toStdString(), second));
    QCOMPARE(QDir(QString::fromStdString(first.directory)).canonicalPath(),
             QDir(firstDirectory.path()).canonicalPath());
    QCOMPARE(QDir(QString::fromStdString(second.directory)).canonicalPath(),
             QDir(secondDirectory.path()).canonicalPath());
}

void AgentPanelSessionTest::chosenWorkspaceRejectsBusySession() {
    QTemporaryDir firstDirectory;
    QTemporaryDir secondDirectory;
    QVERIFY(firstDirectory.isValid());
    QVERIFY(secondDirectory.isValid());
    auto model = std::make_unique<DelayedFirstChunkModel>(false);
    auto* delayed = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.openSessionInDirectory(firstDirectory.path());
    const QString sessionId = panel.sessionId();
    QVERIFY(controller.sendPrompt(sessionId, QStringLiteral("Keep the current workspace")));
    QTRY_VERIFY(delayed->entered());

    panel.openSessionInDirectory(secondDirectory.path());
    QCOMPARE(panel.sessionId(), sessionId);
    QCOMPARE(controller.agent().listSessions().size(), std::size_t(1));
    MaiSession current;
    QVERIFY(controller.agent().getSession(sessionId.toStdString(), current));
    QCOMPARE(QDir(QString::fromStdString(current.directory)).canonicalPath(),
             QDir(firstDirectory.path()).canonicalPath());
    delayed->release();
}

void AgentPanelSessionTest::sessionToolEventsRefreshListAndRecoverDeletedSelection() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    const QString current = controller.createSession(directory.path());
    panel.openSession(current);
    QSignalSpy changed(&panel, &AgentChatPanel::sessionListChanged);

    const auto created =
        controller.agent().submit(MaiCreateSession{directory.path().toStdString(), "Another topic", ""});
    QVERIFY(created);
    QTRY_VERIFY(changed.count() >= 1);
    QCOMPARE(panel.sessionId(), current);

    QVERIFY(controller.agent().submit(MaiDeleteSession{created.value()}));
    QTRY_VERIFY(changed.count() >= 2);
    QCOMPARE(panel.sessionId(), current);

    QVERIFY(controller.agent().submit(MaiDeleteSession{current.toStdString()}));
    QTRY_VERIFY(panel.sessionId() != current);
    QVERIFY(!panel.sessionId().isEmpty());
    QCOMPARE(controller.agent().listSessions().size(), std::size_t(1));
}

void AgentPanelSessionTest::localSessionMenuOffersDelete() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString sessionId = controller.createSession(directory.path(), QStringLiteral("测试对话"));
    QVERIFY(!sessionId.isEmpty());
    const QString anotherId = controller.createSession(directory.path(), QStringLiteral("另一段对话"));
    QVERIFY(!anotherId.isEmpty());
    AgentSessionList list(controller);
    list.resize(330, 480);
    list.show();
    list.refresh();
    list.setCurrent(sessionId);
    auto* rows = list.findChild<QListWidget*>();
    QVERIFY(rows != nullptr);
    QListWidgetItem* sessionRow = nullptr;
    for (int index = 0; index < rows->count(); ++index) {
        if (rows->item(index)->data(Qt::UserRole).toString() == anotherId) sessionRow = rows->item(index);
    }
    QVERIFY(sessionRow != nullptr);
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_LIST_SCREENSHOT"))
        QVERIFY(list.grab().save(qEnvironmentVariable("MAICHAT_SESSION_LIST_SCREENSHOT")));
    const QRect row = rows->visualItemRect(sessionRow);
    QSignalSpy requested(&list, &AgentSessionList::deleteSessionRequested);
    QSignalSpy selected(&list, &AgentSessionList::selected);
    QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(row.right() - UiZoom::s(24), row.center().y()));
    auto* menu = list.findChild<QMenu*>(QStringLiteral("agentSessionMenu"));
    QTRY_VERIFY(menu != nullptr && menu->isVisible());
    const QImage menuPixels = menu->grab().toImage();
    QCOMPARE(menuPixels.pixelColor(menuPixels.width() / 2, 0),
             QColor(QString::fromLatin1(TypographyTokens::kBorderColor)));
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_MENU_SCREENSHOT"))
        QVERIFY(menu->grab().save(qEnvironmentVariable("MAICHAT_SESSION_MENU_SCREENSHOT")));
    QCOMPARE(menu->actions().size(), 1);
    QCOMPARE(menu->actions().first()->text(), QStringLiteral("删除对话"));
    menu->actions().first()->trigger();
    QCOMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), anotherId);
    QCOMPARE(selected.size(), 0);
    menu->close();
}

// 待审批操作切换会话后仍需绑定原会话；返回时显示原请求而非重新发起操作。
void AgentPanelSessionTest::pendingApprovalIsRestoredAfterSessionSwitch() {
    std::atomic<int> executed{0};
    AgentController controller(std::make_unique<ApprovalModel>(), QString(), [&executed](MaiToolRegistry& tools) {
        tools.add(std::make_unique<ApprovalTool>(executed));
    });
    AgentChatPanel panel(controller);
    panel.resize(800, 550);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    editor->setPlainText(QStringLiteral("send the report"));
    send->click();
    QTRY_COMPARE(controller.agent().listPendingPermissions().size(), std::size_t(1));
    // 审批等待期间继续受理输入；取消任务由独立 Stop 控件负责。
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QVERIFY(send->isEnabled());
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY(stop != nullptr && stop->isVisible() && stop->isEnabled());

    const QString permissionPart = QString::fromStdString(controller.agent().listPendingPermissions().front().partId);
    auto approvalIsVisible = [&panel, permissionPart] {
        auto* view = panel.findChild<MarkdownView*>();
        auto* row = CreatorMessageRowTestHelpers::fragment(*view, permissionPart);
        auto* allow = row ? row->findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")) : nullptr;
        return allow && allow->isVisibleTo(&panel) && allow->isEnabled();
    };
    QTRY_VERIFY(approvalIsVisible());

    const QString unrelatedSession = controller.createSession(QDir::currentPath());
    QSignalSpy unrelatedReady(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(unrelatedSession);
    QTRY_VERIFY(!unrelatedReady.empty() && unrelatedReady.last().at(0).toString() == unrelatedSession);
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QVERIFY(send->isEnabled());
    QVERIFY(stop->isHidden());
    QTRY_VERIFY(!approvalIsVisible());
    QSignalSpy restored(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(session);
    QTRY_VERIFY(!restored.empty() && restored.last().at(0).toString() == session);
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QVERIFY(send->isEnabled());
    QVERIFY(stop->isVisible() && stop->isEnabled());
    QTRY_VERIFY2(approvalIsVisible(), "A pending send must not become an unapprovable queue item");
    QPushButton* allow = nullptr;
    for (QPushButton* button : panel.findChildren<QPushButton*>()) {
        if (button->text() == QStringLiteral("允许") && button->isVisible()) allow = button;
    }
    QVERIFY(allow != nullptr);
    allow->click();
    controller.agent().waitIdle();
    QCOMPARE(executed.load(), 1);
}

void AgentPanelSessionTest::childToolsStayInTheirSession() {
    auto progress = std::make_shared<IntermediateProgressState>();
    progress->released = 2;
    AgentController controller(std::make_unique<IntermediateProgressModel>(), QString(), [&](MaiToolRegistry& tools) {
        tools.add(std::make_unique<IntermediateProgressTool>(progress, 1));
        tools.add(std::make_unique<IntermediateProgressTool>(progress, 2));
    });
    AgentChatPanel panel(controller);
    panel.resize(900, 650);
    panel.show();
    const auto parent = controller.createSession(QDir::currentPath());
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(parent);
    QTRY_VERIFY(!ready.empty());
    const auto child = controller.agent().spawnSubAgent(parent.toStdString(), "owned-reviewer", "Fixture task");
    QVERIFY(child);
    controller.agent().waitIdle();
    const auto childId = QString::fromStdString(child.value());
    QStringList parts;
    for (const auto& message : controller.agent().listMessages(child.value()))
        for (const auto& part : message.parts)
            if (std::holds_alternative<MaiToolPart>(part.body)) parts << QString::fromStdString(part.id);
    QCOMPARE(parts.size(), 2);
    QTRY_VERIFY(view->contains("sub-" + childId));
    auto* status = panel.findChild<QLabel*>("agentSubTaskState");
    QVERIFY(status);
    QTRY_COMPARE(status->text(), QStringLiteral("完成"));
    for (const auto& part : parts) QVERIFY(!view->contains(part));
    panel.openSession(childId);
    QTRY_VERIFY(view->contains(parts.first()));
    panel.openSession(parent);
    QTRY_VERIFY(view->contains("sub-" + childId));
    for (const auto& part : parts) QVERIFY(!view->contains(part));
}

void AgentPanelSessionTest::approvedChildToolCompletesWhileParentPageIsCached() {
    struct Gate {
        std::atomic<bool> entered{false};
        std::atomic<bool> released{false};
    };
    class ChildApprovalTool final : public MaiTool {
    public:
        explicit ChildApprovalTool(std::shared_ptr<Gate> gate) : gate_(std::move(gate)) {}
        std::string name() const override {
            return "maichat_send_text";
        }
        std::string description() const override {
            return "Local child approval fixture";
        }
        std::string parametersSchema() const override {
            return R"({"type":"object"})";
        }
        bool requiresApproval(const std::string&) const override {
            return true;
        }
        bool requiresPerCallApproval(const std::string&) const override {
            return true;
        }
        MaiToolResult execute(const std::string&, const MaiToolContext& context) override {
            gate_->entered.store(true);
            while (!gate_->released.load() && !context.isCanceled())
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return context.isCanceled() ? MaiToolResult::failure(MaiErrorCode::Canceled, "Fixture canceled")
                                        : MaiToolResult::success("Child fixture completed");
        }

    private:
        std::shared_ptr<Gate> gate_;
    };
    auto gate = std::make_shared<Gate>();
    AgentController controller(std::make_unique<ApprovalModel>(), QString(), [gate](MaiToolRegistry& tools) {
        tools.add(std::make_unique<ChildApprovalTool>(gate));
    });
    struct ReleaseOnExit {
        std::shared_ptr<Gate> gate;
        ~ReleaseOnExit() {
            gate->released.store(true);
        }
    } release{gate};
    AgentChatPanel panel(controller);
    panel.resize(900, 650);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString parent = controller.createSession(QDir::currentPath());
    const QString other = controller.createSession(QDir::currentPath());
    panel.openSession(parent);
    const auto child = controller.agent().spawnSubAgent(parent.toStdString(), "approval-reviewer", "Fixture task");
    QVERIFY(child);
    QTRY_COMPARE(controller.agent().listPendingPermissions().size(), std::size_t(1));
    QPushButton* allow = nullptr;
    const auto approvalIsVisible = [&] {
        for (QPushButton* button : panel.findChildren<QPushButton*>())
            if (button->isVisible() && button->text() == QStringLiteral("允许")) {
                allow = button;
                return true;
            }
        return false;
    };
    QTRY_VERIFY(approvalIsVisible());
    const QString childPart = QString::fromStdString(controller.agent().listPendingPermissions().front().partId);
    auto* parentView = panel.findChild<MarkdownView*>();
    QVERIFY(parentView);
    QVERIFY(selectedDocumentText(*parentView).contains(QString::fromStdString(child.value())));
    allow->click();
    QTRY_VERIFY(gate->entered.load());
    panel.openSession(other);
    gate->released.store(true);
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    QSignalSpy ready(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(parent);
    QTRY_VERIFY(!ready.empty() && ready.last().at(0).toString() == parent);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QVERIFY(!view->contains(childPart));
    panel.openSession(QString::fromStdString(child.value()));
    QTRY_VERIFY(view->contains(childPart));
    auto* summary = panel.findChild<QPushButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(summary);
    QTRY_VERIFY(summary->text().contains(QStringLiteral("已完成")));
    QTest::mouseClick(summary, Qt::LeftButton);
    for (auto* widget : summary->parentWidget()->findChildren<QWidget*>())
        if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget)) {
            auto* disclosure = detail->findChild<QPushButton*>(QStringLiteral("remoteAgentToolDisclosure"));
            if (disclosure) disclosure->click();
        }
    const auto hasOutput = [&] {
        for (QLabel* label : panel.findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
            if (label->property("detailField") == "output" && label->text().contains(QStringLiteral("Child fixture completed")))
                return true;
        return false;
    };
    QTRY_VERIFY(hasOutput());
}

// The question tool is persisted protocol state; the visible conversation uses
// its real part ID without inventing a second Core User message.
void AgentPanelSessionTest::questionUsesNormalTranscriptAndSurvivesColdReplay() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && send && view);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    const auto question = controller.pendingQuestions().front();
    const QString questionItem = QString::fromStdString(question.partId) + QStringLiteral("-question");
    const QString answerItem = QString::fromStdString(question.partId) + QStringLiteral("-answer");
    QTRY_VERIFY(view->contains(questionItem));
    QVERIFY(editor->placeholderText().isEmpty());
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QCOMPARE(view->itemRect(questionItem).left(), qreal(UiZoom::s(28)));
    QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentToolGroup")).empty());
    QVERIFY(captureAgentFixture(panel, QStringLiteral("normal-question-pending")));
    editor->setPlainText(QStringLiteral("Use A"));
    send->click();
    QTRY_VERIFY(view->contains(answerItem));
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    for (int i = 0; i < 3; ++i) panel.openSession(controller.createSession(QDir::currentPath()));
    panel.openSession(session);
    QVERIFY(view->contains(questionItem));
    QVERIFY(view->contains(answerItem));
    view->selectAll();
    QCOMPARE(
        CreatorMessageRowTestHelpers::documentText(*view).count(QStringLiteral("Choose A or B")),
        1);
    QCOMPARE(CreatorMessageRowTestHelpers::documentText(*view).count(QStringLiteral("Use A")), 1);
    view->clearSelection();
    int userMessages = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++userMessages;
    QCOMPARE(userMessages, 1);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("normal-question-answered-replay")));
}

void AgentPanelSessionTest::childQuestionUsesParentComposerWithoutConsumingMedia() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString root = controller.createSession(QDir::currentPath());
    panel.openSession(root);
    const auto child = controller.agent().spawnSubAgent(root.toStdString(), "question-reviewer", "Ask a question");
    QVERIFY(child);
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    const auto question = controller.pendingQuestions().front();
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && send && view);
    const QString questionItem = QString::fromStdString(question.partId) + QStringLiteral("-question");
    const QString answerItem = QString::fromStdString(question.partId) + QStringLiteral("-answer");
    QTRY_VERIFY(view->contains(questionItem));
    QVERIFY(selectedDocumentText(*view).contains(QString::fromStdString(child.value())));
    QTemporaryDir media;
    QImage image(10, 10, QImage::Format_RGB32);
    image.fill(Qt::blue);
    const QString path = media.filePath(QStringLiteral("draft.png"));
    QVERIFY(image.save(path));
    QTextImageFormat format;
    format.setName(path);
    editor->textCursor().insertImage(format);
    send->click();
    QCOMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QVERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    editor->textCursor().insertText(QStringLiteral("Use A"));
    send->click();
    controller.agent().waitIdle();
    QTRY_VERIFY(controller.pendingQuestions().empty());
    QVERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QVERIFY(!editor->toPlainText().contains(QStringLiteral("Use A")));
    QTRY_VERIFY(view->contains(answerItem));
    for (int i = 0; i < 3; ++i) panel.openSession(controller.createSession(QDir::currentPath()));
    panel.openSession(root);
    QVERIFY(view->contains(questionItem));
    QVERIFY(view->contains(answerItem));
    QCOMPARE(controller.agent().listMessages(root.toStdString()).size(), std::size_t(0));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("normal-child-question-replayed")));
}

// The parent message starts before the child, but its later text part is
// created after the question. Cross-session display order follows actual parts.
void AgentPanelSessionTest::childQuestionKeepsItsPositionBetweenParentParts() {
    class TimelineModel final : public MaiModelClient {
    public:
        MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            const int call = calls_++;
            if (call == 0) {
                if (sink.onText) sink.onText("Root before question");
                if (sink.onToolCall) sink.onToolCall({"root-probe", "progress_probe_x", "{}"});
            } else if (call == 1) {
                if (sink.onToolCall)
                    sink.onToolCall({"child-question", "question", R"({"question":"Child timeline question"})"});
            } else if (sink.onText)
                sink.onText("Root after question");
            return {};
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }

    private:
        std::atomic<int> calls_{0};
    };
    auto progress = std::make_shared<IntermediateProgressState>();
    AgentController controller(std::make_unique<TimelineModel>(), QString(), [progress](MaiToolRegistry& tools) {
        tools.add(std::make_unique<IntermediateProgressTool>(progress, 1));
    });
    struct ReleaseOnExit {
        std::shared_ptr<IntermediateProgressState> progress;
        ~ReleaseOnExit() {
            progress->released.store(1);
        }
    } release{progress};
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString root = controller.createSession(QDir::currentPath());
    panel.openSession(root);
    QVERIFY(controller.sendPrompt(root, QStringLiteral("run timeline fixture")));
    QTRY_COMPARE(progress->entered.load(), 1);
    const auto child = controller.agent().spawnSubAgent(root.toStdString(), "question-reviewer", "Ask a question");
    QVERIFY(child);
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    const auto question = controller.pendingQuestions().front();
    auto* view = panel.findChild<MarkdownView*>();
    const QString questionItem = QString::fromStdString(question.partId) + QStringLiteral("-question");
    QTRY_VERIFY(view->contains(questionItem));
    progress->released.store(1);
    QString laterPart;
    const auto findLaterPart = [&] {
        for (const auto& message : controller.agent().listMessages(root.toStdString()))
            for (const auto& part : message.parts)
                if (const auto* text = std::get_if<MaiTextPart>(&part.body))
                    if (text->text == "Root after question") laterPart = QString::fromStdString(part.id);
        return !laterPart.isEmpty() && view->contains(laterPart);
    };
    QTRY_VERIFY(findLaterPart());
    QVERIFY(view->itemRect(questionItem).top() < view->itemRect(laterPart).top());
    for (const auto* quote : CreatorMessageRowTestHelpers::ownerRows(panel))
        QVERIFY(quote->property("messageId").toString() != QString::fromStdString(question.messageId));
    auto* editor = panel.findChild<QTextEdit*>();
    editor->setPlainText(QStringLiteral("Continue"));
    panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"))->click();
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    for (int i = 0; i < 3; ++i) panel.openSession(controller.createSession(QDir::currentPath()));
    panel.openSession(root);
    QVERIFY(view->itemRect(questionItem).top() < view->itemRect(laterPart).top());
}

void AgentPanelSessionTest::nestedQuestionsFollowOrderAndReleaseAfterCancellation() {
    class NestedModel final : public MaiModelClient {
    public:
        MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            if (calls_++ < 2) {
                if (sink.onToolCall)
                    sink.onToolCall({"nested-question", "question", R"({"question":"Nested fixture question"})"});
            } else if (sink.onText)
                sink.onText("done");
            return {};
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }

    private:
        std::atomic<int> calls_{0};
    };
    AgentController controller(std::make_unique<NestedModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString root = controller.createSession(QDir::currentPath());
    panel.openSession(root);
    const auto child = controller.agent().spawnSubAgent(root.toStdString(), "child-reviewer", "Ask first");
    QVERIFY(child);
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    const auto first = controller.pendingQuestions().front();
    const auto nested = controller.agent().spawnSubAgent(first.sessionId, "nested-reviewer", "Ask second");
    QVERIFY(nested);
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(2));
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    // A Core gate can precede its queued UI projection. Answer only after both
    // questions are visible and distinguishable by their actual owner.
    QTRY_VERIFY(view->contains(QString::fromStdString(first.partId) + QStringLiteral("-question")));
    QTRY_VERIFY(selectedDocumentText(*view).contains(QString::fromStdString(nested.value())));
    editor->setPlainText(QStringLiteral("First answer"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QCOMPARE(controller.pendingQuestions().front().sessionId, nested.value());
    QTRY_VERIFY(view->contains(QString::fromStdString(first.partId) + QStringLiteral("-answer")));
    const auto cancelled =
        controller.interrupt(QString::fromStdString(nested.value()),
                             QString::fromStdString(controller.agent().activeTurnId(nested.value())));
    QVERIFY(cancelled);
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    editor->setPlainText(QStringLiteral("A new ordinary root message"));
    send->click();
    controller.agent().waitIdle();
    QVERIFY(editor->toPlainText().isEmpty());
    QCOMPARE(controller.agent().listMessages(root.toStdString()).size(), std::size_t(2));
}

void AgentPanelSessionTest::rootQuestionAfterSteeringKeepsItsPartPosition() {
    class SteeredQuestionModel final : public MaiModelClient {
    public:
        std::atomic<bool> sawQueuedInput{false};
        MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            const int call = calls_++;
            if (call == 0 && sink.onToolCall) {
                sink.onToolCall({"held-root", "progress_probe_x", "{}"});
                sink.onToolCall({"ask-root", "question", R"({"question":"Root question after queued input"})"});
            } else if (call == 1 && sink.onToolCall) {
                // 补充会使旧的未执行问题取消；模型看到补充后再决定是否重新提问。
                for (const auto& message : request.messages)
                    if (message.role == MaiModelRole::User && message.content == "Queued root instruction")
                        sawQueuedInput = true;
                sink.onToolCall(
                    {"replanned-root-question", "question", R"({"question":"Root question after queued input"})"});
            } else if (sink.onText)
                sink.onText("done");
            return {};
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }

    private:
        std::atomic<int> calls_{0};
    };
    auto progress = std::make_shared<IntermediateProgressState>();
    auto model = std::make_unique<SteeredQuestionModel>();
    auto* observed = model.get();
    AgentController controller(std::move(model), QString(), [progress](MaiToolRegistry& tools) {
        tools.add(std::make_unique<IntermediateProgressTool>(progress, 1));
    });
    struct ReleaseOnExit {
        std::shared_ptr<IntermediateProgressState> state;
        ~ReleaseOnExit() {
            state->released.store(1);
        }
    } release{progress};
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString root = controller.createSession(QDir::currentPath());
    panel.openSession(root);
    QVERIFY(controller.sendPrompt(root, QStringLiteral("Run steered question fixture")));
    QTRY_COMPARE(progress->entered.load(), 1);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    editor->setPlainText(QStringLiteral("Queued root instruction"));
    send->click();
    const auto recent = controller.agent().listMessagesPage(root.toStdString(), {}, 1);
    QVERIFY(!recent.empty() && recent.front().role == MaiRole::User);
    const QString userItem = QString::fromStdString(recent.front().id);
    progress->released.store(1);
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QVERIFY(observed->sawQueuedInput.load());
    bool canceledOriginalQuestion = false;
    for (const auto& message : controller.agent().listMessages(root.toStdString()))
        for (const auto& part : message.parts)
            if (const auto* tool = std::get_if<MaiToolPart>(&part.body))
                canceledOriginalQuestion |= tool->callId == "ask-root" && tool->state == MaiToolState::Canceled;
    QVERIFY(canceledOriginalQuestion);
    const QString questionItem =
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question");
    auto* view = panel.findChild<MarkdownView*>();
    QTRY_VERIFY(view->contains(questionItem));
    QVERIFY(view->itemRect(questionItem).top() > view->itemRect(userItem).top());
    editor->setPlainText(QStringLiteral("Continue"));
    send->click();
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    for (int i = 0; i < 3; ++i) panel.openSession(controller.createSession(QDir::currentPath()));
    panel.openSession(root);
    QVERIFY(view->itemRect(questionItem).top() > view->itemRect(userItem).top());
}

void AgentPanelSessionTest::questionAnswerOnVerifiedRestoredPageKeepsItsOwner() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(800, 550);
    panel.show();
    const QString session = controller.createSession(QDir::currentPath());
    QSignalSpy ready(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(session);
    QTRY_VERIFY(!ready.empty());
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && send && view);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    const auto question = controller.pendingQuestions().front();
    const QString item = QString::fromStdString(question.partId) + QStringLiteral("-question");
    QTRY_VERIFY(view->contains(item));
    const QString other = controller.createSession(QDir::currentPath());
    ready.clear();
    panel.openSession(other);
    QTRY_VERIFY(!ready.empty() && ready.last().at(0).toString() == other);
    QVERIFY(!view->contains(item));
    QCOMPARE(controller.pendingQuestions().front().id, question.id);
    ready.clear();
    panel.openSession(session);
    QTRY_VERIFY(!ready.empty() && ready.last().at(0).toString() == session);
    QVERIFY(view->contains(item));
    QCOMPARE(controller.pendingQuestions().front().id, question.id);
    editor->setPlainText(QStringLiteral("A"));
    send->click();
    QTRY_VERIFY(controller.pendingQuestions().empty());
    controller.agent().waitIdle();
    QTRY_VERIFY(view->contains(QString::fromStdString(question.partId) + QStringLiteral("-answer")));
}

void AgentPanelSessionTest::pendingQuestionIsRestoredOnlyInItsSession() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(800, 550);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    QTRY_VERIFY(editor->placeholderText().isEmpty());
    QCOMPARE(send->text(), QString());
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QVERIFY(!send->icon().isNull());

    // An empty hint is no longer a signal that asynchronous restoration has finished.
    QSignalSpy ready(&panel, &AgentChatPanel::historyPageReady);
    const auto other = controller.createSession(QDir::currentPath());
    panel.openSession(other);
    QTRY_VERIFY(!ready.empty() && ready.last().at(0).toString() == other);
    QVERIFY(editor->placeholderText().isEmpty());
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    ready.clear();
    panel.openSession(session);
    QTRY_VERIFY(!ready.empty() && ready.last().at(0).toString() == session);
    QVERIFY(editor->placeholderText().isEmpty());
    QCOMPARE(send->text(), QString());
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    editor->setPlainText(QStringLiteral("A"));
    send->click();
    QTRY_VERIFY(controller.pendingQuestions().empty());
    controller.agent().waitIdle();
}

// A resolved question must release the ordinary composer. Keep a draft written
// while waiting, and exercise the actual Stop/Send controls without a provider.
void AgentPanelSessionTest::stoppedQuestionReleasesComposerWithoutLosingDraft() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 650);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY(editor && send && stop);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    editor->setPlainText(QStringLiteral("Which workspace is active now?"));
    stop->click();
    controller.agent().waitIdle();
    QVERIFY(controller.pendingQuestions().empty());
    // Send retains the same normal label while a question is pending. Wait for
    // the actual terminal UI event, not that now-identical label, before resend.
    QTRY_VERIFY(!stop->isVisible());
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QVERIFY(editor->placeholderText().isEmpty());
    QCOMPARE(editor->toPlainText(), QStringLiteral("Which workspace is active now?"));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("question-stopped-draft-preserved")));
    send->click();
    controller.agent().waitIdle();
    QCOMPARE(editor->toPlainText(), QString());
    int userMessages = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++userMessages;
    QCOMPARE(userMessages, 2);
}

// Answers may come from another endpoint. Core events must clear this panel's
// stale route even though this panel did not submit or consume the answer draft.
void AgentPanelSessionTest::externalQuestionAnswerReleasesComposerWithoutLosingDraft() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 650);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor && send);
    QSignalSpy answered(&controller, &AgentController::questionAnswered);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    const auto question = controller.pendingQuestions().front();
    editor->setPlainText(QStringLiteral("Keep this unsent draft"));
    QVERIFY(controller.agent().submit(MaiReplyQuestion{question.id, "A"}));
    controller.agent().waitIdle();
    QTRY_COMPARE(answered.count(), 1);
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep this unsent draft"));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("question-external-answer-draft-preserved")));
}

// Resolve in Core before queued GUI events arrive. An expired answer must stay
// a draft; it must neither repeat raw NotFound notices nor become a new prompt
// implicitly. A deliberate subsequent Send is the ordinary message action.
void AgentPanelSessionTest::expiredQuestionKeepsDraftUntilExplicitResend() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 650);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && send && view);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    const auto question = controller.pendingQuestions().front();
    editor->setPlainText(QStringLiteral("My answer draft"));
    QVERIFY(controller.agent().submit(MaiReplyQuestion{question.id, "A"}));
    controller.agent().waitIdle();
    // No processEvents/QTRY between settlement and this click: it is a real
    // submission against a panel whose cached question has just become stale.
    send->click();
    QCOMPARE(editor->toPlainText(), QStringLiteral("My answer draft"));
    view->selectAll();
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(
        QStringLiteral("question is no longer pending")));
    view->clearSelection();
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    int userMessages = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++userMessages;
    QCOMPARE(userMessages, 1);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("question-expired-draft-preserved")));
    send->click();
    controller.agent().waitIdle();
    QCOMPARE(editor->toPlainText(), QString());
    userMessages = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++userMessages;
    QCOMPARE(userMessages, 2);
}

void AgentPanelSessionTest::composerDraftsStayInTheirSessions() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* editor = harness.panel->findChild<QTextEdit*>();
    QVERIFY(editor != nullptr);
    editor->setPlainText(QStringLiteral("unsent in first session"));
    harness.panel->openSession(harness.other);
    QCOMPARE(editor->toPlainText(), QString());
    editor->setPlainText(QStringLiteral("unsent in second session"));
    harness.panel->openSession(harness.mine);
    QCOMPARE(editor->toPlainText(), QStringLiteral("unsent in first session"));
    harness.panel->openSession(harness.other);
    QCOMPARE(editor->toPlainText(), QStringLiteral("unsent in second session"));
}

void AgentPanelSessionTest::waitingIndicatorSurvivesSwitchingAwayAndBack() {
    auto model = std::make_unique<DelayedFirstChunkModel>(true);
    DelayedFirstChunkModel* delayed = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    editor->setPlainText(QStringLiteral("long-running request"));
    send->click();
    QTRY_VERIFY(delayed->entered());
    panel.openSession(controller.createSession(QDir::currentPath()));
    panel.openSession(session);
    auto hasVisibleThinking = [&panel] {
        for (QWidget* card : panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard"))) {
            if (card->isVisible()) return true;
        }
        return false;
    };
    QVERIFY2(hasVisibleThinking(), "The active session must show its waiting state immediately");
    delayed->release();
    controller.agent().waitIdle();
}

void AgentPanelSessionTest::reasoningStatusSurvivesSwitchBeforeCheckpoint() {
    auto model = std::make_unique<PartialReasoningModel>();
    PartialReasoningModel* controlled = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(QDir::currentPath());
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    QSignalSpy reasoning(&controller, &AgentController::reasoningDelta);
    editor->setPlainText(QStringLiteral("inspect"));
    send->click();
    QTRY_VERIFY(reasoning.count() >= 1);

    panel.openSession(controller.createSession(QDir::currentPath()));
    panel.openSession(session);
    QWidget* card = nullptr;
    for (QWidget* item : panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard"))) {
        if (item->isVisible()) card = item;
    }
    QVERIFY(card != nullptr);
    auto* status = card->findChild<QLabel*>();
    QVERIFY(status != nullptr);
    QVERIFY(status->text().startsWith(QStringLiteral("正在执行")));
    QVERIFY(status->text().contains(QStringLiteral("，任务总耗时")));
    QVERIFY(card->findChild<QLabel*>(QStringLiteral("agentThinkingBody")) == nullptr);
    controlled->release.store(true);
    controller.agent().waitIdle();
}

// 模型首包延迟时，发送后的等待状态仍要立即可见。
void AgentPanelSessionTest::waitingIndicatorAppearsBeforeFirstModelChunk() {
    auto model = std::make_unique<DelayedFirstChunkModel>(true, 1);
    DelayedFirstChunkModel* delayed = model.get();
    AgentController controller(std::move(model), QString());
    const QString session = controller.createSession(QDir::currentPath());
    QVERIFY(controller.sendPrompt(session, QStringLiteral("previous question")));
    controller.agent().waitIdle();
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(session);

    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    editor->setPlainText(QStringLiteral("你好"));
    QElapsedTimer timer;
    timer.start();
    QTest::mouseClick(send, Qt::LeftButton);
    qInfo() << "Agent prompt UI submit elapsed ms:" << timer.elapsed();

    QTRY_VERIFY(delayed->entered());
    qInfo() << "Agent request reached model stream after ms:" << timer.elapsed();
    auto* waiting = panel.findChild<QWidget*>(QStringLiteral("agentThinkingCard"));
    QVERIFY2(waiting != nullptr, "The waiting indicator must appear before the model sends data");
    QVERIFY(waiting->isVisible());

    delayed->release();
    controller.agent().waitIdle();
    QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard")).isEmpty());
}

void AgentPanelSessionTest::waitingIndicatorClearsWhenModelHasNoReasoning() {
    auto model = std::make_unique<DelayedFirstChunkModel>(false);
    DelayedFirstChunkModel* delayed = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(controller.createSession(QDir::currentPath()));

    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    editor->setPlainText(QStringLiteral("你好"));
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_VERIFY(delayed->entered());
    QVERIFY(panel.findChild<QWidget*>(QStringLiteral("agentThinkingCard")) != nullptr);

    delayed->release();
    controller.agent().waitIdle();
    QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard")).isEmpty());
    QVERIFY(panel.findChild<MarkdownView*>()->itemCount() >= 2);
}

// 思考流可很长；执行时只有短状态，完成后不保留思考正文。
void AgentPanelSessionTest::thinkingContentNeverRendersLiveOrAfterRestore() {
    class ReasoningModel final : public MaiModelClient {
    public:
        MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                        const std::atomic<bool>& cancel) override {
            (void)request;
            (void)cancel;
            if (sink.onReasoning) {
                for (int i = 0; i < 20; ++i) sink.onReasoning("想一想，这段思考内容不应进入界面布局。");
            }
            if (sink.onText) sink.onText("回答完了。");
            return {};
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }
    };

    AgentController controller(std::make_unique<ReasoningModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString mine = controller.createSession(QDir::currentPath());
    panel.openSession(mine);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    editor->setPlainText(QStringLiteral("问点什么"));
    QTest::mouseClick(send, Qt::LeftButton);

    controller.agent().waitIdle();
    // A fast answer can finish before the prompt row is mounted. The
    // absence of a spinner no longer implies that the row batch is ready.
    QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard")).isEmpty());
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view != nullptr);
    view->selectAll();
    QTRY_VERIFY(CreatorMessageRowTestHelpers::documentText(*view).contains(QStringLiteral("回答完了")));
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(QStringLiteral("想一想")));

    const QString other = controller.createSession(QDir::currentPath());
    panel.openSession(other);
    panel.openSession(mine);
    QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard")).isEmpty());
    view->selectAll();
    QTRY_VERIFY(CreatorMessageRowTestHelpers::documentText(*view).contains(QStringLiteral("回答完了")));
    QVERIFY(!CreatorMessageRowTestHelpers::documentText(*view).contains(QStringLiteral("想一想")));
}

void AgentPanelSessionTest::intermediateProgressStaysVisibleAcrossToolsAndHistoryRestore() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString database = directory.filePath(QStringLiteral("progress-fixture.db"));
    QString session;
    QStringList textPartIds;
    const QStringList expectedText{QStringLiteral("Progress A: inspect local inputs."),
                                   QStringLiteral("Progress B: validate observed results."),
                                   QStringLiteral("Final C: both local checks completed.")};
    const auto sequence = [](AgentController& controller, const QString& id) {
        QStringList result;
        for (const MaiMessage& message : controller.agent().listMessages(id.toStdString())) {
            if (message.role != MaiRole::Assistant) continue;
            for (const MaiMessagePart& part : message.parts) {
                if (const auto* text = std::get_if<MaiTextPart>(&part.body))
                    result.append(QString::fromStdString(text->text));
                else if (const auto* tool = std::get_if<MaiToolPart>(&part.body))
                    result.append(QString::fromStdString(tool->callId));
            }
        }
        return result;
    };
    const auto allExpectedParts = [&] {
        return QStringList{expectedText[0], QStringLiteral("X"), expectedText[1], QStringLiteral("Y"), expectedText[2]};
    };
    {
        auto state = std::make_shared<IntermediateProgressState>();
        AgentController controller(std::make_unique<IntermediateProgressModel>(), database,
                                   [state](MaiToolRegistry& tools) {
                                       tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                       tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                                   });
        QVERIFY2(controller.openError().isEmpty(), qPrintable(controller.openError()));
        // 断言中途返回时也释放门控，防止测试清理被未完成的工具阻塞。
        struct ReleaseOnExit {
            std::shared_ptr<IntermediateProgressState> state;
            ~ReleaseOnExit() {
                state->released.store(2);
            }
        } releaseOnExit{state};
        AgentChatPanel panel(controller);
        panel.resize(1000, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        session = controller.createSession(directory.path(), QStringLiteral("Intermediate progress fixture"));
        panel.openSession(session);
        auto* view = panel.findChild<MarkdownView*>();
        QVERIFY(view != nullptr);
        QVERIFY(controller.sendPrompt(session, QStringLiteral("Run two local fixture checks.")));

        QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(selectedDocumentText(*view).contains(expectedText[0]), 5000);
        QVERIFY(controller.agent().isBusy(session.toStdString()));
        QCOMPARE(state->released.load(), 0);
        QCOMPARE(sequence(controller, session), (QStringList{expectedText[0], QStringLiteral("X")}));
        QVERIFY(!selectedDocumentText(*view).contains(expectedText[1]));
        QVERIFY(captureProgressFixture(panel, QStringLiteral("01-tool-x-waiting")));

        state->released.store(1);
        QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(selectedDocumentText(*view).contains(expectedText[1]), 5000);
        QVERIFY(controller.agent().isBusy(session.toStdString()));
        QCOMPARE(sequence(controller, session),
                 (QStringList{expectedText[0], QStringLiteral("X"), expectedText[1], QStringLiteral("Y")}));
        QWidget* firstGroup = nullptr;
        QWidget* secondGroup = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((firstGroup = progressToolGroup(panel, QStringLiteral("progress_probe_x"))) != nullptr,
                                 5000);
        QTRY_VERIFY_WITH_TIMEOUT(
            (secondGroup = progressToolGroup(panel, QStringLiteral("progress_probe_y"))) != nullptr, 5000);
        // 工具 Y 不能折叠进 X 的旧组，跨过已显示的中间正文 B。
        QVERIFY2(firstGroup != secondGroup, "Tool groups must not cross intermediate assistant text.");
        for (QWidget* group : {firstGroup, secondGroup}) {
            auto* summary = group->findChild<QPushButton*>(QStringLiteral("agentToolGroupDisclosure"));
            QVERIFY(summary != nullptr);
            QVERIFY(summary->text().contains(QStringLiteral("工具调用 1 次")));
        }
        for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
            if (message.role == MaiRole::Assistant)
                for (const MaiMessagePart& part : message.parts)
                    if (std::holds_alternative<MaiTextPart>(part.body))
                        textPartIds.append(QString::fromStdString(part.id));
        QCOMPARE(textPartIds.size(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(
            view->itemRect(textPartIds[0]).height() > 0 && view->itemRect(textPartIds[1]).height() > 0, 5000);
        const auto groupTop = [view](QWidget* group) {
            return group->mapTo(view->viewport(), QPoint()).y() + view->verticalScrollBar()->value();
        };
        QVERIFY(view->itemRect(textPartIds[0]).bottom() <= groupTop(firstGroup));
        QVERIFY(groupTop(firstGroup) + firstGroup->height() <= view->itemRect(textPartIds[1]).top());
        QVERIFY(view->itemRect(textPartIds[1]).bottom() <= groupTop(secondGroup));
        QVERIFY(captureProgressFixture(panel, QStringLiteral("02-tool-y-waiting")));

        const QString other = controller.createSession(directory.path(), QStringLiteral("Empty fixture session"));
        panel.openSession(other);
        panel.openSession(session);
        QTRY_VERIFY_WITH_TIMEOUT(selectedDocumentText(*view).contains(expectedText[0]) &&
                                     selectedDocumentText(*view).contains(expectedText[1]),
                                 5000);
        firstGroup = progressToolGroup(panel, QStringLiteral("progress_probe_x"));
        secondGroup = progressToolGroup(panel, QStringLiteral("progress_probe_y"));
        QVERIFY(firstGroup != nullptr && secondGroup != nullptr && firstGroup != secondGroup);

        state->released.store(2);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(selectedDocumentText(*view).contains(expectedText[2]), 5000);
        QCOMPARE(sequence(controller, session), allExpectedParts());
        textPartIds.clear();
        for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
            if (message.role == MaiRole::Assistant)
                for (const MaiMessagePart& part : message.parts)
                    if (std::holds_alternative<MaiTextPart>(part.body))
                        textPartIds.append(QString::fromStdString(part.id));
        QCOMPARE(textPartIds.size(), 3);
        QCOMPARE(QSet<QString>(textPartIds.begin(), textPartIds.end()).size(), 3);
        const QString visible = selectedDocumentText(*view);
        int previous = -1;
        for (const QString& text : expectedText) {
            QCOMPARE(visible.count(text), 1);
            QVERIFY(visible.indexOf(text) > previous);
            previous = visible.indexOf(text);
        }
        QVERIFY(captureProgressFixture(panel, QStringLiteral("03-completed")));
    }
    // 重新构造 controller 和面板，确保恢复的是已关闭重开的 SQLite 数据，非旧视图缓存。
    AgentController restored(std::make_unique<SilentModel>(), database);
    QVERIFY2(restored.openError().isEmpty(), qPrintable(restored.openError()));
    AgentChatPanel panel(restored);
    panel.resize(1000, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view != nullptr);
    QCOMPARE(sequence(restored, session), allExpectedParts());
    QTRY_VERIFY_WITH_TIMEOUT(selectedDocumentText(*view).contains(expectedText[2]), 5000);
    const QString visible = selectedDocumentText(*view);
    for (int i = 0; i < expectedText.size(); ++i) {
        QCOMPARE(visible.count(expectedText[i]), 1);
        QVERIFY(view->contains(textPartIds[i]));
        QVERIFY(view->itemRect(textPartIds[i]).height() > 0);
        if (i > 0) QVERIFY(view->itemRect(textPartIds[i - 1]).bottom() <= view->itemRect(textPartIds[i]).top());
    }
    QWidget* firstGroup = progressToolGroup(panel, QStringLiteral("progress_probe_x"));
    QWidget* secondGroup = progressToolGroup(panel, QStringLiteral("progress_probe_y"));
    QVERIFY(firstGroup != nullptr && secondGroup != nullptr && firstGroup != secondGroup);
    const int firstTop = firstGroup->mapTo(view->viewport(), QPoint()).y() + view->verticalScrollBar()->value();
    const int secondTop = secondGroup->mapTo(view->viewport(), QPoint()).y() + view->verticalScrollBar()->value();
    QVERIFY(view->itemRect(textPartIds[0]).bottom() <= firstTop);
    QVERIFY(firstTop + firstGroup->height() <= view->itemRect(textPartIds[1]).top());
    QVERIFY(view->itemRect(textPartIds[1]).bottom() <= secondTop);
    QVERIFY(secondTop + secondGroup->height() <= view->itemRect(textPartIds[2]).top());
    QVERIFY(captureProgressFixture(panel, QStringLiteral("04-sqlite-restored")));
}

void AgentPanelSessionTest::consecutiveToolsShareDisclosureWithoutChangingReceipts() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto state = std::make_shared<IntermediateProgressState>();
    AgentController controller(std::make_unique<IntermediateProgressModel>(true), QString(),
                               [state](MaiToolRegistry& tools) {
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                               });
    struct ReleaseOnExit {
        std::shared_ptr<IntermediateProgressState> state;
        ~ReleaseOnExit() {
            state->released.store(2);
        }
    } releaseOnExit{state};
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Run adjacent local checks.")));
    QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 1, 5000);
    state->released.store(1);
    QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 2, 5000);
    QWidget* firstGroup = nullptr;
    QWidget* secondGroup = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((firstGroup = progressToolGroup(panel, QStringLiteral("progress_probe_x"))) != nullptr,
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT((secondGroup = progressToolGroup(panel, QStringLiteral("progress_probe_y"))) != nullptr,
                             5000);
    QCOMPARE(firstGroup, secondGroup);
    auto* summary = firstGroup->findChild<QPushButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(summary != nullptr);
    QVERIFY(summary->text().contains(QStringLiteral("工具调用 2 次")));
    state->released.store(2);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QStringList receipts;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        for (const MaiMessagePart& part : message.parts)
            if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                QCOMPARE(tool->state, MaiToolState::Completed);
                receipts.append(QString::fromStdString(tool->callId));
            }
    QCOMPARE(receipts, (QStringList{QStringLiteral("X"), QStringLiteral("Y")}));
}

void AgentPanelSessionTest::pastedImageUsesTheSharedComposerAndReachesTheModel() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("pasted.png"));
    QImage image(32, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath, "PNG"));

    auto model = std::make_unique<CapturingModel>();
    CapturingModel* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString sessionId = controller.createSession(directory.path());
    QVERIFY(controller.setModel(sessionId, QStringLiteral("glm-5.3-flash")));
    panel.openSession(sessionId);

    QTextEdit* editor = panel.findChild<QTextEdit*>();
    QVERIFY(editor != nullptr);
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(imagePath)});
    QApplication::clipboard()->setMimeData(mime);
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_V, Qt::ControlModifier);
    QTRY_VERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QVERIFY(QFile::remove(imagePath));
    const QString otherSession = controller.createSession(directory.path());
    panel.openSession(otherSession);
    QVERIFY(!editor->toPlainText().contains(QChar(0xFFFC)));
    panel.openSession(sessionId);
    QVERIFY(editor->toPlainText().contains(QChar(0xFFFC)));

    QPushButton* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(send != nullptr);
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QTest::mouseClick(send, Qt::LeftButton);
    QVERIFY(finished.wait(15000));

    const MaiModelRequest request = captured->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(request.messages.back().images.size(), std::size_t(1));
    const QString importedPath = QString::fromStdString(request.messages.back().images.front().path);
    QVERIFY(importedPath != imagePath);
    QVERIFY(importedPath.startsWith(directory.path() + QStringLiteral("/ComposerMedia/")));
    QVERIFY(QFileInfo(importedPath).isFile());
    // 思考正文不再占用消息条目；附件与回复仍须可见。
    QVERIFY(panel.findChild<MarkdownView*>()->itemCount() >= 2);
    panel.openSession(sessionId);
    QVERIFY(panel.findChild<MarkdownView*>()->itemCount() >= 2);
}

// Click actual rendered pixels through the window, rather than assuming a
// particular thumbnail control. Both live acceptance and a cold history page
// must open the retained full image without depending on the imported source.
void AgentPanelSessionTest::sentImagesOpenNormalPreviewLiveAndAfterRestore() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString original = directory.filePath(QStringLiteral("owned-sent-image.png"));
    const QString database = directory.filePath(QStringLiteral("agent.sqlite"));
    const QColor color(109, 63, 145);
    QImage image(960, 720, QImage::Format_ARGB32_Premultiplied);
    image.fill(color);
    QVERIFY(image.save(original, "PNG"));
    QString sessionId, retained;
    const auto thumbnail = [color](AgentChatPanel& panel) -> QLabel* {
        for (auto* label : panel.findChildren<QLabel*>()) {
            const QPixmap pixels = label->pixmap();
            if (!pixels.isNull() && pixels.width() >= 100 &&
                pixels.toImage().pixelColor(pixels.width() / 2, pixels.height() / 2) == color)
                return label;
        }
        return nullptr;
    };
    struct PreviewResult { bool opened = false, fullSource = false, pixels = false; };
    const auto open = [&](AgentChatPanel& panel, QLabel* source, bool keyboard,
                          const QString& capture, bool missing = false) {
        PreviewResult result;
        const int outerLoop = QThread::currentThread()->loopLevel();
        QTimer closer;
        closer.setInterval(10);
        connect(&closer, &QTimer::timeout, &panel, [&] {
            for (auto* window : QApplication::topLevelWidgets()) {
                auto* dialog = qobject_cast<ImagePreviewDialog*>(window);
                // Cocoa may expose a native window while show() is still in
                // progress. Close only after exec() has entered its modal loop.
                if (!dialog || !dialog->isVisible() ||
                    QThread::currentThread()->loopLevel() <= outerLoop) continue;
                closer.stop();
                result.opened = true;
                result.fullSource = dialog->sourceImage().size() == image.size();
                const auto pixels = dialog->sourceImage().toImage();
                result.pixels = pixels.pixelColor(pixels.width() / 2, pixels.height() / 2) == color;
                captureAgentFixture(*dialog, capture);
                QTest::keyClick(dialog, Qt::Key_Escape);
                return;
            }
        });
        closer.start();
        if (keyboard) {
            source->parentWidget()->setFocus();
            QTest::keyClick(source->parentWidget(), Qt::Key_Space);
        } else {
            const auto pixels = source->pixmap();
            const QPoint local(source->width() - pixels.width() / 2, source->height() / 2);
            QTest::mouseClick(panel.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                              source->mapTo(&panel, local));
        }
        QElapsedTimer deadline;
        deadline.start();
        while (!result.opened && deadline.elapsed() < 3000) {
            QTest::qWait(10);
            if (missing) {
                auto* view = panel.findChild<MarkdownView*>();
                view->selectAll();
                const bool explained = CreatorMessageRowTestHelpers::documentText(*view).contains(
                    QStringLiteral("图片无法打开"));
                view->clearSelection();
                if (explained) break;
            }
        }
        return result;
    };
    {
        auto model = std::make_unique<CapturingModel>();
        auto* captured = model.get();
        AgentController controller(std::move(model), database);
        AgentChatPanel panel(controller);
        panel.resize(900, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        sessionId = controller.createSession(directory.path(), QStringLiteral("Owned image preview"));
        QVERIFY(controller.setModel(sessionId, QStringLiteral("glm-5.3-flash")));
        panel.openSession(sessionId);
        auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
        QVERIFY(editor);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(original)});
        dropOwnedComposerMime(*editor, mime);
        QTRY_VERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
        QSignalSpy finished(&controller, &AgentController::turnFinished);
        QTest::mouseClick(panel.findChild<QPushButton*>(QStringLiteral("agentSendButton")), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        const auto request = captured->request();
        QVERIFY(!request.messages.empty() && request.messages.back().images.size() == 1);
        retained = QString::fromStdString(request.messages.back().images.front().path);
        QVERIFY(retained != original && QFileInfo(retained).isFile());
        QVERIFY(QFile::remove(original));
        auto* source = thumbnail(panel);
        QTRY_VERIFY((source = thumbnail(panel)) && source->isVisible());
        const auto live = open(panel, source, false, QStringLiteral("sent-image-live-preview"));
        QVERIFY2(live.opened, "Clicking the sent image must open the ordinary enlarged preview");
        QVERIFY(live.fullSource && live.pixels);
        QVERIFY(captureAgentFixture(panel, QStringLiteral("sent-image-thumbnail-after-close")));
    }
    {
        AgentController controller(std::make_unique<SilentModel>(), database);
        AgentChatPanel panel(controller);
        panel.resize(900, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.openSession(sessionId);
        auto* source = thumbnail(panel);
        QTRY_VERIFY((source = thumbnail(panel)) && source->isVisible());
        const auto restored = open(panel, source, false, QStringLiteral("sent-image-history-preview"));
        QVERIFY(restored.opened && restored.fullSource && restored.pixels);
        const auto keyboard = open(panel, source, true, QStringLiteral("sent-image-keyboard-preview"));
        QVERIFY(keyboard.opened && keyboard.fullSource && keyboard.pixels);
        QVERIFY(QFile::remove(retained));
        QVERIFY(!open(panel, source, false, {}, true).opened);
        auto* view = panel.findChild<MarkdownView*>();
        view->selectAll();
        QVERIFY(CreatorMessageRowTestHelpers::documentText(*view).contains(
            QStringLiteral("图片无法打开")));
        view->clearSelection();
        QVERIFY(captureAgentFixture(panel, QStringLiteral("sent-image-missing-source")));
    }
}

void AgentPanelSessionTest::mediaImportDoesNotWaitForUnrelatedGlobalPoolWork() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("pool-blocked.png"));
    QImage image(32, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath, "PNG"));

    auto model = std::make_unique<CapturingModel>();
    CapturingModel* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel, 1000));
    const QString sessionId = controller.createSession(directory.path());
    QVERIFY(controller.setModel(sessionId, QStringLiteral("glm-5.3-flash")));
    panel.openSession(sessionId);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* tray = panel.findChild<QScrollArea*>(QStringLiteral("agentMediaDraftTray"));
    QVERIFY(editor && send && tray);

    struct PoolGate {
        QSemaphore entered;
        QSemaphore release;
    };
    auto gate = std::make_shared<PoolGate>();
    QThreadPool* pool = QThreadPool::globalInstance();
    const int previousMax = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    const QFuture<void> blocker = QtConcurrent::run([gate] {
        gate->entered.release();
        gate->release.acquire();
    });
    // Declare after the panel so an assertion failure releases this test's own
    // worker before panel destruction queues cleanup. Never wait on unrelated
    // global work; restore the original pool capacity on every return path.
    struct RestoreGlobalPool {
        QThreadPool* pool;
        int previousMax;
        std::shared_ptr<PoolGate> gate;
        QFuture<void> blocker;
        ~RestoreGlobalPool() {
            gate->release.release();
            blocker.waitForFinished();
            pool->setMaxThreadCount(previousMax);
        }
    } restoreGlobalPool{pool, previousMax, gate, blocker};
    QVERIFY2(gate->entered.tryAcquire(1, 1000), "The owned global-pool blocker must start before pasting.");
    QVERIFY(!blocker.isFinished());

    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(imagePath)});
    QApplication::clipboard()->setMimeData(mime);
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_V, Qt::ControlModifier);
    qInfo().noquote() << "media-import global-pool after paste: pending=" << mediaImportPendingText(panel)
                      << "active=" << pool->activeThreadCount() << "max=" << pool->maxThreadCount();
    // A shared pool occupied by another long-running job must not leave a local
    // media copy pending. This controlled mechanism is not a live-incident claim.
    QTRY_VERIFY_WITH_TIMEOUT(editor->toPlainText().contains(QChar(0xFFFC)), 1000);
    const auto hasPendingImport = [tray] {
        for (const auto* label : tray->findChildren<QLabel*>())
            if (label->text().startsWith(QStringLiteral("正在导入媒体"))) return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(!hasPendingImport(), 1000);
    QVERIFY(!blocker.isFinished());
    QVERIFY(send->isEnabled());
    QVERIFY(QFile::remove(imagePath));
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY(!blocker.isFinished());
    const MaiModelRequest request = captured->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(request.messages.back().images.size(), std::size_t(1));
    const QString importedPath = QString::fromStdString(request.messages.back().images.front().path);
    QVERIFY(importedPath.startsWith(directory.path() + QStringLiteral("/ComposerMedia/")));
    QVERIFY(QFileInfo(importedPath).isFile());
}

void AgentPanelSessionTest::cancelingMediaImportKeepsTextAndIgnoresLateCompletion() {
    verifyMediaImportTermination(MediaImportTermination::Cancel);
}

void AgentPanelSessionTest::mediaImportDeadlineReleasesTheComposer() {
    verifyMediaImportTermination(MediaImportTermination::Deadline);
}

void AgentPanelSessionTest::cancelingCompletedImportThenDestroyingPanelCleansOwnedCopy() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("completed-before-cancel.png"));
    QImage image(32, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath, "PNG"));
    AgentController controller(std::make_unique<SilentModel>(), QString());
    auto panel = std::make_unique<AgentChatPanel>(controller);
    panel->resize(700, 500);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel.get(), 1000));
    panel->openSession(controller.createSession(directory.path()));
    auto* editor = panel->findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(imagePath)});
    QApplication::clipboard()->setMimeData(mime);
    editor->paste();
    auto* watcher = panel->findChild<QFutureWatcherBase*>(QStringLiteral("agentMediaImportWatcher"));
    auto* cancel = panel->findChild<QPushButton*>(QStringLiteral("agentCancelMediaImports"));
    QVERIFY(watcher && cancel && cancel->isEnabled());
    QSignalSpy deliveredFinished(watcher, &QFutureWatcherBase::finished);
    QElapsedTimer elapsed;
    elapsed.start();
    // Do not pump GUI events or call waitForFinished(): the copy must physically
    // finish on its worker while its GUI completion is still queued. Waiting on
    // the future could instead steal that worker task into this GUI thread.
    while (!watcher->isFinished() && elapsed.elapsed() < 1000)
        QTest::qSleep(5);
    QVERIFY2(watcher->isFinished(), "The owned copy must complete before canceling the queued GUI result.");
    QCOMPARE(deliveredFinished.count(), 0);
    QVERIFY(!editor->toPlainText().contains(QChar(0xFFFC)));
    const QString storage = directory.filePath(QStringLiteral("ComposerMedia"));
    const QStringList importedDirectories = QDir(storage).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    QCOMPARE(importedDirectories.size(), 1);
    const QString ownedDirectory = QDir(storage).filePath(importedDirectories.front());
    QVERIFY(QFileInfo(QDir(ownedDirectory).filePath(QFileInfo(imagePath).fileName())).isFile());
    // Cancel and destroy without an intervening event loop. Cleanup must not
    // depend on the panel receiving the already-queued watcher completion.
    cancel->click();
    panel.reset();
    QVERIFY(QFileInfo(imagePath).isFile());
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(ownedDirectory), 1000);
    QVERIFY(QFileInfo(imagePath).isFile());
}

void AgentPanelSessionTest::pastedVideoDraftSurvivesSessionSwitchAndReachesModel() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString videoPath = directory.filePath(QStringLiteral("clip sample.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_VIDEO_FIXTURE), videoPath));
    auto model = std::make_unique<CapturingModel>();
    CapturingModel* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(900, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString sessionId = controller.createSession(directory.path());
    panel.openSession(sessionId);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    auto* attach = panel.findChild<QPushButton*>(QStringLiteral("agentAttachMediaButton"));
    QVERIFY(attach);
    QVERIFY(attach->menu());
    const auto actions = attach->menu()->actions();
    QVERIFY(std::any_of(actions.cbegin(), actions.cend(),
                        [](const QAction* action) { return action->text() == QStringLiteral("打开摄像头拍照"); }));
    QVERIFY(std::any_of(actions.cbegin(), actions.cend(),
                        [](const QAction* action) { return action->text() == QStringLiteral("播放本地音乐"); }));
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(videoPath)});
    QApplication::clipboard()->setMimeData(mime);
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_V, Qt::ControlModifier);
    QTRY_VERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QCOMPARE(editor->placeholderText(), QStringLiteral("添加说明（可选）"));
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(QStringLiteral("\n请处理这个视频"));
    const QString other = controller.createSession(directory.path());
    panel.openSession(other);
    QVERIFY(!editor->toPlainText().contains(QChar(0xFFFC)));
    panel.openSession(sessionId);
    QVERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QVERIFY(editor->toPlainText().contains(QStringLiteral("请处理这个视频")));
    auto* tray = panel.findChild<QScrollArea*>(QStringLiteral("agentMediaDraftTray"));
    QVERIFY(tray);
    QTRY_VERIFY(tray->isVisible());
    QTRY_VERIFY(editor->mapTo(&panel, QPoint(0, editor->height())).y() <= panel.height());
    QString previewed;
    panel.setOpenVideoCallback([&previewed](const QString& path, const QStringList&) { previewed = path; });
    auto* preview = tray->findChild<QPushButton*>(QStringLiteral("agentDraftVideoPreview"));
    QVERIFY(preview);
    QTest::mouseClick(preview, Qt::LeftButton);
    QVERIFY(previewed != videoPath);
    QVERIFY(QFileInfo(previewed).isFile());
    auto* remove = tray->findChild<QPushButton*>(QStringLiteral("agentRemoveDraftMedia"));
    QVERIFY(remove);
    QTest::mouseClick(remove, Qt::LeftButton);
    QTRY_VERIFY(!tray->isVisible());
    QVERIFY(!editor->toPlainText().contains(QChar(0xFFFC)));
    QTRY_VERIFY(!QFileInfo(previewed).exists());
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_V, Qt::ControlModifier);
    QTRY_VERIFY(tray->isVisible());
    QTRY_VERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QVERIFY(QFile::remove(videoPath));
    const QByteArray capture = qgetenv("MAICHAT_TEST_CAPTURE_PATH");
    if (!capture.isEmpty()) {
        QTest::qWait(700);
        QVERIFY(panel.grab().save(QString::fromUtf8(capture)));
    }
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(send);
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QTest::mouseClick(send, Qt::LeftButton);
    QVERIFY(finished.wait(15000));
    const MaiModelRequest request = captured->request();
    QVERIFY(!request.messages.empty());
    QVERIFY(QString::fromStdString(request.messages.back().content).contains(QStringLiteral("请处理这个视频")));
    const auto messages = controller.agent().listMessages(sessionId.toStdString());
    QString storedPath;
    for (const MaiMessage& message : messages)
        for (const MaiMessagePart& part : message.parts)
            if (const auto* video = std::get_if<MaiVideoPart>(&part.body))
                storedPath = QString::fromStdString(video->path);
    QVERIFY(!storedPath.isEmpty());
    QVERIFY(storedPath != videoPath);
    QVERIFY(storedPath.startsWith(directory.path() + QStringLiteral("/ComposerMedia/")));
    QVERIFY(QFileInfo(storedPath).isFile());
    QVERIFY(QString::fromStdString(request.messages.back().content).contains(storedPath));
    qInfo("owned_sent_video persisted_video=1 file_exists=%d shared_buttons_before_delivery=%lld",
          QFileInfo(storedPath).isFile() ? 1 : 0,
          qint64(panel.findChildren<QPushButton*>(QStringLiteral("messageVideoButton")).size()));
    QTRY_VERIFY(panel.findChild<QPushButton*>(QStringLiteral("messageVideoButton")));
    panel.openSession(sessionId);
    QTRY_VERIFY(panel.findChild<QPushButton*>(QStringLiteral("messageVideoButton")));
    panel.openSession(other);
    QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_VIDEO_FIXTURE), videoPath));
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_V, Qt::ControlModifier);
    QTRY_VERIFY(tray->isVisible());
    QTRY_VERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QSignalSpy mediaOnlyFinished(&controller, &AgentController::turnFinished);
    QTest::mouseClick(send, Qt::LeftButton);
    QVERIFY(mediaOnlyFinished.wait(15000));
    bool mediaOnly = false;
    for (const MaiMessage& message : controller.agent().listMessages(other.toStdString())) {
        if (message.role != MaiRole::User || !message.text().empty()) continue;
        for (const MaiMessagePart& part : message.parts)
            if (std::get_if<MaiVideoPart>(&part.body)) mediaOnly = true;
    }
    QVERIFY(mediaOnly);
}

void AgentPanelSessionTest::videoImportFinishesInItsOriginalSession() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString videoPath = directory.filePath(QStringLiteral("large-video.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_VIDEO_FIXTURE), videoPath));
    QFile large(videoPath);
    QVERIFY(large.open(QIODevice::ReadWrite));
    QVERIFY(large.resize(32 * 1024 * 1024));
    large.close();
    AgentController controller(std::make_unique<SilentModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(900, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString first = controller.createSession(directory.path());
    const QString second = controller.createSession(directory.path());
    panel.openSession(first);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(videoPath)});
    QApplication::clipboard()->setMimeData(mime);
    QElapsedTimer elapsed;
    elapsed.start();
    editor->setFocus();
    QTest::keyClick(editor, Qt::Key_V, Qt::ControlModifier);
    QVERIFY2(elapsed.elapsed() < 1000, "Import must not copy a large video on the UI thread");
    panel.openSession(second);
    QCOMPARE(panel.sessionId(), second);
    QVERIFY(!editor->toPlainText().contains(QChar(0xFFFC)));
    QTRY_VERIFY_WITH_TIMEOUT(
        QDir(directory.filePath(QStringLiteral("ComposerMedia"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() ==
            1,
        15000);
    QTest::qWait(100);
    panel.openSession(first);
    QTRY_VERIFY_WITH_TIMEOUT(editor->toPlainText().contains(QChar(0xFFFC)), 15000);
    QVERIFY(!panel.findChild<QScrollArea*>(QStringLiteral("agentMediaDraftTray"))->isHidden());
}

void AgentPanelSessionTest::unconfiguredModelOpensConfigurationInsteadOfFailingTurn() {
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    harness.panel->setModelLabel(QStringLiteral("未配置模型"));
    QSignalSpy requested(harness.panel.get(), &AgentChatPanel::modelConfigurationRequested);
    auto* editor = harness.panel->findChild<QTextEdit*>();
    QVERIFY(editor != nullptr);
    editor->setPlainText(QStringLiteral("你好"));
    QPushButton* send = harness.sendButton();
    QVERIFY(send != nullptr);
    QTest::mouseClick(send, Qt::LeftButton);

    QCOMPARE(requested.count(), 1);
    QCOMPARE(editor->toPlainText(), QStringLiteral("你好"));
}

void AgentPanelSessionTest::recoverableCredentialSendOwnsOnePromptAndStopPreservesNextDraft() {
    AgentController::ModelConfig config;
    config.modelName = QStringLiteral("deepseek-flash");
    // No provider can be contacted: the selected key remains empty and the
    // worker acquisition below exits only after the ordinary Stop cancellation.
    config.deepseekBaseUrl = QStringLiteral("http://127.0.0.1:1/owned-never-sent");
    config.accountModelKeyProvider = [](const QString&) { return QString(); };
    std::atomic<bool> entered{false};
    std::atomic<int> acquisitions{0};
    config.accountModelCredentialAcquirer = [&](const QString& provider, const std::atomic<bool>& cancel) {
        if (provider != QStringLiteral("deepseek")) return false;
        acquisitions.fetch_add(1);
        entered.store(true);
        while (!cancel.load()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return false;
    };
    AgentController controller(config, QString());
    AgentChatPanel panel(controller);
    panel.resize(700, 500);
    const QString session = controller.createSession(QDir::currentPath());
    QVERIFY(!session.isEmpty());
    panel.openSession(session);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* chip = panel.findChild<QPushButton*>(QStringLiteral("agentModelChip"));
    QVERIFY(chip);
    QTRY_COMPARE_WITH_TIMEOUT(chip->text(), QStringLiteral("deepseek-flash"), 5000);
    AgentController::SessionModelConfiguration selected;
    QVERIFY(controller.sessionModelConfiguration(session, selected));
    QVERIFY(!selected.configured);
    QVERIFY(selected.credentialAcquisitionAvailable);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY(editor && send && stop);
    QSignalSpy configurationRequests(&panel, &AgentChatPanel::modelConfigurationRequested);
    QSignalSpy userMessages(&controller, &AgentController::userMessageAdded);
    QSignalSpy failures(&controller, &AgentController::turnFailed);
    const auto diagnose = qScopeGuard([&] {
        if (!entered.load())
            qWarning("owned_auth_panel_probe send_enabled=%d editor_enabled=%d configured=%d recoverable=%d "
                     "config_requests=%d user_messages=%d failures=%d busy=%d error=%s",
                     send->isEnabled(), editor->isEnabled(), selected.configured,
                     selected.credentialAcquisitionAvailable, int(configurationRequests.count()), int(userMessages.count()),
                     int(failures.count()), controller.agent().isBusy(session.toStdString()),
                     qPrintable(failures.isEmpty() ? controller.lastError() : failures.last().value(1).toString()));
    });
    editor->setPlainText(QStringLiteral("owned original unsent prompt"));
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(entered.load(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(userMessages.count(), 1, 5000);
    QCOMPARE(acquisitions.load(), 1);
    QCOMPARE(configurationRequests.count(), 0);
    QVERIFY(editor->toPlainText().isEmpty());
    editor->setPlainText(QStringLiteral("owned next draft must survive Stop"));
    stop->click();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned next draft must survive Stop"));
    QCOMPARE(panel.sessionId(), session);
    QCOMPARE(userMessages.count(), 1);
    QVERIFY(controller.sessionModelConfiguration(session, selected));
    QCOMPARE(selected.model, QStringLiteral("deepseek-flash"));
    QVERIFY(!selected.configured);
}

void AgentPanelSessionTest::desktopAgentSuppliesMarkdownSystemPrompt() {
    auto model = std::make_unique<CapturingModel>();
    CapturingModel* observer = model.get();
    AgentController controller(std::move(model), QString());
    const QString sessionId = controller.createSession(QDir::currentPath());
    QVERIFY(controller.sendPrompt(sessionId, QStringLiteral("show repositories")));
    controller.agent().waitIdle();

    const MaiModelRequest request = observer->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(request.messages.front().role, MaiModelRole::User);
    // 核对普通 Desktop 工厂的实际模型请求，费用暂停不应误伤本地工具或其它视频专家。
    const auto hasTool = [&request](const std::string& name) {
        return std::any_of(request.tools.begin(), request.tools.end(),
                           [&name](const MaiToolSpec& tool) { return tool.name == name; });
    };
    QVERIFY(!hasTool("wan_video"));
    for (const char* image : {"wan_image", "kling_bailian_image", "minimax_image", "glm_image", "seedream_image"})
        QVERIFY2(!hasTool(image), image);
    QVERIFY(!hasTool("kling_bailian_video"));
    QVERIFY(!hasTool("minimax_video"));
    QVERIFY(!hasTool("file_read"));
    QVERIFY(hasTool("apply_patch"));
    QVERIFY(hasTool("exec_command"));
    const QString prompt = QString::fromStdString(request.baseInstructions);
    QVERIFY(
        prompt.contains(QStringLiteral("Paid image and video generation is temporarily disabled to control costs.")));
    QVERIFY(!prompt.contains(QStringLiteral("Other listed video models are separate")));
    QVERIFY(!prompt.contains(QStringLiteral("For Kling video, use")));
    QVERIFY(!prompt.contains(QStringLiteral("wan_video mode=")));
    QVERIFY(!prompt.contains(QStringLiteral("For Kling images use")));
    QVERIFY(!prompt.contains(QStringLiteral("For MiniMax images use")));
    QVERIFY(!prompt.contains(QStringLiteral("for Wan images use")));
    QVERIFY(prompt.contains(QStringLiteral("GitHub Flavored Markdown")));
    QVERIFY(prompt.contains(QStringLiteral("table row")));
    QVERIFY(prompt.contains(QStringLiteral("delimiter row")));
    QVERIFY(prompt.contains(QStringLiteral("ask the user to choose")));
    QVERIFY(prompt.contains(QStringLiteral("A model choice is")));
    QVERIFY(prompt.contains(QStringLiteral("Classify an input rejection")));
    QVERIFY(prompt.contains(QStringLiteral("FFmpeg/OpenCV edit")));
    QVERIFY(prompt.contains(QStringLiteral("FFmpeg oil-paint-style derivative")));
    QVERIFY(prompt.contains(QStringLiteral("explicitly forbids a recognizable real-person")));
}

void AgentPanelSessionTest::composerMatchesImLayoutAndUsesEmbeddedSendAction() {
    Harness harness;
    harness.panel->resize(1200, 700);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));

    auto* editor = harness.panel->findChild<ComposerTextEdit*>();
    auto* card = harness.panel->findChild<QWidget*>(QStringLiteral("agentComposerCard"));
    auto* directory = harness.panel->findChild<QLabel*>(QStringLiteral("agentWorkingDirectory"));
    auto* policy = harness.panel->findChild<QPushButton*>(QStringLiteral("agentApprovalPolicy"));
    auto* model = harness.panel->findChild<QPushButton*>(QStringLiteral("agentModelChip"));
    auto* more = harness.panel->findChild<QPushButton*>(QStringLiteral("agentMoreActions"));
    auto* send = harness.panel->findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(policy != nullptr);
    QVERIFY(model != nullptr);
    QVERIFY(more != nullptr);
    QVERIFY(send != nullptr);
    QCOMPARE(card, nullptr);
    QCOMPARE(directory, nullptr);
    QCOMPARE(send->parentWidget(), editor);
    QCOMPARE(send->text(), QString());
    QVERIFY(!send->icon().isNull());
    QCOMPARE(send->size(), QSize(UiZoom::s(36), UiZoom::s(36)));
    QVERIFY(editor->rect().contains(send->geometry().topLeft()));
    QVERIFY(editor->rect().contains(send->geometry().bottomRight()));
    QVERIFY(harness.panel->findChild<QPushButton*>(QStringLiteral("agentAttachImage")) == nullptr);
    QVERIFY(editor->width() >= harness.panel->width() - UiZoom::s(60));
    QVERIFY(editor->styleSheet().contains(QStringLiteral("border:1px solid")));
    QVERIFY(!editor->isAncestorOf(model));
    QVERIFY(!editor->isAncestorOf(policy));
    QVERIFY(more->menu() == nullptr);
    QVERIFY(!model->isVisible());
    QVERIFY(!policy->isVisible());
    auto* actions = harness.panel->findChild<QWidget*>(QStringLiteral("agentActionPanel"));
    QVERIFY(actions != nullptr);
    QVERIFY(actions->findChild<QPushButton*>(QStringLiteral("agentEffortSection")) != nullptr);
    QVERIFY(actions->findChild<QPushButton*>(QStringLiteral("agentPolicySection")) != nullptr);
    QVERIFY(actions->findChild<QPushButton*>(QStringLiteral("agentClearConversation")) != nullptr);
    QVERIFY(policy->menu() != nullptr);
    QVERIFY(policy->menu()->styleSheet().contains(QStringLiteral("QMenu::item:selected")));
    QCOMPARE(policy->menu()->actions().size(), 3);
    QCOMPARE(policy->menu()->actions()[0]->text(), QStringLiteral("请求批准"));
    QCOMPARE(policy->menu()->actions()[1]->text(), QStringLiteral("帮我批准"));
    QCOMPARE(policy->menu()->actions()[2]->text(), QStringLiteral("完全访问"));
}

void AgentPanelSessionTest::composerTextMimeUsesOnlyLiteralText_data() {
    QTest::addColumn<QString>("format");
    for (const char* format : {"plain", "html", "markdown", "qrichtext", "markdown-only", "html-only"})
        QTest::newRow(format) << QString::fromLatin1(format);
}

void AgentPanelSessionTest::composerTextMimeUsesOnlyLiteralText() {
    QFETCH(QString, format);
    MimeComposer editor;
    QMimeData mime;
    const QString text = ownedComposerText();
    // text/markdown 排第一时，Qt 6.12 默认解析分支会绕过 acceptRichText。
    if (format.startsWith(QStringLiteral("markdown"))) mime.setData("text/markdown", text.toUtf8());
    if (format == QStringLiteral("html") || format == QStringLiteral("html-only")) mime.setHtml(ownedComposerHtml());
    if (format == QStringLiteral("qrichtext")) mime.setData("application/x-qrichtext", ownedComposerHtml().toUtf8());
    if (!format.endsWith(QStringLiteral("-only"))) mime.setText(text);
    editor.insertFromMimeData(&mime);
    const QString expected = format == QStringLiteral("html-only") ? QString() : text;
    QCOMPARE(editor.toPlainText(), expected);
    QCOMPARE(editor.canInsertFromMimeData(&mime), format != QStringLiteral("html-only"));
    for (QTextBlock block = editor.document()->begin(); block.isValid(); block = block.next()) {
        QCOMPARE(block.blockFormat().background().style(), Qt::NoBrush);
        for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
            const QTextCharFormat style = fragment.fragment().charFormat();
            QCOMPARE(style.background().style(), Qt::NoBrush);
            QVERIFY(!style.isAnchor());
            QVERIFY(!style.font().bold());
            QVERIFY(style.foreground().color() != QColor(QStringLiteral("#c5c5c5")));
        }
    }
    if (!expected.isEmpty()) {
        editor.undo();
        QVERIFY(editor.toPlainText().isEmpty());
        editor.redo();
        QCOMPARE(editor.toPlainText(), expected);
    }
}

void AgentPanelSessionTest::composerMimeHandlerAndInlineImagesKeepTheirExistingPath() {
    MimeComposer editor;
    editor.setPlainText(QStringLiteral("existing draft"));
    QImage image(4, 3, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QMimeData mime;
    mime.setImageData(image);
    mime.setHtml(ownedComposerHtml());
    int calls = 0;
    bool originalMime = false;
    QImage handledImage;
    editor.setMimeHandler([&](const QMimeData* original) {
        ++calls;
        originalMime = original == &mime;
        handledImage = qvariant_cast<QImage>(original->imageData());
        return true;
    });
    QVERIFY(editor.canInsertFromMimeData(&mime));
    QCOMPARE(calls, 0); // 可插入性查询不能调用有副作用的业务 handler。
    editor.insertFromMimeData(&mime);
    QCOMPARE(calls, 1);
    QVERIFY(originalMime);
    QCOMPARE(handledImage, image);
    QCOMPARE(editor.toPlainText(), QStringLiteral("existing draft"));
    mime.setText(QStringLiteral("ALT TEXT MUST NOT LEAK"));
    editor.insertFromMimeData(&mime);
    QCOMPARE(calls, 2);
    QCOMPARE(editor.toPlainText(), QStringLiteral("existing draft"));
    // 纯文本粘贴策略不能禁止业务层用 QTextCursor 插入内联图片。
    editor.document()->addResource(QTextDocument::ImageResource, QUrl(QStringLiteral("owned-image")), image);
    QTextCursor cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.insertImage(QStringLiteral("owned-image"));
    QVERIFY(editor.toPlainText().contains(QChar(0xFFFC)));
}

void AgentPanelSessionTest::normalAgentComposerDropsSourceFormattingAndSendsLiteralText() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(900, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    QMimeData mime;
    mime.setHtml(ownedComposerHtml());
    mime.setText(ownedComposerText());
    dropOwnedComposerMime(*editor, mime);
    QCOMPARE(editor->toPlainText(), ownedComposerText());
    QVERIFY(captureAgentFixture(panel, QStringLiteral("composer-owned-source-formatting")));
    QVERIFY(!editor->acceptRichText());
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QTest::mouseClick(panel.findChild<QPushButton*>(QStringLiteral("agentSendButton")), Qt::LeftButton);
    QVERIFY(finished.wait(15000));
    const auto request = captured->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(QString::fromStdString(request.messages.back().content), ownedComposerText());
}

void AgentPanelSessionTest::localFileDropKeepsDraftAndSendsReferences_data() {
    QTest::addColumn<bool>("editorFrame");
    QTest::newRow("viewport") << false;
    QTest::newRow("editor-frame") << true;
}

void AgentPanelSessionTest::localFileDropKeepsDraftAndSendsReferences() {
    QFETCH(bool, editorFrame);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QStringList paths{directory.filePath(QStringLiteral("日志 副本.ulog")),
#ifdef Q_OS_WIN
                            directory.filePath(QStringLiteral("second file.txt"))};
#else
                            directory.filePath(QStringLiteral("quoted \"line\nfile.txt"))};
#endif
    const QByteArray contents("OWNED BODY MUST NOT BE INLINED");
    for (const QString& path : paths) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), contents.size());
    }
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    const QString draft = QStringLiteral("请分析这两份文件。");
    editor->setPlainText(draft);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(paths[0]), QUrl::fromLocalFile(paths[1]), QUrl::fromLocalFile(paths[0])});
    auto* target = editorFrame ? static_cast<QWidget*>(editor) : editor->viewport();
    const QPoint position(target->width() / 2, target->height() / 2);
    QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &enter);
    QVERIFY(enter.isAccepted());
    QDragMoveEvent move(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &move);
    QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &drop);
    QVERIFY(drop.isAccepted());
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 2);
    QString plain = editor->toPlainText();
    plain.remove(QChar(0xFFFC));
    QCOMPARE(plain, draft);
    QVERIFY(captured->request().messages.empty());
    QCOMPARE(controller.agent().listMessages(session.toStdString()).size(), size_t(0));
    QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentImageDraftCard")).isEmpty());
    for (auto* card : panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")))
        for (auto* label : card->findChildren<QLabel*>()) QCOMPARE(label->textFormat(), Qt::PlainText);
    QVERIFY(captureAgentFixture(panel, editorFrame ? QStringLiteral("local-files-editor-drop")
                                                 : QStringLiteral("local-files-viewport-drop")));
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QTest::mouseClick(panel.findChild<QPushButton*>(QStringLiteral("agentSendButton")), Qt::LeftButton);
    QVERIFY(finished.wait(15000));
    const auto request = captured->request();
    QVERIFY(!request.messages.empty());
    const QString sent = QString::fromStdString(request.messages.back().content);
    QVERIFY(sent.startsWith(draft));
    QVERIFY(!sent.contains(QString::fromUtf8(contents)));
    const int start = sent.indexOf(QLatin1Char('['));
    QVERIFY(start >= 0);
    const QJsonDocument references = QJsonDocument::fromJson(sent.mid(start).toUtf8());
    QVERIFY(references.isArray());
    QCOMPARE(references.array(), QJsonArray::fromStringList(paths));
    const QString evidence = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QFile payload(QDir(evidence).filePath(editorFrame ? QStringLiteral("file-reference-payload-frame.json")
                                                        : QStringLiteral("file-reference-payload-viewport.json")));
        QVERIFY(payload.open(QIODevice::WriteOnly));
        const QJsonObject value{{QStringLiteral("prompt"), sent},
                                {QStringLiteral("references"), references.array()},
                                {QStringLiteral("bodyInlined"), false}};
        QVERIFY(payload.write(QJsonDocument(value).toJson()) > 0);
    }
    QVERIFY(editor->toPlainText().isEmpty());
    for (const QString& path : paths) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), contents);
    }
}

void AgentPanelSessionTest::fileDraftValidationAndRemovalNeverDeleteSources() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList paths;
    const QByteArray contents("OWNED SOURCE");
    for (int i = 0; i < 11; ++i) {
        const QString path = directory.filePath(QStringLiteral("文档 %1.txt").arg(i));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), contents.size());
        paths.append(path);
    }
    {
        auto model = std::make_unique<CapturingModel>();
        auto* captured = model.get();
        AgentController controller(std::move(model), QString());
        AgentChatPanel panel(controller);
        panel.resize(1000, 720);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        const QString first = controller.createSession(directory.path());
        const QString other = controller.createSession(directory.path());
        panel.openSession(first);
        auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
        QVERIFY(editor);
        editor->setPlainText(QStringLiteral("Keep this draft"));
        QMimeData folderAndMissing;
        folderAndMissing.setUrls({QUrl::fromLocalFile(directory.path()),
                                 QUrl::fromLocalFile(directory.filePath(QStringLiteral("missing.txt")))});
        dropOwnedComposerMime(*editor, folderAndMissing);
        // The readable folder is a reference; the missing path is rejected independently.
        QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
        QString folderDraft = editor->toPlainText();
        folderDraft.remove(QChar(0xFFFC));
        QCOMPARE(folderDraft, QStringLiteral("Keep this draft"));
        QVERIFY(captured->request().messages.empty());
        auto* folder = panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).front();
        auto* removeFolder = folder->findChild<QPushButton*>(QStringLiteral("agentRemoveDraftMedia"));
        QVERIFY(removeFolder);
        removeFolder->click();
        QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).isEmpty());
        QCOMPARE(editor->toPlainText(), QStringLiteral("Keep this draft"));
        QVERIFY(QFileInfo(directory.path()).isDir());
        for (const QString& path : paths) {
            QFile source(path);
            QVERIFY(source.open(QIODevice::ReadOnly));
            QCOMPARE(source.readAll(), contents);
        }
        QMimeData remote;
        remote.setUrls({QUrl(QStringLiteral("https://example.invalid/test.txt"))});
        dropOwnedComposerMime(*editor, remote);
        QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).isEmpty());
        editor->setPlainText(QStringLiteral("Keep this draft"));
        QMimeData files;
        QList<QUrl> urls;
        for (const QString& path : paths) urls.append(QUrl::fromLocalFile(path));
        files.setUrls(urls);
        dropOwnedComposerMime(*editor, files);
        QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 10);
        QVERIFY(captured->request().messages.empty());
        panel.openSession(other);
        QVERIFY(editor->toPlainText().isEmpty());
        QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).isEmpty());
        editor->setPlainText(QStringLiteral("other draft"));
        panel.openSession(first);
        QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 10);
        QString plain = editor->toPlainText(); plain.remove(QChar(0xFFFC));
        QCOMPARE(plain, QStringLiteral("Keep this draft"));
        // Moving a reference before Send must keep its visible marker and text.
        const QString moved = paths[0] + QStringLiteral(".moved");
        QVERIFY(QFile::rename(paths[0], moved));
        panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"))->click();
        QVERIFY(captured->request().messages.empty());
        QCOMPARE(editor->toPlainText(), plain + QString(10, QChar(0xFFFC)));
        QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 10);
        QVERIFY(QFile::rename(moved, paths[0]));
        auto* card = panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).front();
        card->findChild<QPushButton*>(QStringLiteral("agentRemoveDraftMedia"))->click();
        QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 9);
        // Clear, switch and destroy use the same marker lifecycle without owning files.
        editor->clear();
        QTRY_VERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).isEmpty());
        files.setUrls({QUrl::fromLocalFile(paths[0])});
        dropOwnedComposerMime(*editor, files);
        panel.openSession(other);
        QCOMPARE(editor->toPlainText(), QStringLiteral("other draft"));
    }
    QCoreApplication::processEvents();
    for (const QString& path : paths) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), contents);
    }
}

void AgentPanelSessionTest::fileDraftSurvivesQuestionAnswer() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("answer attachment.txt"));
    { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("OWNED"), qint64(5)); }
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString root = controller.createSession(directory.path());
    panel.openSession(root);
    const auto child = controller.agent().spawnSubAgent(root.toStdString(), "file-question", "Ask a question");
    QVERIFY(child);
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor && send);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOwnedComposerMime(*editor, mime);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    send->click();
    QCOMPARE(controller.pendingQuestions().size(), std::size_t(1));
    editor->textCursor().insertText(QStringLiteral("Use A"));
    send->click();
    controller.agent().waitIdle();
    QTRY_VERIFY(controller.pendingQuestions().empty());
    QVERIFY(editor->toPlainText().contains(QChar(0xFFFC)));
    QVERIFY(!editor->toPlainText().contains(QStringLiteral("Use A")));
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    QCOMPARE(controller.agent().listMessages(root.toStdString()).size(), std::size_t(0));
    QVERIFY(QFileInfo(path).isFile());
}

void AgentPanelSessionTest::fileDropWhileBusyWaitsForExplicitSteering() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("busy supplement.txt"));
    { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("OWNED"), qint64(5)); }
    auto state = std::make_shared<IntermediateProgressState>();
    AgentController controller(std::make_unique<IntermediateProgressModel>(), QString(),
                               [state](MaiToolRegistry& tools) {
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                               });
    struct ReleaseOnExit {
        std::shared_ptr<IntermediateProgressState> state;
        ~ReleaseOnExit() { state->released = 2; }
    } release{state};
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    editor->setPlainText(QStringLiteral("Initial request"));
    send->click();
    QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 1, 5000);
    const auto turn = controller.agent().activeTurnId(session.toStdString());
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOwnedComposerMime(*editor, mime);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    int usersBeforeSend = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++usersBeforeSend;
    QCOMPARE(usersBeforeSend, 1);
    QCOMPARE(controller.agent().activeTurnId(session.toStdString()), turn);
    QCOMPARE(state->released.load(), 0);
    send->click();
    QStringList users;
    for (const auto& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) users.append(QString::fromStdString(message.text()));
    QCOMPARE(users.size(), 2);
    QVERIFY(users.back().contains(path));
    QCOMPARE(controller.agent().activeTurnId(session.toStdString()), turn);
    QCOMPARE(state->released.load(), 0);
    state->released = 2;
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QVERIFY(QFileInfo(path).isFile());
}

void AgentPanelSessionTest::filePickerUsesTheSameAttachmentPath() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("chosen file.txt"));
    { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("OWNED"), qint64(5)); }
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* editor = harness.panel->findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    editor->setPlainText(QStringLiteral("existing draft"));
    auto* action = harness.panel->findChild<QAction*>(QStringLiteral("agentChooseFiles"));
    QVERIFY(action);
    const bool previous = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    bool selected = false;
    QTimer select;
    select.setInterval(30);
    connect(&select, &QTimer::timeout, &select, [&] {
        auto* dialog = harness.panel->findChild<QFileDialog*>();
        if (!dialog || !dialog->isVisible()) return;
        auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
        if (!name) return;
        name->setText(path);
        selected = true;
        select.stop();
        QTimer::singleShot(100, dialog, [dialog] {
            QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
        });
    });
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &watchdog, [&] {
        if (auto* dialog = harness.panel->findChild<QFileDialog*>()) dialog->reject();
    });
    select.start();
    watchdog.start(5000);
    action->trigger();
    select.stop();
    watchdog.stop();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous);
    QVERIFY(selected);
    QTRY_COMPARE(harness.panel->findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    QString plain = editor->toPlainText(); plain.remove(QChar(0xFFFC));
    QCOMPARE(plain, QStringLiteral("existing draft"));
    QVERIFY(harness.controller->agent().listMessages(harness.mine.toStdString()).empty());
    QVERIFY(QFileInfo(path).isFile());
}

void AgentPanelSessionTest::localFileDropsNegotiateCopyWithoutMovingSources_data() {
    QTest::addColumn<bool>("editorFrame");
    QTest::addColumn<bool>("copyAllowed");
    QTest::newRow("viewport-copy") << false << true;
    QTest::newRow("frame-copy") << true << true;
    QTest::newRow("viewport-move-only") << false << false;
    QTest::newRow("frame-move-only") << true << false;
}

void AgentPanelSessionTest::localFileDropsNegotiateCopyWithoutMovingSources() {
    QFETCH(bool, editorFrame);
    QFETCH(bool, copyAllowed);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("copy reference.txt"));
    { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("KEEP SOURCE"), qint64(11)); }
    Harness harness;
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* editor = harness.panel->findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    editor->setPlainText(QStringLiteral("existing draft"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    QWidget* target = editorFrame ? editor : editor->viewport();
    const QPoint point(target->width() / 2, target->height() / 2);
    const Qt::DropActions actions = copyAllowed ? (Qt::MoveAction | Qt::CopyAction) : Qt::MoveAction;
#ifdef Q_OS_MACOS
    const auto modifiers = Qt::ControlModifier;
#else
    const auto modifiers = Qt::ShiftModifier;
#endif
    QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(enter.proposedAction(), Qt::MoveAction);
    QApplication::sendEvent(target, &enter);
    QCOMPARE(enter.isAccepted(), copyAllowed);
    if (copyAllowed) QCOMPARE(enter.dropAction(), Qt::CopyAction);
    QDragMoveEvent move(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &move);
    QCOMPARE(move.isAccepted(), copyAllowed);
    if (copyAllowed) QCOMPARE(move.dropAction(), Qt::CopyAction);
    QDropEvent drop(point, actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(drop.proposedAction(), Qt::MoveAction);
    QApplication::sendEvent(target, &drop);
    QCOMPARE(drop.isAccepted(), copyAllowed);
    if (copyAllowed) QCOMPARE(drop.dropAction(), Qt::CopyAction);
    QString plain = editor->toPlainText(); plain.remove(QChar(0xFFFC));
    QCOMPARE(plain, QStringLiteral("existing draft"));
    QTRY_COMPARE(harness.panel->findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(),
                 copyAllowed ? 1 : 0);
    QVERIFY(harness.controller->agent().listMessages(harness.mine.toStdString()).empty());
    QFile source(path);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), QByteArray("KEEP SOURCE"));
}

void AgentPanelSessionTest::boundedFileProbeKeepsMediaCandidates_data() {
    QTest::addColumn<QString>("kind");
    for (const char* kind : {"png-suffix", "png-unknown", "jpeg-padded-unknown", "tiff-unknown",
                              "heif-suffix", "heif-unknown", "video-suffix", "video-unknown", "corrupt-png"})
        QTest::newRow(kind) << QString::fromLatin1(kind);
}

void AgentPanelSessionTest::boundedFileProbeKeepsMediaCandidates() {
    QFETCH(QString, kind);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const bool video = kind.startsWith(QStringLiteral("video-"));
    const bool corrupt = kind == QStringLiteral("corrupt-png");
    QString suffix = QStringLiteral(".unknown-owned");
    if (kind == QStringLiteral("png-suffix") || corrupt) suffix = QStringLiteral(".png");
    if (kind == QStringLiteral("heif-suffix")) suffix = QStringLiteral(".heic");
    if (kind == QStringLiteral("video-suffix")) suffix = QStringLiteral(".mp4");
    const QString path = directory.filePath(QStringLiteral("媒体 candidate") + suffix);
    if (video) {
        QVERIFY(QFile::copy(QStringLiteral(MAICHAT_AGENT_VIDEO_FIXTURE), path));
    } else if (kind.startsWith(QStringLiteral("heif-"))) {
        const QString fixture = QFINDTESTDATA("fixtures/raster/extended/owned-padding.heic");
        QVERIFY(!fixture.isEmpty());
        QVERIFY(QFile::copy(fixture, path));
    } else if (kind == QStringLiteral("tiff-unknown")) {
        const QString fixture = QFINDTESTDATA("fixtures/raster/extended/owned.tiff");
        QVERIFY(!fixture.isEmpty());
        QVERIFY(QFile::copy(fixture, path));
    } else if (kind == QStringLiteral("jpeg-padded-unknown")) {
        const QString fixture = QFINDTESTDATA("fixtures/raster/source-asymmetric.jpg");
        QVERIFY(!fixture.isEmpty());
        QFile source(fixture);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray original = source.readAll();
        QVERIFY(original.startsWith(QByteArray::fromHex("ffd8")));
        // The complete JPEG is valid, but its dimensions follow an 8KiB APP15
        // segment. A strict parse of the first4KiB cannot classify it as invalid.
        const QByteArray padded = original.left(2) + QByteArray::fromHex("ffef2002") +
                                  QByteArray(8192, '\0') + original.mid(2);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(padded), padded.size());
        file.close();
        QVERIFY(desktopInspectRasterBytes(padded.left(4096)).error_code != 0);
    } else if (corrupt) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("OWNED TEXT NOT AN IMAGE"), qint64(23));
    } else {
        QImage image(12, 8, QImage::Format_RGB32);
        image.fill(Qt::cyan);
        QVERIFY(image.save(path, "PNG"));
    }
    if (!video && !corrupt) QCOMPARE(desktopInspectRasterFile(path).error_code, 0);
    AgentController controller(std::make_unique<CapturingModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    editor->setPlainText(QStringLiteral("Preserve draft"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOwnedComposerMime(*editor, mime);
    const QString card = corrupt ? QStringLiteral("agentFileDraftCard")
                                 : video ? QStringLiteral("agentVideoDraftCard") : QStringLiteral("agentImageDraftCard");
    QTRY_COMPARE_WITH_TIMEOUT(panel.findChildren<QWidget*>(card).size(), 1, 10000);
    if (!corrupt) QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).isEmpty());
    QString plain = editor->toPlainText(); plain.remove(QChar(0xFFFC));
    QCOMPARE(plain, QStringLiteral("Preserve draft"));
    QVERIFY(controller.agent().listMessages(session.toStdString()).empty());
    editor->clear();
    QVERIFY(QFileInfo(path).isFile());
}

void AgentPanelSessionTest::largeDocumentsRemainReferencesWithinAttachmentBudget() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QStringList paths;
    const qint64 size = 100ll * 1024 * 1024;
    const QByteArray header("OWNED large log file\n");
    for (int i = 0; i < 11; ++i) {
        const QString path = directory.filePath(QStringLiteral("large %1").arg(i) +
                                               (i % 2 ? QStringLiteral(".zip") : QStringLiteral(".ulog")));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray first = i % 2 ? QByteArray::fromHex("504b0304") + header : header;
        QCOMPARE(file.write(first), first.size());
        QVERIFY(file.resize(size)); // Owned sparse fixture; no 100MiB allocation/readAll.
        paths.append(path);
    }
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString& path : paths) urls.append(QUrl::fromLocalFile(path));
    urls.insert(1, urls.front()); // Duplicate must not consume the ten-file budget.
    mime.setUrls(urls);
    dropOwnedComposerMime(*editor, mime);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 10);
    QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentImageDraftCard")).isEmpty());
    QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentVideoDraftCard")).isEmpty());
    QVERIFY(panel.findChildren<QWidget*>(QStringLiteral("agentPendingMediaImport")).isEmpty());
    QVERIFY(captured->request().messages.empty());
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"))->click();
    QVERIFY(finished.wait(15000));
    const auto request = captured->request();
    const QString prompt = QString::fromStdString(request.messages.back().content);
    const int begin = prompt.indexOf(QLatin1Char('['));
    QVERIFY(begin >= 0);
    const auto references = QJsonDocument::fromJson(prompt.mid(begin).toUtf8());
    QCOMPARE(references.array(), QJsonArray::fromStringList(paths.mid(0, 10)));
    QVERIFY(!prompt.contains(QString::fromUtf8(header)));
    // This is a functional boundary, not a wall-clock proof of syscall byte count.
    // The product's Unbuffered read(4096) and candidate guards establish that bound.
    for (int i = 0; i < paths.size(); ++i) {
        QFile file(paths[i]);
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
        const QByteArray first = i % 2 ? QByteArray::fromHex("504b0304") + header : header;
        QCOMPARE(file.read(first.size()), first);
        QCOMPARE(file.size(), size);
    }
}

void AgentPanelSessionTest::conversationAndComposerUseResizableSplitter() {
    Harness harness;
    harness.panel->resize(1200, 800);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));

    auto* splitter = harness.panel->findChild<QSplitter*>(QStringLiteral("agentMessageComposerSplitter"));
    QVERIFY(splitter != nullptr);
    QCOMPARE(splitter->orientation(), Qt::Vertical);
    QCOMPARE(splitter->count(), 2);
    QVERIFY(!splitter->childrenCollapsible());
    QCOMPARE(splitter->handleWidth(), 1);

    auto* editor = harness.panel->findChild<ComposerTextEdit*>();
    QVERIFY(editor != nullptr);
    QCOMPARE(editor->minimumHeight(), UiZoom::s(96));
    QVERIFY(editor->maximumHeight() > UiZoom::s(112));

    QSplitterHandle* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);
    const int before = splitter->sizes().at(0);
    const int editorBefore = editor->height();
    const QPoint start = handle->rect().center();
    const QPoint finish = start + QPoint(0, -60);
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, start);
    QMouseEvent move(QEvent::MouseMove, QPointF(finish), QPointF(handle->mapToGlobal(finish)), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handle, &move);
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, finish);
    QVERIFY(splitter->sizes().at(0) != before);
    QVERIFY(editor->height() > editorBefore);
}

void AgentPanelSessionTest::composerResizeHandleAlignsWithEditorBorder() {
    Harness harness;
    harness.panel->resize(1200, 800);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* splitter = harness.panel->findChild<QSplitter*>(QStringLiteral("agentMessageComposerSplitter"));
    auto* editor = harness.panel->findChild<ComposerTextEdit*>();
    QVERIFY(splitter != nullptr);
    QVERIFY(editor != nullptr);
    QSplitterHandle* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);

    const QRect handleOnScreen(handle->mapToGlobal(QPoint(0, 0)), handle->size());
    const QRect editorOnScreen(editor->mapToGlobal(QPoint(0, 0)), editor->size());
    QCOMPARE(editorOnScreen.top(), handleOnScreen.bottom() + 1);
    QCOMPARE(editorOnScreen.center().x(), handleOnScreen.center().x());
}

void AgentPanelSessionTest::composerPlaceholderFitsAtMinimumHeight() {
    Harness harness;
    harness.panel->resize(1200, 700);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));
    auto* splitter = harness.panel->findChild<QSplitter*>(QStringLiteral("agentMessageComposerSplitter"));
    auto* editor = harness.panel->findChild<ComposerTextEdit*>();
    QVERIFY(splitter != nullptr);
    QVERIFY(editor != nullptr);
    splitter->setSizes({10000, 0});
    QApplication::processEvents();

    const qreal requiredHeight = editor->fontMetrics().lineSpacing() + 2 * editor->document()->documentMargin();
    QVERIFY2(editor->viewport()->height() >= requiredHeight,
             qPrintable(QStringLiteral("placeholder viewport %1px, one line needs %2px")
                            .arg(editor->viewport()->height())
                            .arg(requiredHeight)));
    QVERIFY2(!editor->verticalScrollBar()->isVisible(), "An empty composer must not expose a scroll bar or its corner");
    QVERIFY2(!editor->horizontalScrollBar()->isVisible(),
             "An empty composer must not expose a horizontal scroll bar corner");
}

void AgentPanelSessionTest::conversationUsesAvailableWidth() {
    Harness harness;
    harness.panel->resize(1200, 700);
    QVERIFY(QTest::qWaitForWindowExposed(harness.panel.get()));

    MarkdownView* view = harness.view();
    QVERIFY(view != nullptr);
    view->addItem(QStringLiteral("wide-document"), MarkdownView::Style::Document,
                  QStringLiteral("内容应该使用窗口可用宽度"));
    QTRY_COMPARE(qRound(view->itemRect(QStringLiteral("wide-document")).left()), UiZoom::s(28));
    QCOMPARE(qRound(view->viewport()->width() - view->itemRect(QStringLiteral("wide-document")).right()),
             UiZoom::s(28));
}

void AgentPanelSessionTest::execSessionSurvivesAnOrdinaryTurnAndContinuesThroughApproval() {
    const QString executable = QCoreApplication::applicationFilePath();
    QVERIFY(QFileInfo(executable).isFile());
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const auto terminalMarkerText = [](const std::string& output) {
        // Same test-only VT scanner as MaiShellToolTests: ConPTY may insert
        // CSI/OSC between letters of the owned marker. Only PID lookup uses
        // this projection; model JSON and captured terminal bytes stay exact.
        std::string text;
        for (std::size_t offset = 0; offset < output.size();) {
            if (output[offset] != '\x1b') {
                text.push_back(output[offset++]);
                continue;
            }
            if (++offset == output.size()) break;
            const char kind = output[offset++];
            if (kind == '[') {
                while (offset < output.size()) {
                    const auto byte = static_cast<unsigned char>(output[offset++]);
                    if (byte >= 0x40 && byte <= 0x7e) break;
                }
            } else if (kind == ']') {
                while (offset < output.size()) {
                    if (output[offset++] == '\x07') break;
                    if (offset >= 2 && output[offset - 2] == '\x1b' && output[offset - 1] == '\\') break;
                }
            }
        }
        return text;
    };
    class ExecSessionModel final : public MaiModelClient {
    public:
        ExecSessionModel(QString executable, std::function<std::string(const std::string&)> markerText)
            : executable_(std::move(executable)), markerText_(std::move(markerText)) {}
        std::atomic<int> readinessPolls{0};
        std::atomic<int> polls{0};
        MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            const int call = calls_;
            if (call != 1) ++calls_;
            QJsonObject input;
            QString tool;
            QString id;
            if (call == 0) {
                tool = QStringLiteral("exec_command");
                id = QStringLiteral("owned-exec-start");
                // A quoted executable alone is cmd/POSIX syntax; keep this
                // owned native fixture independent of the Windows default shell.
                input = {{QStringLiteral("cmd"), QStringLiteral("\"%1\" --owned-exec-session-child")
                              .arg(QDir::toNativeSeparators(executable_))},
                         {QStringLiteral("yield_time_ms"), 1000}, {QStringLiteral("tty"), true},
                         {QStringLiteral("login"), false}};
#if defined(Q_OS_WIN)
                input.insert(QStringLiteral("shell"), QStringLiteral("cmd"));
#endif
            } else if (call == 1) {
                std::string readyOutput;
                for (const auto& message : request.messages) {
                    if (message.role != MaiModelRole::ToolResult ||
                        (message.toolCallId != "owned-exec-start" &&
                         message.toolCallId.find("owned-exec-ready-poll-") != 0))
                        continue;
                    const auto snapshot = QJsonDocument::fromJson(QByteArray::fromStdString(message.content)).object();
                    const auto capability = snapshot.value(QStringLiteral("session_id")).toInteger();
                    if (session_ > 0 && capability != session_)
                        return {MaiErrorCode::Protocol, "Owned exec readiness lost its session capability."};
                    session_ = capability;
                    readyOutput += snapshot.value(QStringLiteral("output")).toString().toStdString();
                }
                if (session_ <= 0) return MaiError::make(MaiErrorCode::Protocol, "Owned exec returned no integer session ID");
                // A running response need not contain bytes yet. Poll the same
                // capability for readiness instead of assuming first-yield timing.
                if (markerText_(readyOutput).find("native-ready") == std::string::npos) {
                    if (readinessPolls.load() >= 8)
                        return {MaiErrorCode::Protocol, "Owned exec child did not become ready."};
                    const QJsonObject poll{{QStringLiteral("session_id"), session_},
                                           {QStringLiteral("yield_time_ms"), 1000}};
                    if (sink.onToolCall)
                        sink.onToolCall({"owned-exec-ready-poll-" + std::to_string(readinessPolls++), "write_stdin",
                                         QJsonDocument(poll).toJson(QJsonDocument::Compact).toStdString()});
                    return {};
                }
                ++calls_;
                if (sink.onText) sink.onText("Owned exec session is ready for the next Agent turn.");
                return {};
            } else if (call == 2 || call == 3) {
                tool = QStringLiteral("write_stdin");
                id = call == 2 ? QStringLiteral("owned-exec-write") : QStringLiteral("owned-exec-interrupt");
                input = {{QStringLiteral("session_id"), session_}, {QStringLiteral("yield_time_ms"), 1000}};
                // CR is the native Enter input for ConPTY and becomes newline
                // through the ordinary POSIX terminal line discipline as well.
                if (call == 2) input.insert(QStringLiteral("chars"), QStringLiteral("write-marker\r"));
                else input.insert(QStringLiteral("chars"), QString(QChar(3)));
            } else {
                // PTY echo can arrive before the child exits. Follow the
                // returned session capability until a completed chunk arrives.
                bool running = false;
                for (auto message = request.messages.rbegin(); message != request.messages.rend(); ++message) {
                    if (message->role != MaiModelRole::ToolResult ||
                        (message->toolCallId != "owned-exec-interrupt" &&
                         message->toolCallId.find("owned-exec-poll-") != 0)) continue;
                    const auto result = QJsonDocument::fromJson(QByteArray::fromStdString(message->content)).object();
                    running = result.contains(QStringLiteral("session_id"));
                    break;
                }
                if (running) {
                    if (polls.load() >= 8)
                        return {MaiErrorCode::Protocol, "Owned exec did not finish after interruption."};
                    ++polls;
                    if (sink.onToolCall) {
                        const QJsonObject poll{{QStringLiteral("session_id"), session_},
                                                {QStringLiteral("yield_time_ms"), 1000}};
                        sink.onToolCall({"owned-exec-poll-" + std::to_string(call), "write_stdin",
                                        QJsonDocument(poll).toJson(QJsonDocument::Compact).toStdString()});
                    }
                    return {};
                }
                if (sink.onText) sink.onText("Owned stdin reached the original process, then the process stopped.");
                return {};
            }
            if (sink.onToolCall) sink.onToolCall({id.toStdString(), tool.toStdString(),
                QJsonDocument(input).toJson(QJsonDocument::Compact).toStdString()});
            return {};
        }
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
    private:
        QString executable_;
        std::function<std::string(const std::string&)> markerText_;
        qint64 session_ = 0;
        int calls_ = 0;
    };
    auto model = std::make_unique<ExecSessionModel>(executable, terminalMarkerText);
    auto* observed = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(storage.path(), QStringLiteral("Owned exec continuation"));
    panel.openSession(session);
    const auto allowButton = [&]() -> QPushButton* {
        for (auto* button : panel.findChildren<QPushButton*>())
            if (button->isVisible() && (button->text() == QStringLiteral("允许") ||
                                      button->text() == QStringLiteral("允许并记住"))) return button;
        return nullptr;
    };
    const auto toolPart = [&](const std::string& callId) {
        for (const auto& message : controller.agent().listMessages(session.toStdString()))
            for (const auto& part : message.parts)
                if (const auto* tool = std::get_if<MaiToolPart>(&part.body); tool && tool->callId == callId)
                    return *tool;
        return MaiToolPart{};
    };
    const auto snapshot = [](const MaiToolPart& tool) {
        return QJsonDocument::fromJson(QByteArray::fromStdString(tool.output)).object();
    };
    const auto isRunning = [](quint64 pid) {
#if defined(Q_OS_WIN)
        const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
        if (!process) return false;
        const bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        CloseHandle(process);
        return alive;
#else
        return pid && ::kill(pid_t(pid), 0) == 0;
#endif
    };
    QCOMPARE(terminalMarkerText("\x1b[Hn\x1b]0;cmd.exe\x07\x1b[?25hative-pid=36860\r\n"),
             std::string("native-pid=36860\r\n"));
    QCOMPARE(terminalMarkerText("n\x1b]0;owned\x1b\\ative-pid=36860\r\n"),
             std::string("native-pid=36860\r\n"));
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Start the owned interactive child.")));
    QTRY_COMPARE_WITH_TIMEOUT(controller.agent().listPendingPermissions().size(), std::size_t(1), 5000);
    QTRY_VERIFY(allowButton());
    allowButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 20000);
    const auto start = toolPart("owned-exec-start");
    QCOMPARE(start.state, MaiToolState::Completed);
    QCOMPARE(start.tool, std::string("exec_command"));
    const auto started = snapshot(start);
    QVERIFY(started.value(QStringLiteral("session_id")).isDouble());
    const qint64 processSession = started.value(QStringLiteral("session_id")).toInteger();
    QVERIFY(processSession > 0);
    QVERIFY(!started.value(QStringLiteral("chunk_id")).toString().isEmpty());
    QVERIFY(started.value(QStringLiteral("wall_time_seconds")).isDouble());
    QVERIFY(!started.contains(QStringLiteral("exit_code")));
    QVERIFY(start.execution && start.execution->started.value_or(false));
    QCOMPARE(start.execution->status, MaiToolExecutionStatus::Running);
    QVERIFY(!start.execution->taskId.empty());
    QCOMPARE(start.execution->recoveryTool, std::string("write_stdin"));
    auto bytes = started.value(QStringLiteral("output")).toString().toUtf8();
    for (int index = 0; index < observed->readinessPolls.load(); ++index) {
        const auto ready = toolPart("owned-exec-ready-poll-" + std::to_string(index));
        QCOMPARE(ready.state, MaiToolState::Completed);
        QCOMPARE(ready.tool, std::string("write_stdin"));
        QVERIFY(ready.execution);
        QCOMPARE(ready.execution->taskId, start.execution->taskId);
        const auto input = QJsonDocument::fromJson(QByteArray::fromStdString(ready.input)).object();
        QCOMPARE(input.value(QStringLiteral("session_id")).toInteger(), processSession);
        QVERIFY(!input.contains(QStringLiteral("chars")));
        bytes += snapshot(ready).value(QStringLiteral("output")).toString().toUtf8();
    }
    const auto pidMatch = QRegularExpression(QStringLiteral("native-pid=(\\d+)")).match(
        QString::fromStdString(terminalMarkerText(bytes.toStdString())));
    const quint64 pid = pidMatch.captured(1).toULongLong();
    const bool childRunning = pidMatch.hasMatch() && isRunning(pid);
    if (!childRunning) {
        qInfo().noquote() << "[owned-exec-pid-failure] output-base64=" << bytes.toBase64()
                          << "output-hex=" << bytes.toHex()
                          << "result-base64=" << QByteArray::fromStdString(start.output).toBase64();
    }
    QVERIFY(pidMatch.hasMatch());
    QVERIFY(childRunning);
    auto* first = panel.findChild<QPushButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(first);
    QTRY_COMPARE(first->text(),
                 QStringLiteral("⌘  Shell 执行 %1 次 · 已完成").arg(1 + observed->readinessPolls.load()));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("exec-session-turn-one-owned")));

    QVERIFY(controller.sendPrompt(session, QStringLiteral("Write to the same child, then stop it.")));
    QTRY_COMPARE_WITH_TIMEOUT(controller.agent().listPendingPermissions().size(), std::size_t(1), 5000);
    const auto writePermission = controller.agent().listPendingPermissions().front().id;
    QVERIFY(!QFile::exists(storage.filePath(QStringLiteral("stdin-write-marker"))));
    QTRY_VERIFY(allowButton());
    allowButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(storage.filePath(QStringLiteral("stdin-write-marker"))), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(controller.agent().listPendingPermissions().size(), std::size_t(1), 5000);
    QTRY_VERIFY(controller.agent().listPendingPermissions().front().id != writePermission);
    QTRY_VERIFY(allowButton());
    allowButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 15000);
    const auto write = toolPart("owned-exec-write");
    const auto stop = toolPart("owned-exec-interrupt");
    QCOMPARE(write.state, MaiToolState::Completed);
    QCOMPARE(stop.state, MaiToolState::Completed);
    QCOMPARE(write.tool, std::string("write_stdin"));
    QCOMPARE(stop.tool, std::string("write_stdin"));
    QCOMPARE(snapshot(write).value(QStringLiteral("session_id")).toInteger(), processSession);
    QVERIFY(write.execution && write.execution->started.value_or(false));
    QCOMPARE(write.execution->taskId, start.execution->taskId);
    QCOMPARE(write.execution->recoveryTool, std::string("write_stdin"));
    std::string continuationOutput = write.output + stop.output;
    for (int index = 0; index < observed->polls.load(); ++index) {
        const auto polled = toolPart("owned-exec-poll-" + std::to_string(index + 4));
        QCOMPARE(polled.state, MaiToolState::Completed);
        QCOMPARE(polled.tool, std::string("write_stdin"));
        QVERIFY(polled.execution);
        QCOMPARE(polled.execution->taskId, start.execution->taskId);
        const auto input = QJsonDocument::fromJson(QByteArray::fromStdString(polled.input)).object();
        QCOMPARE(input.value(QStringLiteral("session_id")).toInteger(), processSession);
        QVERIFY(!input.contains(QStringLiteral("chars")));
        continuationOutput += polled.output;
    }
    QVERIFY(continuationOutput.find("native-input:write-marker") != std::string::npos);
    const auto terminal = observed->polls.load() == 0
                              ? stop : toolPart("owned-exec-poll-" + std::to_string(observed->polls.load() + 3));
    const auto stopped = snapshot(terminal);
    QVERIFY(!stopped.isEmpty());
    QVERIFY(!stopped.contains(QStringLiteral("session_id")));
    QVERIFY(terminal.execution && terminal.execution->started.value_or(false));
    QCOMPARE(terminal.execution->taskId, start.execution->taskId);
    if (stopped.contains(QStringLiteral("exit_code"))) {
        QVERIFY(stopped.value(QStringLiteral("exit_code")).isDouble());
        QVERIFY(terminal.execution->exitCode);
        QCOMPARE(stopped.value(QStringLiteral("exit_code")).toInt(), *terminal.execution->exitCode);
    } else {
        QVERIFY(!terminal.execution->exitCode);
        QCOMPARE(terminal.execution->status, MaiToolExecutionStatus::Unknown);
    }
    QTRY_VERIFY_WITH_TIMEOUT(!isRunning(pid), 5000);
    int calls = 0;
    for (auto* button : panel.findChildren<QPushButton*>(QStringLiteral("agentToolGroupDisclosure"))) {
        // Process completion and UI projection are separate queued events.
        // Require the same terminal presentation, allowing the GUI turn to run.
        QTRY_VERIFY_WITH_TIMEOUT(button->text().contains(QStringLiteral("已完成")), 5000);
        const auto count = QRegularExpression(QStringLiteral("Shell 执行 (\\d+) 次 · 已完成")).match(button->text());
        QVERIFY2(count.hasMatch(), qPrintable(button->text()));
        calls += count.captured(1).toInt();
    }
    QCOMPARE(calls, 3 + observed->readinessPolls.load() + observed->polls.load());
    QVERIFY(captureAgentFixture(panel, QStringLiteral("exec-session-turn-two-owned")));
}

void AgentPanelSessionTest::toolGroupCategoriesStayWithinTheirOwnGroup() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("owned-tool-categories.db"));
    const std::string sessionId = "ses_owned_tool_categories";
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = sessionId;
        session.directory = storage.path().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        MaiMessage message;
        message.id = "msg_owned_categories";
        message.role = MaiRole::Assistant;
        message.created = message.completed = 2;
        const auto appendTool = [&](const std::string& name, MaiToolState state) {
            MaiToolPart tool;
            tool.tool = name;
            tool.callId = "call_owned_" + std::to_string(message.parts.size());
            tool.state = state;
            if (name == "exec_command")
                tool.input = R"({"command":"printf '%s' 'Owned long command used to verify a consistent card width across different tool groups'"})";
            tool.output = "Owned synthetic result; no tool was executed.";
            message.parts.push_back({"prt_owned_" + std::to_string(message.parts.size()), std::move(tool), 2});
        };
        appendTool("ssh_exec", MaiToolState::Completed);
        appendTool("curl", MaiToolState::Completed);
        appendTool("openssl", MaiToolState::Completed);
        // Stored parts replay in lexicographic ID order, so separator IDs must
        // share the same monotonic sequence as the surrounding tool parts.
        message.parts.push_back({"prt_owned_3", MaiTextPart{"Owned category boundary A"}, 2});
        appendTool("exec_command", MaiToolState::Error);
        appendTool("file_read", MaiToolState::Completed);
        message.parts.push_back({"prt_owned_6", MaiTextPart{"Owned category boundary B"}, 2});
        appendTool("write_stdin", MaiToolState::Completed);
        appendTool("desktop_process_read", MaiToolState::Completed);
        store->putMessage(sessionId, message);
        QVERIFY(!store->lastWriteError().hasError());
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    QVERIFY2(controller.openError().isEmpty(), qPrintable(controller.openError()));
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(QString::fromStdString(sessionId));
    QTRY_COMPARE(panel.findChildren<QPushButton*>(QStringLiteral("agentToolGroupDisclosure")).size(), 3);
    const QStringList expected{QStringLiteral("内置工具调用 3 次 · 已完成"),
                               QStringLiteral("内置工具调用 1 次 · Shell 执行 1 次 · 有失败"),
                               QStringLiteral("Shell 执行 2 次 · 已完成")};
    const auto buttons = panel.findChildren<QPushButton*>(QStringLiteral("agentToolGroupDisclosure"));
    for (int i = 0; i < buttons.size(); ++i) {
        QCOMPARE(buttons[i]->text(), QStringLiteral("⌘  %1").arg(expected[i]));
        auto* arrow = buttons[i]->findChild<QWidget*>(QStringLiteral("agentToolGroupChevron"));
        QVERIFY(arrow);
        auto* group = static_cast<AgentToolGroupWidget*>(buttons[i]->parentWidget());
        QVERIFY(!group->isExpanded());
        buttons[i]->click();
        QCOMPARE(buttons[i]->text(), QStringLiteral("⌘  %1").arg(expected[i]));
        QVERIFY(group->isExpanded());
        buttons[i]->click();
    }
    QVERIFY(captureAgentFixture(panel, QStringLiteral("tool-categories-local-owned")));
    for (auto* button : buttons) button->click();
    QList<AgentToolDetailRow*> cards;
    for (auto* widget : panel.findChildren<QWidget*>())
        if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget)) cards.append(detail);
    QCOMPARE(cards.size(), 7);
    for (int width : {1000, 680}) {
        panel.resize(width, 820);
        QCoreApplication::processEvents();
        QTRY_VERIFY(cards.first()->width() > panel.width() / 2);
        // The first member may be virtualized when expanding a run adds a
        // scrollbar. Establish the reference width after it is exposed.
        int cardWidth = 0;
        int left = 0;
        for (auto* card : cards) {
            // The shared detail renderer opens fields directly. Seven field
            // trees need not fit one viewport; expose each before checking its
            // title, rather than treating virtualized offscreen rows as absent.
            auto* view = panel.findChild<MarkdownView*>();
            QVERIFY(view);
            auto* bar = view->verticalScrollBar();
            QWidget* root = card;
            while (root->parentWidget() && root->parentWidget() != view->viewport()) root = root->parentWidget();
            const QString item = root->property("sourceItemId").toString();
            QVERIFY(view->contains(item));
            const int top = qRound(view->itemRect(item).top()) + card->mapTo(root, QPoint()).y();
            bar->setValue(top - UiZoom::s(48));
            QCoreApplication::processEvents();
            QTRY_VERIFY(card->isVisible());
            if (card == cards.first()) {
                cardWidth = card->width();
                left = card->mapTo(&panel, QPoint()).x();
            }
            QCOMPARE(card->width(), cardWidth);
            QCOMPARE(card->mapTo(&panel, QPoint()).x(), left);
            QVERIFY(left + cardWidth <= panel.width());
            auto* title = card->findChild<QPushButton*>(QStringLiteral("remoteAgentToolDisclosure"));
            QVERIFY(title && !title->text().isEmpty());
            QVERIFY(title->isVisible());
            QVERIFY(title->width() > UiZoom::s(100));
        }
        QVERIFY(captureAgentFixture(panel, QStringLiteral("uniform-tool-cards-%1").arg(width)));
    }
}

namespace {
QString batchHistoryMessageId(const QString& session, int index) {
    return QStringLiteral("msg_%1_%2").arg(session).arg(index, 4, 10, QLatin1Char('0'));
}

// Owned completed receipts exercise whole-message projection without executing
// a tool or asking the model. Every row has content on both sides of its tool.
bool writeBatchHistoryFixture(const QString& database, const QString& directory, const QStringList& sessions,
                              int messageCount = 80) {
    auto opened = makeMaiSqliteStore(database.toUtf8().toStdString());
    if (!opened) return false;
    auto store = std::move(opened.value());
    for (const QString& id : sessions) {
        MaiSession session;
        session.id = id.toStdString();
        session.directory = directory.toUtf8().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        for (int index = 0; index < messageCount; ++index) {
            const QString messageId = batchHistoryMessageId(id, index);
            MaiMessage message;
            message.id = messageId.toStdString();
            message.role = MaiRole::Assistant;
            message.created = message.completed = index + 1;
            const QString first = QStringLiteral("Owned batch row %1 begins.\n\n").arg(index) +
                                  QStringLiteral("The retained reading anchor belongs to this completed message.\n\n")
                                      .repeated(4);
            const QString last =
                QStringLiteral("Owned batch row %1 ends after the tool.\n\n").arg(index) +
                QStringLiteral(
                    "Its final source part and message time must arrive with the same owner.\n\n")
                    .repeated(2);
            message.parts.push_back(
                {(messageId + QStringLiteral("-first")).toStdString(), MaiTextPart{first.toStdString()}, index + 1});
            MaiToolPart tool;
            tool.callId = (messageId + QStringLiteral("-tool")).toStdString();
            tool.tool = "exec_command";
            tool.input = R"({"cmd":"owned batch fixture only"})";
            tool.output = "Owned completed receipt";
            tool.state = MaiToolState::Completed;
            // SQLite's canonical part order is ID order, independent of the
            // insertion vector. Model call IDs are a separate source identity.
            const auto toolPartId =
                (messageId + QStringLiteral("-intermediate-tool")).toStdString();
            message.parts.push_back({toolPartId, std::move(tool), index + 1});
            message.parts.push_back(
                {(messageId + QStringLiteral("-last")).toStdString(), MaiTextPart{last.toStdString()}, index + 1});
            store->putMessage(session.id, message);
            MaiMessage roundTrip;
            if (!store->getMessage(session.id, message.id, roundTrip) ||
                roundTrip.parts.size() != 3 ||
                roundTrip.parts[0].id != (messageId + QStringLiteral("-first")).toStdString() ||
                roundTrip.parts[1].id != toolPartId ||
                roundTrip.parts[2].id != (messageId + QStringLiteral("-last")).toStdString())
                return false;
        }
    }
    return !store->lastWriteError().hasError();
}

int renderedBatchMessageCount(const MarkdownView& view, const QString& session) {
    int count = 0;
    for (int index = 0; index < 80; ++index)
        count += view.contains(batchHistoryMessageId(session, index) + QStringLiteral("-first"));
    return count;
}

ConversationMessageView* batchHistoryTailRow(const AgentChatPanel& panel,
                                             const QString& messageId) {
    return CreatorMessageRowTestHelpers::owner(panel, messageId);
}
}  // namespace

void AgentPanelSessionTest::coldHistoryYieldsAfterOneSlowOwner() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const auto database = storage.filePath("slow-owner-admission.db");
    const QString session = "ses_slow_owner_admission";
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    struct SlowAdmission final : QObject {
        QSet<QString> owners;
        bool eventFilter(QObject*, QEvent* event) override {
            if (event->type() == QEvent::ChildAdded)
                if (auto* row = dynamic_cast<ConversationMessageView*>(static_cast<QChildEvent*>(event)->child());
                    row && !owners.contains(row->logicalMessageId())) {
                    owners.insert(row->logicalMessageId());
                    // Owned row-admission gate only: simulate expensive GUI
                    // work without changing a server, store or product clock.
                    QTest::qSleep(10);
                }
            return false;
        }
    } slow;
    view->viewport()->installEventFilter(&slow);
    const auto detach = qScopeGuard([&] { view->viewport()->removeEventFilter(&slow); });
    panel.openSession(session);
    const QString latest = batchHistoryMessageId(session, 79);
    QVERIFY(waitForCreatorItem(*view, latest + "-first"));
    QCOMPARE(renderedBatchMessageCount(*view, session), 1);
    QPointer<ConversationMessageView> original = batchHistoryTailRow(panel, latest);
    QVERIFY(original);
    const QString tail = CreatorMessageRowTestHelpers::tailItem(*view, latest);
    const qreal initialBottom = view->itemRect(tail).bottom() - view->verticalScrollBar()->value();
    const int firstHeight = view->viewport()->height();
    const auto capture = qEnvironmentVariable("MAICHAT_OWNED_FILL_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(panel.grab().save(capture + "-first.png"));
    view->viewport()->removeEventFilter(&slow);
    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 40);
    if (!capture.isEmpty()) QVERIFY(panel.grab().save(capture + "-final.png"));
    qInfo() << "owned first and final tail" << initialBottom
            << view->itemRect(tail).bottom() - view->verticalScrollBar()->value()
            << "viewport heights" << firstHeight << view->viewport()->height();
    QCOMPARE(batchHistoryTailRow(panel, latest), original.data());
    QTRY_VERIFY(view->isAtBottom());
    QTRY_VERIFY(qAbs(view->itemRect(tail).bottom() - view->verticalScrollBar()->value() - initialBottom) <= 1);
}

namespace {
// Count full root pages on this fixture only. Descendant discovery and the
// freshness checks are allowed, but must not materialize the same page twice.
struct OwnedRootPageProbe {
    inline static std::atomic_int pages{0};
    inline static QString path;
    static int attach(sqlite3* db, char**, const sqlite3_api_routines*) {
        if (QFileInfo(QString::fromUtf8(sqlite3_db_filename(db, "main"))).canonicalFilePath() != path)
            return SQLITE_OK;
        return sqlite3_trace_v2(db, SQLITE_TRACE_STMT, [](unsigned, void*, void* raw, void*) {
            auto* statement = static_cast<sqlite3_stmt*>(raw);
            const QByteArray sql(sqlite3_sql(statement));
            // 根会话分页现在同时读取本机轮次状态。保留游标、排序和实际页长检查，
            // 排除子任务、导入快照及按 ID 查询单条消息的语句。
            if (sql.contains("FROM messages m LEFT JOIN mai_chat_text") &&
                sql.contains("context_import_id IS NULL AND m.id<?2") &&
                sql.contains("ORDER BY m.id DESC LIMIT")) {
                char* expanded = sqlite3_expanded_sql(statement);
                if (expanded && QByteArray(expanded).endsWith("LIMIT 150")) ++pages;
                sqlite3_free(expanded);
            }
            return 0;
        }, nullptr);
    }
};
} // namespace

void AgentPanelSessionTest::backgroundPreparationBoundsOwnersAndMessages() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const auto database = storage.filePath("preparation-budget.db");
    const QStringList owners{"ses_prepare_1", "ses_prepare_2", "ses_prepare_3", "ses_prepare_4", "ses_prepare_5"};
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), owners, 180));
    OwnedRootPageProbe::pages = 0;
    OwnedRootPageProbe::path = QFileInfo(database).canonicalFilePath();
    QVERIFY(!OwnedRootPageProbe::path.isEmpty());
    const auto probe = reinterpret_cast<void (*)()>(&OwnedRootPageProbe::attach);
    QCOMPARE(sqlite3_auto_extension(probe), SQLITE_OK);
    const auto cleanup = qScopeGuard([probe] { sqlite3_cancel_auto_extension(probe); });
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    QSignalSpy prepared(&panel, &AgentChatPanel::historyPreparationReady);
    panel.prepareRecentHistory(owners);
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 4, 10000);
    QSet<QString> actual;
    for (const auto& receipt : prepared) {
        actual.insert(receipt.at(0).toString());
        QCOMPARE(receipt.at(1).toInt(), 150);
    }
    QCOMPARE(actual, QSet<QString>(owners.begin(), owners.begin() + 4));
    QCOMPARE(OwnedRootPageProbe::pages.load(), 4);
    QCOMPARE(panel.sessionId(), QString());
    QVERIFY(CreatorMessageRowTestHelpers::ownerRows(panel).isEmpty());
}

void AgentPanelSessionTest::coldHistoryAppearsInBatchesWithoutLosingMessageParts_data() {
    QTest::addColumn<bool>("prewarm");
    QTest::newRow("ordinary") << false;
    QTest::newRow("prewarmed") << true;
}

void AgentPanelSessionTest::coldHistoryAppearsInBatchesWithoutLosingMessageParts() {
    QFETCH(bool, prewarm);
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-history.db"));
    const QString session = QStringLiteral("ses_batch_complete");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);

    if (prewarm) {
        QSignalSpy prepared(&panel, &AgentChatPanel::historyPreparationReady);
        panel.prepareRecentHistory({session});
        QTRY_COMPARE(prepared.size(), 1);
        QCOMPARE(prepared.first().at(1).toInt(), 80);
    }
    QSignalSpy pageReady(&panel, SIGNAL(historyPageReady(QString)));
    QVERIFY(pageReady.isValid());
    panel.openSession(session);
    // The first worker delivery projects up to six complete recent messages; the
    // remaining fetched owners stay deferred until later GUI turns.
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(session, 79) + QStringLiteral("-first")));
    const int initialOwners = renderedBatchMessageCount(*view, session);
    QVERIFY(initialOwners >= 1 && initialOwners <= 6);
    QCOMPARE(pageReady.count(), 0);
    QCOMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), initialOwners);
    for (int index = 0; index < 80; ++index) {
        const QString messageId = batchHistoryMessageId(session, index);
        const bool expected = index >= 80 - initialOwners;
        QCOMPARE(view->contains(messageId + QStringLiteral("-first")), expected);
        QCOMPARE(view->contains(messageId + QStringLiteral("-last")), expected);
        QCOMPARE(view->contains(CreatorMessageRowTestHelpers::tailItem(*view, messageId)),
                 expected);
    }

    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 40);
    QTRY_COMPARE(pageReady.count(), 1);
    QCOMPARE(pageReady.front().front().toString(), session);
    qreal previousBottom = -1;
    for (int index = 40; index < 80; ++index) {
        const QString messageId = batchHistoryMessageId(session, index);
        QVERIFY(view->contains(messageId + QStringLiteral("-last")));
        QVERIFY(view->contains(CreatorMessageRowTestHelpers::tailItem(*view, messageId)));
        const QRectF first = view->itemRect(messageId + QStringLiteral("-first"));
        const QRectF last = view->itemRect(messageId + QStringLiteral("-last"));
        const QRectF tail =
            view->itemRect(CreatorMessageRowTestHelpers::tailItem(*view, messageId));
        QVERIFY(first.top() >= previousBottom);
        QVERIFY(last.top() >= first.bottom());
        QCOMPARE(tail, last);
        QCOMPARE(CreatorMessageRowTestHelpers::timestampFragments(*view, messageId), 1);
        previousBottom = tail.bottom();
    }
    QCOMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), 40);
    QTRY_VERIFY(view->isAtBottom());
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
    requestEarlierCreatorHistory(*view);
    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 80);
    // Materialization precedes its queued publication. Finish this distinct
    // older-page boundary before clearing the spy for the empty-page probe.
    QTRY_COMPARE(pageReady.count(), 2);
    // A full forty-row database page needs an empty-page probe to establish
    // that no earlier history remains; this is the existing paging contract.
    pageReady.clear();
    requestEarlierCreatorHistory(*view);
    QTRY_COMPARE(pageReady.count(), 1);
    QCOMPARE(renderedBatchMessageCount(*view, session), 80);
    requestEarlierCreatorHistory(*view);
    QTest::qWait(30);
    QCOMPARE(pageReady.count(), 1);  // Exhausted history does not enqueue another read.
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
}

void AgentPanelSessionTest::coldHistoryBatchSwitchDoesNotLeakAndCachedPageResumes() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-switch.db"));
    const QString first = QStringLiteral("ses_batch_first");
    const QString second = QStringLiteral("ses_batch_second");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {first, second}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);

    panel.openSession(first);
    QVERIFY(waitForCreatorItem(*view, batchHistoryMessageId(first, 79) + QStringLiteral("-first")));
    QVERIFY(renderedBatchMessageCount(*view, first) >= 1 && renderedBatchMessageCount(*view, first) <= 6);
    const QString latest = batchHistoryMessageId(first, 79);
    QPointer<ConversationMessageView> original = batchHistoryTailRow(panel, latest);
    QVERIFY(original);
    // Leave while the first page's deferred work is still queued.
    panel.openSession(second);
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(second, 79) + QStringLiteral("-first")));
    QVERIFY(renderedBatchMessageCount(*view, second) >= 1 && renderedBatchMessageCount(*view, second) <= 6);
    QCOMPARE(renderedBatchMessageCount(*view, first), 0);
    QTRY_COMPARE(renderedBatchMessageCount(*view, second), 40);
    QCOMPARE(renderedBatchMessageCount(*view, first), 0);
    QVERIFY(original && original->isHidden());

    panel.openSession(first);
    QCOMPARE(batchHistoryTailRow(panel, latest), original.data());
    QTRY_COMPARE(renderedBatchMessageCount(*view, first), 40);
    QCOMPARE(renderedBatchMessageCount(*view, second), 0);
    QVERIFY(original && original->isVisible());
    int firstOwners = 0;
    for (auto* button : CreatorMessageRowTestHelpers::ownerRows(panel))
        firstOwners += button->property("sourceMessageId")
                           .toString()
                           .startsWith(QStringLiteral("msg_") + first + QLatin1Char('_'));
    QCOMPARE(firstOwners, 40);
    QVERIFY(view->contains(batchHistoryMessageId(first, 40) + QStringLiteral("-last")));
    QVERIFY(!view->contains(batchHistoryMessageId(first, 39) + QStringLiteral("-first")));
}

void AgentPanelSessionTest::coldHistoryBatchesPreserveScrollPosition_data() {
    QTest::addColumn<bool>("followBottom");
    QTest::newRow("reading-anchor") << false;
    QTest::newRow("following-bottom") << true;
}

void AgentPanelSessionTest::coldHistoryBatchesPreserveScrollPosition() {
    QFETCH(bool, followBottom);
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-scroll.db"));
    const QString session = QStringLiteral("ses_batch_scroll");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(session);
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(session, 79) + QStringLiteral("-first")));
    QVERIFY(renderedBatchMessageCount(*view, session) >= 1 && renderedBatchMessageCount(*view, session) <= 6);
    auto* bar = view->verticalScrollBar();
    QVERIFY(bar->maximum() > 0);
    const QString anchor = batchHistoryMessageId(session, 76) + QStringLiteral("-first");
    QVERIFY(waitForCreatorItem(*view, anchor));
    if (followBottom)
        view->scrollToBottom();
    else
        bar->setValue(qRound(view->itemRect(anchor).top()) + 10);
    const qreal originalOffset = view->itemRect(anchor).top() - bar->value();
    QCOMPARE(view->isAtBottom(), followBottom);

    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 40);
    if (followBottom)
        QTRY_VERIFY(view->isAtBottom());
    else {
        QTRY_VERIFY(qAbs(view->itemRect(anchor).top() - bar->value() - originalOffset) <= 2.0);
        QVERIFY(!view->isAtBottom());
    }
}

void AgentPanelSessionTest::coldHistoryBatchCallbacksCannotRestoreClearedMessages() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-clear.db"));
    const QString session = QStringLiteral("ses_batch_clear");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(session);
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(session, 79) + QStringLiteral("-first")));
    QVERIFY(renderedBatchMessageCount(*view, session) >= 1 && renderedBatchMessageCount(*view, session) <= 6);
    QVERIFY(controller.agent().submit(MaiClearMessages{session.toStdString()}));
    controller.agent().waitIdle();
    QSignalSpy clearedReady(&panel, SIGNAL(historyPageReady(QString)));
    panel.openSession(session);
    QTRY_VERIFY(!clearedReady.isEmpty());
    QVERIFY(view->isEmpty());
    bool callbacksVisited = false;
    QTimer::singleShot(0, &panel, [&callbacksVisited] { callbacksVisited = true; });
    QTRY_VERIFY(callbacksVisited);
    QVERIFY(view->isEmpty());
    QCOMPARE(renderedBatchMessageCount(*view, session), 0);
    QVERIFY(controller.agent().listMessagesPage(session.toStdString(), {}, 40).empty());
}

void AgentPanelSessionTest::coldHistoryUpwardGestureFinishesPendingPage_data() {
    QTest::addColumn<int>("messageCount");
    QTest::newRow("full-page-before-older-page") << 80;
    QTest::newRow("short-page-finish-and-hide") << 10;
}

void AgentPanelSessionTest::coldHistoryUpwardGestureFinishesPendingPage() {
    QFETCH(int, messageCount);
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-older.db"));
    const QString session = QStringLiteral("ses_batch_older");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}, messageCount));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(session);
    QVERIFY(waitForCreatorItem(
        *view, batchHistoryMessageId(session, messageCount - 1) + QStringLiteral("-first")));
    const int initialOwners = renderedBatchMessageCount(*view, session);
    QVERIFY(initialOwners >= 1 && initialOwners <= 6);
    QPointer<ConversationMessageView> original =
        batchHistoryTailRow(panel, batchHistoryMessageId(session, messageCount - 1));
    QVERIFY(original);

    // An upward gesture may consume a pending batch or leave the queued fill
    // to do it. It must never skip that page and fetch older database rows.
    requestEarlierCreatorHistory(*view);
    const int afterClick = renderedBatchMessageCount(*view, session);
    QVERIFY(afterClick >= initialOwners && afterClick <= qMin(initialOwners + 6, messageCount));
    const int currentPageStart = qMax(0, messageCount - 40);
    for (int index = 0; index < currentPageStart; ++index) {
        const QString messageId = batchHistoryMessageId(session, index);
        QVERIFY(!view->contains(messageId + QStringLiteral("-first")));
        QVERIFY(!view->contains(messageId + QStringLiteral("-last")));
        QVERIFY(!view->contains(CreatorMessageRowTestHelpers::tailItem(*view, messageId)));
    }
    QTRY_COMPARE(renderedBatchMessageCount(*view, session), qMin(40, messageCount));

    // Verify the pending page before allowing a second, ordinary older-page
    // request; then verify that its cursor did not skip or duplicate a row.
    for (int pass = 0; pass < (messageCount > 40 ? 2 : 1); ++pass) {
        const int firstIndex = pass == 0 ? currentPageStart : 0;
        qreal previousBottom = -1;
        for (int index = firstIndex; index < messageCount; ++index) {
            const QString messageId = batchHistoryMessageId(session, index);
            QVERIFY(view->contains(messageId + QStringLiteral("-first")));
            QVERIFY(view->contains(messageId + QStringLiteral("-last")));
            QVERIFY(view->contains(CreatorMessageRowTestHelpers::tailItem(*view, messageId)));
            const QRectF first = view->itemRect(messageId + QStringLiteral("-first"));
            const QRectF last = view->itemRect(messageId + QStringLiteral("-last"));
            const QRectF tail =
                view->itemRect(CreatorMessageRowTestHelpers::tailItem(*view, messageId));
            QVERIFY(first.top() >= previousBottom);
            QVERIFY(last.top() >= first.bottom());
            QCOMPARE(tail, last);
            QCOMPARE(CreatorMessageRowTestHelpers::timestampFragments(*view, messageId), 1);
            previousBottom = tail.bottom();
        }
        QCOMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), messageCount - firstIndex);
        QCOMPARE(batchHistoryTailRow(panel, batchHistoryMessageId(session, messageCount - 1)),
                 original.data());
        // Upward paging puts the latest source row outside the viewport; the view
        // intentionally hides offscreen widgets. Bring this retained object
        // back into view before asserting visibility, then resume reading.
        const int readingPosition = view->verticalScrollBar()->value();
        view->scrollToBottom();
        QTest::qWait(1);  // Let this owned viewport deliver pending layout/paint.
        QTRY_VERIFY(original && original->isVisible());
        view->verticalScrollBar()->setValue(readingPosition);
        QTest::qWait(1);
        QCOMPARE(view->verticalScrollBar()->value(), readingPosition);
        if (pass == 0 && messageCount > 40) {
            requestEarlierCreatorHistory(*view);
            QTRY_COMPARE(renderedBatchMessageCount(*view, session), messageCount);
        }
    }
    if (messageCount > 40) {
        // The second full page has eighty rows in total, but exhaustion is
        // authoritative only after probing the following empty database page.
        requestEarlierCreatorHistory(*view);
        QCOMPARE(renderedBatchMessageCount(*view, session), messageCount);
    }
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
}

void AgentPanelSessionTest::coldHistoryBatchReadsRevisedPendingMessageFromStore() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-revised.db"));
    const QString session = QStringLiteral("ses_batch_revised");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy prepared(&panel, &AgentChatPanel::historyPreparationReady);
    panel.prepareRecentHistory({session});
    QTRY_COMPARE(prepared.size(), 1);
    QCOMPARE(prepared.first().at(0).toString(), session);
    QCOMPARE(prepared.first().at(1).toInt(), 80);
    panel.openSession(session);
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(session, 79) + QStringLiteral("-first")));
    QVERIFY(renderedBatchMessageCount(*view, session) >= 1 && renderedBatchMessageCount(*view, session) <= 6);
    const QString revisedId = batchHistoryMessageId(session, 40);
    QVERIFY(!view->contains(revisedId + QStringLiteral("-first")));
    const QString latest = batchHistoryMessageId(session, 79);
    QPointer<ConversationMessageView> original = batchHistoryTailRow(panel, latest);
    QVERIFY(original);

    // Change this owned database before the first queued fill gets an event-loop
    // turn. Its initial page snapshot must not replace the current stored row.
    MaiMessage revised;
    QVERIFY(controller.agent().getMessage(session.toStdString(), revisedId.toStdString(), revised));
    const QString firstText = QStringLiteral("Authoritative revised first body for pending row 40.");
    const QString lastText = QStringLiteral("Authoritative revised final body for pending row 40.");
    const QString output = QStringLiteral("Authoritative revised receipt for pending row 40.");
    for (MaiMessagePart& part : revised.parts) {
        if (part.id == (revisedId + QStringLiteral("-first")).toStdString()) {
            auto* body = std::get_if<MaiTextPart>(&part.body);
            QVERIFY(body);
            body->text = firstText.toStdString();
        } else if (part.id == (revisedId + QStringLiteral("-last")).toStdString()) {
            auto* body = std::get_if<MaiTextPart>(&part.body);
            QVERIFY(body);
            body->text = lastText.toStdString();
        } else if (part.id == (revisedId + QStringLiteral("-intermediate-tool")).toStdString()) {
            auto* body = std::get_if<MaiToolPart>(&part.body);
            QVERIFY(body);
            body->output = output.toStdString();
        }
    }
    {
        auto opened = makeMaiSqliteStore(database.toUtf8().toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        store->putMessage(session.toStdString(), revised);
        QVERIFY(!store->lastWriteError().hasError());
    }
    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 40);
    const QString text = selectedDocumentText(*view);
    QVERIFY(text.contains(firstText));
    QVERIFY(text.contains(lastText));
    QVERIFY(!text.contains(QStringLiteral("Owned batch row 40 begins.")));
    QVERIFY(!text.contains(QStringLiteral("Owned batch row 40 ends after the tool.")));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), 40);
    QCOMPARE(batchHistoryTailRow(panel, latest), original.data());
    QVERIFY(original && original->isVisible());

    auto* owner = CreatorMessageRowTestHelpers::fragment(
        *view, revisedId + QStringLiteral("-intermediate-tool"));
    QVERIFY(owner);
    auto* tool = owner->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(tool);
    QCOMPARE(tool->presentation().messageId, revisedId);
    QCOMPARE(tool->presentation().partId, revisedId + QStringLiteral("-intermediate-tool"));
    view->verticalScrollBar()->setValue(
        qRound(view->itemRect(revisedId + QStringLiteral("-intermediate-tool")).top()));
    QTRY_VERIFY(owner->isVisible());
    QTest::mouseClick(tool->disclosureButton(), Qt::LeftButton);
    auto* memberDisclosure = owner->findChild<QPushButton*>(QStringLiteral("remoteAgentToolDisclosure"));
    QVERIFY(memberDisclosure);
    QTest::mouseClick(memberDisclosure, Qt::LeftButton);
    const auto outputField = [owner]() -> QLabel* {
        for (auto* label : owner->findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
            if (label->property("detailField") == QStringLiteral("output")) return label;
        return nullptr;
    };
    QTRY_VERIFY(outputField() && outputField()->text().contains(output));
    QVERIFY(!outputField()->text().contains(QStringLiteral("Owned completed receipt")));
}

void AgentPanelSessionTest::deferredHistoryRestoreDoesNotOverrideNewUserScroll() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("batch-new-scroll.db"));
    const QString session = QStringLiteral("ses_batch_new_scroll");
    QVERIFY(writeBatchHistoryFixture(database, storage.path(), {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(session);
    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 40);
    QCoreApplication::processEvents();

    requestEarlierCreatorHistory(*view);
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(session, 39) + QStringLiteral("-first")));
    const int afterClick = renderedBatchMessageCount(*view, session);
    QVERIFY(afterClick > 40 && afterClick <= 46);
    auto* bar = view->verticalScrollBar();
    const int restoredPosition = bar->value();
    const QString anchor = batchHistoryMessageId(session, 60) + QStringLiteral("-first");
    // The user moves after synchronous restoration, before its deferred retry.
    // Later prepends may change content coordinates but must retain this choice.
    bar->setValue(qRound(view->itemRect(anchor).top()) + 17);
    QVERIFY(qAbs(bar->value() - restoredPosition) > view->viewport()->height());
    QVERIFY(!view->isAtBottom());
    const qreal expectedOffset = view->itemRect(anchor).top() - bar->value();

    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 80);
    QCoreApplication::processEvents();
    const qreal actualOffset = view->itemRect(anchor).top() - bar->value();
    QVERIFY2(qAbs(actualOffset - expectedOffset) <= 2.0,
             qPrintable(QStringLiteral("Deferred restore replaced the new reading position: expected %1, actual %2")
                            .arg(expectedOffset).arg(actualOffset)));
    QVERIFY(!view->isAtBottom());
}

void AgentPanelSessionTest::pendingHistoryWorkspaceChangeRefreshesAuthoritativeMetadata() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    QDir workspaces(storage.path());
    QVERIFY(workspaces.mkdir(QStringLiteral("workspace-a")));
    QVERIFY(workspaces.mkdir(QStringLiteral("workspace-b")));
    const QString firstDirectory = QFileInfo(workspaces.filePath(QStringLiteral("workspace-a"))).canonicalFilePath();
    const QString secondDirectory = QFileInfo(workspaces.filePath(QStringLiteral("workspace-b"))).canonicalFilePath();
    const QString database = storage.filePath(QStringLiteral("batch-workspace.db"));
    const QString session = QStringLiteral("ses_batch_workspace");
    QVERIFY(writeBatchHistoryFixture(database, firstDirectory, {session}));
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    auto* workspaceButton = panel.findChild<QPushButton*>(QStringLiteral("agentChooseWorkspaceButton"));
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(view && workspaceButton && editor);
    panel.openSession(session);
    QVERIFY(
        waitForCreatorItem(*view, batchHistoryMessageId(session, 79) + QStringLiteral("-first")));
    QVERIFY(renderedBatchMessageCount(*view, session) >= 1 && renderedBatchMessageCount(*view, session) <= 6);
    QVERIFY(workspaceButton->toolTip().contains(QDir::toNativeSeparators(firstDirectory)));
    const QString draft = QStringLiteral("Keep this owned draft while the pending workspace changes.");
    editor->setPlainText(draft);

    // Remote workspace changes use this public controller path without opening
    // the panel again. The next fill must reconcile metadata from the same store.
    QVERIFY(controller.setSessionDirectory(session, secondDirectory));
    QTRY_COMPARE(renderedBatchMessageCount(*view, session), 40);
    QTRY_VERIFY(workspaceButton->toolTip().contains(QDir::toNativeSeparators(secondDirectory)));
    QVERIFY(!workspaceButton->toolTip().contains(QDir::toNativeSeparators(firstDirectory)));
    QTRY_COMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), 40);
    for (int index = 0; index < 80; ++index) {
        const QString messageId = batchHistoryMessageId(session, index);
        const bool expected = index >= 40;
        QCOMPARE(view->contains(messageId + QStringLiteral("-first")), expected);
        QCOMPARE(view->contains(messageId + QStringLiteral("-last")), expected);
        QCOMPARE(view->contains(CreatorMessageRowTestHelpers::tailItem(*view, messageId)),
                 expected);
    }
    QCOMPARE(panel.sessionId(), session);
    QCOMPARE(editor->toPlainText(), draft);
    QVERIFY(!controller.agent().isBusy(session.toStdString()));
}

void AgentPanelSessionTest::historyOpensLatestPageAndPrependsWithoutMovingReadingAnchor() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("paged-history.db"));
    const std::string sessionId = "ses_paged_fixture";
    {
        auto opened = makeMaiSqliteStore(database.toUtf8().toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = sessionId;
        session.directory = storage.path().toUtf8().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        for (int i = 0; i < 121; ++i) {
            MaiMessage message;
            message.id = QStringLiteral("msg_page_%1").arg(i, 4, 10, QLatin1Char('0')).toStdString();
            message.created = i + 1;
            message.completed = i + 1;
            message.parts.push_back(
                {"prt_" + message.id,
                 MaiTextPart{"Fixture history line " + std::to_string(i) + "\nMore fixture lines\nThird fixture line"},
                 i + 1});
            store->putMessage(sessionId, message);
        }
        QVERIFY(!store->lastWriteError().hasError());
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    panel.openSession(QString::fromStdString(sessionId));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(view->contains(QStringLiteral("prt_msg_page_0120")));
    QVERIFY(!view->contains(QStringLiteral("prt_msg_page_0080")));
    QTRY_COMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), 40);
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
    QCoreApplication::processEvents();
    auto* bar = view->verticalScrollBar();
    const QString anchorOwner = QStringLiteral("msg_page_0082");
    const QString anchor = QStringLiteral("prt_") + anchorOwner;
    bar->setValue(qMin(100, bar->maximum()));
    QPointer<ConversationMessageView> existingRow;
    for (auto* quote : CreatorMessageRowTestHelpers::ownerRows(panel))
        if (quote->logicalMessageId() == anchorOwner) existingRow = quote;
    QVERIFY(existingRow);
    requestEarlierCreatorHistory(*view);
    const qreal viewportOffset = view->itemRect(anchor).top() - bar->value();
    const auto formerHead = QStringLiteral("prt_msg_page_0081");
    const auto headBefore = view->itemRect(formerHead).translated(0, -bar->value());
    QTRY_VERIFY(view->contains(QStringLiteral("prt_msg_page_0041")));
    qInfo() << "owned prepend positions" << viewportOffset << view->itemRect(anchor).top() - bar->value()
            << "old first row" << headBefore << view->itemRect(formerHead).translated(0, -bar->value());
    QVERIFY(!view->contains(QStringLiteral("prt_msg_page_0040")));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), 80);
    QTRY_VERIFY(qAbs(view->itemRect(anchor).top() - bar->value() - viewportOffset) <= 2.0);
    QVERIFY(existingRow);  // Prepending must not recreate existing message rows.
    requestEarlierCreatorHistory(*view);
    QTRY_VERIFY(view->contains(QStringLiteral("prt_msg_page_0001")));
    requestEarlierCreatorHistory(*view);
    QTRY_VERIFY(view->contains(QStringLiteral("prt_msg_page_0000")));
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerRows(panel).size(), 121);
}

// A rich latest page is bounded by messages, yet contains hundreds of tool
// controls. Revisiting it must retain those controls instead of recreating them.
void AgentPanelSessionTest::sessionSwitchRetainsUnchangedRenderedMessages_data() {
    QTest::addColumn<int>("sessionCount");
    QTest::addColumn<int>("tableRows");
    QTest::newRow("warm-two") << 2 << 0;
    QTest::newRow("rotation-five") << 5 << 0;
    QTest::newRow("text-twenty") << 20 << 0;
    QTest::newRow("long-cjk-five") << 5 << 32;
    QTest::newRow("long-user-six") << 6 << -1;
}

void AgentPanelSessionTest::sessionSwitchRetainsUnchangedRenderedMessages() {
    QFETCH(int, sessionCount);
    QFETCH(int, tableRows);
    const int messageCount = tableRows < 0 ? 2 : sessionCount == 20 ? 8 : 80;
    const int toolsPerAnswer = tableRows < 0 || sessionCount == 20 ? 0 : 12;
    const QString latestId = QStringLiteral("msg_ses_switch_a_%1").arg(messageCount - 1, 4, 10, QLatin1Char('0'));
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("switch-history.db"));
    QStringList sessions;
    for (int index = 0; index < sessionCount; ++index)
        sessions.append(QStringLiteral("ses_switch_%1").arg(QChar('a' + index)));
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        for (const QString& id : sessions) {
            MaiSession session;
            session.id = id.toStdString();
            session.directory = storage.path().toStdString();
            session.created = session.updated = 1;
            store->putSession(session);
            for (int index = 0; index < messageCount; ++index) {
                MaiMessage message;
                message.id = QStringLiteral("msg_%1_%2").arg(id).arg(index, 4, 10, QLatin1Char('0')).toStdString();
                message.role = index % 2 == 0 ? MaiRole::User : MaiRole::Assistant;
                message.created = message.completed = index + 1;
                QString text =
                    message.role == MaiRole::User
                        ? QStringLiteral("Fixture request %1").arg(index)
                        : QStringLiteral("## Fixture result %1\n\n").arg(index) +
                              QStringLiteral("The stable result contains **formatted text**, `code`, and a table.\n\n")
                                  .repeated(8) +
                              QStringLiteral(
                                  "| Check | Result |\n| --- | --- |\n| Desktop | Ready |\n| Shared core | Ready "
                                  "|\n\n") +
                              QStringLiteral(
                                  "```cpp\nfor (int item = 0; item < 10; ++item) {\n    consume(item);\n}\n```\n");
                if (tableRows < 0) {
                    text = message.role == MaiRole::User
                        ? QStringLiteral("# Owned long instruction\n\n") + QStringLiteral(
                            "## 受控维护样本\n\n- 保留完整日志和已有文件，检查返回结果。\n"
                            "- 这是布局数据，不执行任务、不连接模型或外部服务。\n"
                            "1. 核对 `owned_result`；随后显示读取状态。\n\n").repeated(45)
                        : QStringLiteral("Owned credential-unavailable notice; no model request was executed.");
                }
                if (message.role == MaiRole::Assistant && tableRows > 0) {
                    // Keep message/tool counts identical while independently exercising
                    // CJK table shaping and nested lists from long completed replies.
                    text += QStringLiteral(
                        "\n## 本地会话切换检查\n\n"
                        "| 序号 | 观察项目 | 复现操作 | 验收结果 |\n"
                        "| --- | --- | --- | --- |\n");
                    for (int row = 0; row < tableRows; ++row) {
                        text += QStringLiteral(
                                    "| %1 | 第%2条回答的中文表格与多级清单 | "
                                    "连续选择本地会话并返回原会话，检查较长正文的换行与阅读位置 | "
                                    "正文、表格和工具结果保持完整，原消息控件继续复用 |\n")
                                    .arg(row + 1).arg(index);
                    }
                    text += QStringLiteral("\n### 分组验收清单\n\n");
                    for (int row = 0; row < tableRows; ++row) {
                        const int step = row % 8;
                        if (step == 0) {
                            text += QStringLiteral(
                                        "- 第%1组：重复执行本地会话切换，核对中文正文、表格和清单的显示状态。\n")
                                        .arg(row / 8 + 1);
                        } else if (step == 1 || step == 4) {
                            text += QStringLiteral(
                                        "  - 检查%1：保留当前阅读位置，逐项观察长文本换行和工具摘要是否稳定。\n")
                                        .arg(row + 1);
                        } else {
                            text += QStringLiteral(
                                        "    - 验收%1：返回原会话后继续阅读，确认条目顺序正确且内容没有缺失。\n")
                                        .arg(row + 1);
                        }
                    }
                    text += QLatin1Char('\n');
                }
                message.parts.push_back({"prt_" + message.id, MaiTextPart{text.toStdString()}, index + 1});
                if (message.role == MaiRole::Assistant) {
                    for (int toolIndex = 0; toolIndex < toolsPerAnswer; ++toolIndex) {
                        MaiToolPart tool;
                        tool.callId = "call_" + message.id + "_" + std::to_string(toolIndex);
                        tool.tool = "exec_command";
                        tool.input = R"({"cmd":"fixture only"})";
                        tool.output = std::string(4096, 'x');
                        tool.state = MaiToolState::Completed;
                        message.parts.push_back({tool.callId, std::move(tool), index + 1});
                    }
                }
                store->putMessage(session.id, message);
            }
        }
        QVERIFY(!store->lastWriteError().hasError());
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1100, 750);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const auto oldestPageOwner = [messageCount](const QString& session) {
        return QStringLiteral("msg_%1_%2")
            .arg(session)
            .arg(qMax(0, messageCount - 40), 4, 10, QLatin1Char('0'));
    };
    const auto captureSynchronousStage = [&panel](const QString& stage) {
        const QString output = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
        if (output.isEmpty()) return true;
        if (!QDir().mkpath(output)) return false;
        const QString name = QStringLiteral("session-switch-%1-%2.png")
                                 .arg(QString::fromLatin1(QTest::currentDataTag()), stage);
        // grab/save paints only this owned window and does not pump queued
        // history fills, preserving the actual first projected batch.
        return panel.grab().save(QDir(output).filePath(name));
    };
    QElapsedTimer timer;
    const qint64 memoryBefore = fixturePrivateBytes();
    timer.start();
    const auto page = controller.agent().listMessagesPage(sessions[0].toStdString(), {}, 40);
    const qint64 readUs = timer.nsecsElapsed() / 1000;
    QCOMPARE(page.size(), std::size_t(qMin(40, messageCount)));
    timer.restart();
    panel.openSession(sessions[0]);
    const qint64 coldUs = timer.nsecsElapsed() / 1000;
    // cold_us measures enqueue latency now. First paint must await actual
    // materialization; repainting an empty view would hide the cold read cost.
    QVERIFY(CreatorMessageRowTestHelpers::waitForMessage(*view, latestId));
    view->viewport()->repaint();
    const qint64 coldPaintUs = timer.nsecsElapsed() / 1000;
    // With evidence enabled, complete_us includes first-frame PNG capture/I/O;
    // enqueue and first-materialized-paint timings end before that capture.
    QVERIFY(captureSynchronousStage(QStringLiteral("cold-first-batch")));
    QTRY_VERIFY(bool(CreatorMessageRowTestHelpers::message(*view, oldestPageOwner(sessions[0]))));
    const qint64 coldCompleteUs = timer.nsecsElapsed() / 1000;
    QVERIFY(captureSynchronousStage(QStringLiteral("cold-page-complete")));
    QPointer<ConversationMessageView> original;
    for (auto* button : CreatorMessageRowTestHelpers::ownerRows(panel))
        if (button->property("sourceMessageId").toString() == latestId) original = button;
    QVERIFY(original);
    for (int index = 1; index < sessions.size(); ++index) {
        panel.openSession(sessions[index]);
        QTRY_VERIFY(
            bool(CreatorMessageRowTestHelpers::message(*view, oldestPageOwner(sessions[index]))));
    }
    QSignalSpy revisitReady(&panel, SIGNAL(historyPageReady(QString)));
    QVERIFY(revisitReady.isValid());
    timer.restart();
    panel.openSession(sessions[0]);
    const qint64 revisitUs = timer.nsecsElapsed() / 1000;
    view->viewport()->repaint();
    const qint64 revisitPaintUs = timer.nsecsElapsed() / 1000;
    QVERIFY(captureSynchronousStage(QStringLiteral("revisit-first-frame")));
    const auto currentRevisitReady = [&] {
        for (const auto& event : revisitReady)
            if (event.front().toString() == sessions[0]) return true;
        return false;
    };
    QTRY_VERIFY(currentRevisitReady());
    QVERIFY(bool(CreatorMessageRowTestHelpers::message(*view, oldestPageOwner(sessions[0]))));
    const qint64 revisitCompleteUs = timer.nsecsElapsed() / 1000;
    qInfo("switch_fixture read_us=%lld cold_us=%lld cold_paint_us=%lld revisit_us=%lld revisit_paint_us=%lld", readUs,
          coldUs, coldPaintUs, revisitUs, revisitPaintUs);
    qInfo("switch_fixture cold_complete_us=%lld revisit_complete_us=%lld", coldCompleteUs, revisitCompleteUs);
    qInfo("switch_fixture asynchronous_open=1 cold_us_is_enqueue_latency=1");
    qInfo("switch_fixture sessions=%d retained=%d", sessionCount, original ? 1 : 0);
    qInfo("switch_fixture private_before=%lld private_after=%lld", memoryBefore, fixturePrivateBytes());
    QVERIFY2(original, "The reported five-session working set must reuse its unchanged rendered page");
    QVERIFY(original->isVisible());
    bool latestVisible = false;
    for (auto* button : CreatorMessageRowTestHelpers::ownerRows(panel))
        latestVisible |=
            button->isVisible() && button->property("sourceMessageId").toString() == latestId;
    QVERIFY(latestVisible);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("session-switch-retained-rich-page")));
}

void AgentPanelSessionTest::cachedSessionAddsBackgroundMessagesWithoutReplacingHistory() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString first = controller.createSession(QDir::currentPath());
    const QString second = controller.createSession(QDir::currentPath());
    QVERIFY(controller.sendPrompt(first, QStringLiteral("Stable history fixture")));
    controller.agent().waitIdle();
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    panel.openSession(first);
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QTRY_VERIFY(!CreatorMessageRowTestHelpers::ownerRows(panel).isEmpty());
    QPointer<ConversationMessageView> original;
    for (auto* quote : CreatorMessageRowTestHelpers::ownerRows(panel))
        if (quote->isVisible()) original = quote;
    QVERIFY(original);
    panel.openSession(second);
    QVERIFY(controller.sendPrompt(first, QStringLiteral("Message received while another page was visible")));
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    panel.openSession(first);
    QCoreApplication::processEvents();
    QVERIFY(original && original->isVisible());
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(selectedDocumentText(*view).contains(
        QStringLiteral("Message received while another page was visible")));
    view->selectAll();
    const QString text = CreatorMessageRowTestHelpers::documentText(*view);
    QVERIFY(text.contains(QStringLiteral("Stable history fixture")));
    QVERIFY(text.contains(QStringLiteral("Message received while another page was visible")));
    view->clearSelection();
}

void AgentPanelSessionTest::clearedCachedSessionDoesNotRestoreRemovedHistory() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString first = controller.createSession(QDir::currentPath());
    const QString second = controller.createSession(QDir::currentPath());
    QVERIFY(controller.sendPrompt(first, QStringLiteral("History that will be cleared")));
    controller.agent().waitIdle();
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    panel.openSession(first);
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(second);
    QVERIFY(controller.agent().submit(MaiClearMessages{first.toStdString()}));
    panel.openSession(first);
    auto* view = panel.findChild<MarkdownView*>();
    auto* welcome = panel.findChild<QWidget*>(QStringLiteral("agentWelcomeView"));
    QVERIFY(view && welcome);
    QTRY_VERIFY(view->isEmpty());
    QTRY_VERIFY(welcome->isVisible());
}

void AgentPanelSessionTest::pageBudgetReleasesOversizedPendingMediaWithoutLosingDraft() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString first = controller.createSession(QDir::currentPath());
    const QString second = controller.createSession(QDir::currentPath());
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(first);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && view);
    editor->setPlainText(QStringLiteral("Draft survives memory eviction"));
    // Owned renderer pressure: reserve a pending decoded-media delivery, with
    // no huge allocation or user file. This is not a real media-loader test.
    QPointer<QLabel> pending = new QLabel;
    pending->setProperty("maichatRetainedPixelBytes", 300ULL * 1024 * 1024);
    view->addWidget(QStringLiteral("owned-memory-pressure"), pending);
    bool delivered = false;
    QTimer::singleShot(0, pending, [&] { delivered = true; });
    panel.openSession(second);
    QVERIFY2(pending.isNull(), "An oversized inactive page must be released before reaching the page-count cap");
    QCoreApplication::processEvents();
    QVERIFY(!delivered);
    QCOMPARE(panel.sessionId(), second);
    panel.openSession(first);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Draft survives memory eviction"));
    QVERIFY(!view->contains(QStringLiteral("owned-memory-pressure")));
}

void AgentPanelSessionTest::boundedSessionPagesPreserveComposerDrafts() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    QStringList sessions;
    for (int index = 0; index < 21; ++index) {
        sessions << controller.createSession(QDir::currentPath());
        QVERIFY(controller.sendPrompt(sessions.back(), QStringLiteral("Page fixture %1").arg(index)));
        controller.agent().waitIdle();
    }
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* editor = panel.findChild<QTextEdit*>();
    QVERIFY(editor);
    const auto visibleQuote = [&panel]() -> ConversationMessageView* {
        for (auto* quote : CreatorMessageRowTestHelpers::ownerRows(panel))
            if (quote->isVisible()) return quote;
        return nullptr;
    };
    panel.openSession(sessions[0]);
    QTRY_VERIFY(visibleQuote());
    QPointer<ConversationMessageView> firstQuote = visibleQuote();
    QVERIFY(firstQuote);
    editor->setPlainText(QStringLiteral("Draft belongs to the first page"));
    panel.openSession(sessions[1]);
    QTRY_VERIFY(visibleQuote());
    QPointer<ConversationMessageView> secondQuote = visibleQuote();
    QVERIFY(secondQuote);
    panel.openSession(sessions[2]);
    panel.openSession(sessions[0]);
    QCoreApplication::processEvents();
    QVERIFY(firstQuote && firstQuote->isVisible());
    QCOMPARE(editor->toPlainText(), QStringLiteral("Draft belongs to the first page"));
    for (int index = 3; index < sessions.size(); ++index) {
        if (index < 20) QVERIFY(secondQuote);
        panel.openSession(sessions[index]);
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY2(secondQuote.isNull(), "The least recently used twenty-first page must release retained widgets");
    panel.openSession(sessions[0]);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Draft belongs to the first page"));
    QVERIFY(firstQuote && firstQuote->isVisible());
}

void AgentPanelSessionTest::answeredCachedQuestionDoesNotReclaimComposer() {
    AgentController controller(std::make_unique<QuestionModel>(), QString());
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString first = controller.createSession(QDir::currentPath());
    const QString second = controller.createSession(QDir::currentPath());
    panel.openSession(first);
    auto* editor = panel.findChild<QTextEdit*>();
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor && send);
    editor->setPlainText(QStringLiteral("ask me"));
    send->click();
    QTRY_COMPARE(controller.pendingQuestions().size(), std::size_t(1));
    QTRY_VERIFY(panel.findChild<MarkdownView*>()->contains(
        QString::fromStdString(controller.pendingQuestions().front().partId) + QStringLiteral("-question")));
    QTRY_COMPARE(send->toolTip(), QStringLiteral("发送消息"));
    const auto question = controller.pendingQuestions().front();
    editor->setPlainText(QStringLiteral("Keep the answer draft"));
    panel.openSession(second);
    QVERIFY(controller.agent().submit(MaiReplyQuestion{question.id, "A"}));
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    panel.openSession(first);
    QCOMPARE(send->toolTip(), QStringLiteral("发送消息"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep the answer draft"));
    send->click();
    controller.agent().waitIdle();
    QCOMPARE(editor->toPlainText(), QString());
}

void AgentPanelSessionTest::emptyCachedSessionCanLoadEarlierBackgroundHistory() {
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString first = controller.createSession(QDir::currentPath());
    const QString second = controller.createSession(QDir::currentPath());
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(first);
    panel.openSession(second);
    for (int index = 0; index < 45; ++index) {
        QVERIFY(controller.sendPrompt(first, QStringLiteral("Deferred fixture number %1").arg(index)));
        controller.agent().waitIdle();
    }
    const int total = static_cast<int>(controller.agent().listMessages(first.toStdString()).size());
    qInfo("empty_cached_fixture stored_messages=%d prompts=45", total);
    QVERIFY(total > 40);
    QSignalSpy pageReady(&panel, SIGNAL(historyPageReady(QString)));
    QVERIFY(pageReady.isValid());
    const auto currentPageReady = [&pageReady, &first] {
        for (const auto& emission : pageReady)
            if (!emission.isEmpty() && emission.front().toString() == first) return true;
        return false;
    };
    panel.openSession(first);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
    QTRY_VERIFY(currentPageReady());
    int remaining = qMax(0, total - 40);
    const int olderPages = (remaining + 39) / 40;
    qInfo("empty_cached_fixture older_pages=%d remaining_messages=%d", olderPages, remaining);
    // SilentModel can finish without storing an assistant row. Bound the
    // requests by authoritative Core rows rather than assuming two per prompt.
    for (int page = 0; page < olderPages; ++page) {
        pageReady.clear();
        requestEarlierCreatorHistory(*view);
        QTRY_VERIFY(currentPageReady());
        remaining -= qMin(40, remaining);
    }
    QCOMPARE(remaining, 0);
    if (total % 40 == 0) {
        pageReady.clear();
        requestEarlierCreatorHistory(*view);
        QTRY_VERIFY(currentPageReady());
    }
    QVERIFY(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")));
    QCOMPARE(controller.agent().listMessages(first.toStdString()).size(), static_cast<std::size_t>(total));
    QVERIFY(!controller.agent().isBusy(first.toStdString()));
    const QString text = selectedDocumentText(*view);
    for (int index = 0; index < 45; ++index) {
        const QRegularExpression exactMessage(QStringLiteral("\\bDeferred fixture number %1\\b").arg(index));
        QVERIFY2(exactMessage.match(text).hasMatch(), qPrintable(exactMessage.pattern()));
    }
}

void AgentPanelSessionTest::changedCompletedMessageRefreshesItsCachedPage() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("changed-message.db"));
    const std::string sessionId = "ses_changed_complete";
    MaiMessage message;
    message.id = "msg_changed_complete";
    message.role = MaiRole::Assistant;
    message.created = message.completed = 1;
    message.parts.push_back({"prt_changed_complete", MaiTextPart{"Original completed result"}, 1});
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = sessionId;
        session.directory = storage.path().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        store->putMessage(sessionId, message);
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    const QString second = controller.createSession(storage.path());
    AgentChatPanel panel(controller);
    panel.resize(850, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(QString::fromStdString(sessionId));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(selectedDocumentText(*view).contains(QStringLiteral("Original completed result")));
    panel.openSession(second);
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        std::get<MaiTextPart>(message.parts.front().body).text = "Updated completed result";
        store->putMessage(sessionId, message);
        QVERIFY(!store->lastWriteError().hasError());
    }
    panel.openSession(QString::fromStdString(sessionId));
    QTRY_VERIFY(selectedDocumentText(*view).contains(QStringLiteral("Updated completed result")));
    view->selectAll();
    const QString text = CreatorMessageRowTestHelpers::documentText(*view);
    QVERIFY(text.contains(QStringLiteral("Updated completed result")));
    QVERIFY(!text.contains(QStringLiteral("Original completed result")));
    view->clearSelection();
}

static QPushButton* ownedMemberDisclosure(RemoteIMToolCardWidget& card, const QString& part) {
    for (auto* widget : card.findChildren<QWidget*>())
        if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget);
            detail && detail->property("sourceToolPartId").toString() == part)
            return detail->findChild<QPushButton*>("remoteAgentToolDisclosure");
    return nullptr;
}

void AgentPanelSessionTest::collapsedToolDetailsAreFormattedOnlyOnDisclosure() {
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("large-tools.db"));
    const std::string sessionId = "ses_tool_detail_fixture";
    {
        auto opened = makeMaiSqliteStore(database.toUtf8().toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = sessionId;
        session.directory = storage.path().toUtf8().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        MaiMessage message;
        message.id = "msg_many_tools_fixture";
        message.role = MaiRole::Assistant;
        message.created = message.completed = 1;
        for (int i = 0; i < 55; ++i) {
            MaiToolPart tool;
            tool.tool = "read";
            tool.callId = "call_fixture_" + std::to_string(i);
            tool.input = "{\"path\":\"fixture.txt\"}";
            tool.output = "<fixture-literal>" + std::string(200000, 'x');
            tool.state = MaiToolState::Completed;
            message.parts.push_back({"prt_fixture_" + std::to_string(i), std::move(tool), i + 1});
        }
        store->putMessage(sessionId, message);
        QVERIFY(!store->lastWriteError().hasError());
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    panel.openSession(QString::fromStdString(sessionId));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const auto outputFields = [&] {
        QList<QLabel*> labels;
        for (auto* row : CreatorMessageRowTestHelpers::rows(*view))
            for (auto* field :
                 row->findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
                if (field->property("detailField") == QStringLiteral("output"))
                    labels.append(field);
        return labels;
    };
    QTRY_VERIFY(!CreatorMessageRowTestHelpers::rows(*view).isEmpty());
    QCOMPARE(outputFields().size(), 0); // Closed runs do not allocate field trees.
    auto* first =
        CreatorMessageRowTestHelpers::rows(*view).first()->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(first);
    first->disclosureButton()->click();
    QCOMPARE(first->detailCount(), 55);
    QCOMPARE(outputFields().size(), 0);
    // Listing the run does not fetch any member's fields. Open the real first
    // part before checking its bounded bytes and all untouched siblings.
    auto* member = ownedMemberDisclosure(*first, QStringLiteral("prt_fixture_0"));
    QVERIFY(member);
    member->click();
    QTRY_COMPARE(outputFields().size(), 1);
    const auto labels = outputFields();
    QCOMPARE(labels.first()->textFormat(), Qt::PlainText);
    QTRY_VERIFY(labels.first()->text().contains(QStringLiteral("<fixture-literal>")));
    QVERIFY(labels.first()->text().size() < 12500);
    QCOMPARE(outputFields().size(), 1); // Other members still have no field widgets.
}

void AgentPanelSessionTest::commandReceiptsShowReadableOutputWithoutChangingHistory_data() {
    QTest::addColumn<QString>("tool");
    QTest::addColumn<QString>("arguments");
    QTest::addColumn<QString>("receipt");
    QTest::addColumn<QString>("title");
    QTest::addColumn<QString>("output");
    QTest::addColumn<QStringList>("metadata");
    const QString command = QStringLiteral("Get-Content fixture.txt");
    const QString output = QStringLiteral("first line\nC:\\new\\test.txt\nlast line  \n");
    const QJsonObject completed{{QStringLiteral("chunk_id"), QStringLiteral("chunk_owned_complete")},
                                {QStringLiteral("exit_code"), 0},
                                {QStringLiteral("wall_time_seconds"), 0.125},
                                {QStringLiteral("output"), output}};
    const auto packed = [](const QJsonObject& object) {
        return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    };
    QTest::newRow("exec-completed") << QStringLiteral("exec_command") << packed({{QStringLiteral("cmd"), command}})
                                    << packed(completed) << command << output
                                    << QStringList{QStringLiteral("chunk_owned_complete"), QStringLiteral("0.125")};
    QTest::newRow("write-stdin-running") << QStringLiteral("write_stdin")
                                         << QStringLiteral("{\"session_id\":27,\"chars\":\"\"}")
                                         << packed({{QStringLiteral("chunk_id"), QStringLiteral("chunk_owned_poll")},
                                                    {QStringLiteral("session_id"), 27},
                                                    {QStringLiteral("output"), output}})
                                         << QStringLiteral("命令会话 27") << output
                                         << QStringList{QStringLiteral("chunk_owned_poll"), QStringLiteral("27")};
    QTest::newRow("legacy-shell") << QStringLiteral("shell") << packed({{QStringLiteral("command"), command}}) << output
                                  << command << output.trimmed() << QStringList{};
    QJsonObject longReceipt = completed;
    longReceipt[QStringLiteral("output")] = output + QString(20000, QLatin1Char('x'));
    longReceipt[QStringLiteral("output_id")] = QStringLiteral("out_owned_long");
    longReceipt[QStringLiteral("original_token_count")] = 6000;
    QTest::newRow("exec-long-json") << QStringLiteral("exec_command") << packed({{QStringLiteral("cmd"), command}})
                                    << packed(longReceipt) << command << output
                                    << QStringList{QStringLiteral("out_owned_long"), QStringLiteral("6000")};
    QTest::newRow("exec-plain-error") << QStringLiteral("exec_command") << packed({{QStringLiteral("cmd"), command}})
                                      << QStringLiteral("Command could not start.\nOwned failure detail.") << command
                                      << QStringLiteral("Command could not start.\nOwned failure detail.")
                                      << QStringList{};
}

// Replay only owned receipts through the real widgets. JSON decoding belongs
// to presentation; stored call arguments and model-visible results stay intact.
void AgentPanelSessionTest::commandReceiptsShowReadableOutputWithoutChangingHistory() {
    QFETCH(QString, tool);
    QFETCH(QString, arguments);
    QFETCH(QString, receipt);
    QFETCH(QString, title);
    QFETCH(QString, output);
    QFETCH(QStringList, metadata);
    QTemporaryDir storage;
    QVERIFY(storage.isValid());
    const QString database = storage.filePath(QStringLiteral("command-receipt.db"));
    const std::string sessionId = "ses_owned_command_receipt";
    {
        auto opened = makeMaiSqliteStore(database.toStdString());
        QVERIFY(opened);
        auto store = std::move(opened.value());
        MaiSession session;
        session.id = sessionId;
        session.directory = storage.path().toStdString();
        session.created = session.updated = 1;
        store->putSession(session);
        MaiMessage message;
        message.id = "msg_owned_command_receipt";
        message.role = MaiRole::Assistant;
        message.created = message.completed = 1;
        MaiToolPart part;
        part.tool = tool.toStdString();
        part.callId = "call_owned_command_receipt";
        part.input = arguments.toStdString();
        part.output = receipt.toStdString();
        part.state = MaiToolState::Completed;
        message.parts.push_back({"prt_owned_command_receipt", std::move(part), 1});
        store->putMessage(sessionId, message);
        QVERIFY(!store->lastWriteError());
    }
    AgentController controller(std::make_unique<SilentModel>(), database);
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    panel.openSession(QString::fromStdString(sessionId));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    ConversationMessageView* row = nullptr;
    QTRY_VERIFY((row = CreatorMessageRowTestHelpers::fragment(
                     *view, QStringLiteral("prt_owned_command_receipt"))));
    auto* card = row->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    const auto field = [row](const QString& name) -> QLabel* {
        for (auto* label : row->findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
            if (label->property("detailField") == name) return label;
        return nullptr;
    };
    QVERIFY(!field(QStringLiteral("output"))); // No field controls before disclosure.
    card->disclosureButton()->click();
    auto* member = ownedMemberDisclosure(*card, QStringLiteral("prt_owned_command_receipt"));
    QVERIFY(member);
    member->click();
    QTRY_VERIFY(field(QStringLiteral("output")));
    QTRY_VERIFY(field(QStringLiteral("output"))->text() != QStringLiteral("正在读取…") &&
                field(QStringLiteral("output"))->text() != QStringLiteral("尚未读取"));
    qInfo().noquote() << "owned_receipt_projection tool=" << tool
                      << "source_bytes=" << receipt.toUtf8().size()
                      << "display_chars=" << field(QStringLiteral("output"))->text().size()
                      << "more="
                      << card->presentation().fields.value(ConversationToolField::Output).canLoad
                      << "source_head=" << receipt.left(180)
                      << "display_head=" << field(QStringLiteral("output"))->text().left(180);
    QTRY_VERIFY(field(QStringLiteral("output"))->text().contains(output));
    QVERIFY(captureAgentFixture(
        panel,
        QStringLiteral("command-receipt-%1").arg(QString::fromLatin1(QTest::currentDataTag()))));
    const auto* detail = field(QStringLiteral("output"));
    QVERIFY(!detail->text().contains(QStringLiteral("\"output\":")));
    QVERIFY(!detail->text().contains(QStringLiteral("cmd:")));
    QVERIFY(!detail->text().contains(QStringLiteral("first line\\n")));
    QString shown;
    for (const auto& name :
         {QStringLiteral("input"), QStringLiteral("cwd"), QStringLiteral("output")}) {
        QVERIFY(field(name));
        shown += field(name)->text() + QLatin1Char('\n');
    }
    for (const auto& value : metadata) QVERIFY2(shown.contains(value), qPrintable(shown.left(500)));
    QCOMPARE(card->presentation().toolName, tool);
    QVERIFY(card->disclosureButton()->text().contains(QStringLiteral("Shell")));
    if (title != tool) QVERIFY(!card->disclosureButton()->text().contains(title));
    const bool command = tool == "exec_command" || tool == "shell";
    QCOMPARE(field("cwd")->isVisibleTo(row), !command);
    if (command) {
        auto* copy = row->findChild<QPushButton*>("hostShellCopy");
        QTRY_VERIFY(copy && copy->isEnabled());
        QVERIFY(member->text().contains(QStringLiteral("已运行 Get-Content")));
        for (const auto* label : row->findChildren<QLabel*>())
            if (label->text() == "参数" || label->text() == "工作目录" || label->text() == "输出")
                QVERIFY(!label->isVisibleTo(row));
    }
    const auto history = controller.agent().listMessages(sessionId);
    QCOMPARE(history.size(), std::size_t(1));
    const auto& stored = std::get<MaiToolPart>(history.front().parts.front().body);
    QCOMPARE(QString::fromStdString(stored.input), arguments);
    QCOMPARE(QString::fromStdString(stored.output), receipt);
    QVERIFY(detail->text().size() < 12500);
}

void AgentPanelSessionTest::busyComposerAcceptsOrderedSteeringWithoutStopping() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto state = std::make_shared<IntermediateProgressState>();
    AgentController controller(std::make_unique<IntermediateProgressModel>(),
                               directory.filePath(QStringLiteral("busy-input.sqlite")),
                               [state](MaiToolRegistry& tools) {
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                               });
    struct ReleaseOnExit {
        std::shared_ptr<IntermediateProgressState> state;
        ~ReleaseOnExit() {
            state->released = 2;
        }
    } releaseOnExit{state};
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    const QString session = controller.createSession(directory.path(), QStringLiteral("Busy input fixture"));
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("Initial fixture request."));
    QTest::keyClick(editor, Qt::Key_Return);
    QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 1, 5000);
    const std::string turn = controller.agent().activeTurnId(session.toStdString());
    QVERIFY(!turn.empty());
    QVERIFY(editor->isEnabled() && !editor->isReadOnly());
    for (const QString& text : {QStringLiteral("Supplement B."), QStringLiteral("Supplement C.")}) {
        editor->setPlainText(text);
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(editor->toPlainText(), QString());
    }
    QStringList users;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) users.append(QString::fromStdString(message.text()));
    QCOMPARE(users, (QStringList{QStringLiteral("Initial fixture request."), QStringLiteral("Supplement B."),
                                 QStringLiteral("Supplement C.")}));
    QCOMPARE(controller.agent().activeTurnId(session.toStdString()), turn);
    QVERIFY(controller.agent().isBusy(session.toStdString()));
    QCOMPARE(state->released.load(), 0);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("busy-ordered-input")));
    state->released = 2;
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
}

void AgentPanelSessionTest::stopKeepsUnacceptedDraftAndInputEditable() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto state = std::make_shared<StoppingComposerState>();
    AgentController controller(
        std::make_unique<StoppingComposerModel>(), directory.filePath(QStringLiteral("stopping-input.sqlite")),
        [state](MaiToolRegistry& tools) { tools.add(std::make_unique<StoppingComposerTool>(state)); });
    struct ReleaseOnExit {
        std::shared_ptr<StoppingComposerState> state;
        ~ReleaseOnExit() {
            state->release = true;
        }
    } releaseOnExit{state};
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    const QString session = controller.createSession(directory.path(), QStringLiteral("Stopping input fixture"));
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("Initial fixture request."));
    QTest::keyClick(editor, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(state->entered.load(), 5000);
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY2(stop, "Stop must be a separate action; submitting text must never interrupt the task.");
    editor->setPlainText(QStringLiteral("Keep this unsent draft."));
    stop->click();
    QTRY_VERIFY_WITH_TIMEOUT(state->canceled.load(), 2000);
    QVERIFY(controller.agent().isBusy(session.toStdString()));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep this unsent draft."));
    QVERIFY(editor->isEnabled() && !editor->isReadOnly());
    editor->moveCursor(QTextCursor::End);
    QTest::keyClicks(editor, " More input.");
    const QString preserved = editor->toPlainText();
    QVERIFY(preserved.endsWith(QStringLiteral(" More input.")));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("stop-preserved-draft")));
    state->release = true;
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QTest::qWait(100);
    QCOMPARE(editor->toPlainText(), preserved);
    int users = 0;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++users;
    QCOMPARE(users, 1);
}

void AgentPanelSessionTest::quoteActionFollowsStreamedOwnerAfterSessionRestore() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto state = std::make_shared<IntermediateProgressState>();
    AgentController controller(std::make_unique<IntermediateProgressModel>(),
                               directory.filePath(QStringLiteral("quote-order.sqlite")),
                               [state](MaiToolRegistry& tools) {
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 1));
                                   tools.add(std::make_unique<IntermediateProgressTool>(state, 2));
                               });
    struct ReleaseOnExit {
        std::shared_ptr<IntermediateProgressState> state;
        ~ReleaseOnExit() {
            state->released = 2;
        }
    } releaseOnExit{state};
    AgentChatPanel panel(controller);
    panel.resize(1000, 800);
    panel.show();
    const QString session = controller.createSession(directory.path(), QStringLiteral("Quote order fixture"));
    panel.openSession(session);
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Run local fixture checks.")));
    QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 1, 5000);
    QString assistantId;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::Assistant && !message.parts.empty())
            assistantId = QString::fromStdString(message.id);
    QVERIFY(!assistantId.isEmpty());
    const QString other = controller.createSession(directory.path(), QStringLiteral("Other fixture session"));
    panel.openSession(other);
    panel.openSession(session);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const auto tailItem = [&] {
        return CreatorMessageRowTestHelpers::tailItem(*view, assistantId);
    };
    QTRY_VERIFY(view->contains(tailItem()));
    QPointer<ConversationMessageView> footer;
    for (auto* button : CreatorMessageRowTestHelpers::ownerRows(panel))
        if (button->property("sourceMessageId").toString() == assistantId) footer = button;
    QVERIFY(footer);
    state->released = 1;
    QTRY_COMPARE_WITH_TIMEOUT(state->entered.load(), 2, 5000);
    QWidget* group = nullptr;
    QTRY_VERIFY((group = progressToolGroup(panel, QStringLiteral("progress_probe_y"))) != nullptr);
    const auto groupBottom = [&] {
        return group->mapTo(view->viewport(), QPoint()).y() + view->verticalScrollBar()->value() + group->height();
    };
    QTRY_VERIFY_WITH_TIMEOUT(view->itemRect(tailItem()).bottom() >= groupBottom(), 3000);
    QVERIFY(footer);
    state->released = 2;
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QString lastTextPart;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (QString::fromStdString(message.id) == assistantId)
            for (const MaiMessagePart& part : message.parts)
                if (std::holds_alternative<MaiTextPart>(part.body)) lastTextPart = QString::fromStdString(part.id);
    QVERIFY(!lastTextPart.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(
        view->itemRect(tailItem()).bottom() >= view->itemRect(lastTextPart).bottom(), 3000);
    QVERIFY(footer);
    QVERIFY(captureAgentFixture(panel, QStringLiteral("quote-after-owner")));
}

void AgentPanelSessionTest::contextPercentageUsesProviderUsageAndNotEstimator() {
    class QuietModel final : public MaiModelClient {
    public:
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
        MaiModelContextLimits contextLimits(const std::string&) const override { return {100000, 2048}; }
        std::string usageProviderForModel(const std::string&) const override { return "owned-display-provider"; }
        MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink,
                        const std::atomic<bool>&) override {
            if (sink.onText) sink.onText("Owned display fixture answer.");
            return {};
        }
    };
    QTemporaryDir directory;
    AgentController controller(std::make_unique<QuietModel>(), directory.filePath(QStringLiteral("context.db")));
    const auto session = controller.createSession(directory.path());
    AgentChatPanel panel(controller);
    panel.resize(1100, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel, 2000));
    QVERIFY(controller.setModel(session, QStringLiteral("gpt-6.1-sol")));
    panel.openSession(session);
    panel.refreshModelConfiguration();
    QVERIFY(controller.agent().submit(MaiSendPrompt{session.toStdString(), "Owned provider usage fixture"}));
    controller.agent().waitIdle();
    QCoreApplication::processEvents();
    const auto outcome = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(outcome);
    MaiContextStatus status;
    status.phase = MaiContextPhase::Ready;
    status.after = {1000, false};
    status.windowTokens = 100000;
    status.usage.samplingValid = true;
    status.usage.windowTokens = 100000;
    status.usage.windowSource = MaiContextWindowSource::Configuration;
    status.usage.latestSampling.total = {40000, MaiUsageValueSource::Provider};
    status.usage.latestSampling.input = {39000, MaiUsageValueSource::Provider};
    status.usage.latestSampling.cachedInput = {35000, MaiUsageValueSource::Provider};
    status.usage.latestSampling.output = {1000, MaiUsageValueSource::Provider};
    status.usage.thread.total = {3000000, MaiUsageValueSource::Derived};
    const auto deliver = [&] {
        MaiEvent event;
        event.type = MaiEventType::ContextStatusUpdated;
        event.sessionId = session.toStdString();
        event.turnId = outcome.value().turnId;
        event.contextStatus = status;
        return QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection, Q_ARG(MaiEvent, event));
    };
    QVERIFY(deliver());
    auto* label = panel.findChild<QLabel*>(QStringLiteral("agentContextStatus"));
    QVERIFY(label);
    QTRY_VERIFY(label->text().contains(QStringLiteral("68% left")));
    QVERIFY(label->text().contains(QStringLiteral("40K used / 100K")));
    QVERIFY(label->toolTip().contains(QStringLiteral("3,000,000")));
    QVERIFY(label->toolTip().contains(QStringLiteral("思考：未提供")));
    QVERIFY(captureAgentFixture(panel, QStringLiteral("actual-context-usage-owned")));
    // 顶部去掉固定标题后，整组上下文相对页面居中，按钮仍在右侧且不重叠。
    auto* header = panel.findChild<QWidget*>(QStringLiteral("agentHeader"));
    auto* provider = panel.findChild<QLabel*>(QStringLiteral("agentModelProvider"));
    QVERIFY(provider && provider->isVisibleTo(&panel));
    QCOMPARE(provider->parentWidget(), label->parentWidget());
    QVERIFY(qAbs(provider->geometry().center().y() - label->geometry().center().y()) <= 1);
    QVERIFY(provider->geometry().right() < label->geometry().left());
    auto* summary = panel.findChild<QWidget*>(QStringLiteral("agentContextSummary"));
    auto* more = panel.findChild<QPushButton*>(QStringLiteral("agentMoreActions"));
    QVERIFY(header && summary && more);
    QVERIFY(!panel.findChild<QLabel*>(QStringLiteral("agentHeaderTitle")));
    const auto originalStatus = status;
    status.windowTokens = status.usage.windowTokens = 1050000;
    status.usage.latestSampling.total = {340770, MaiUsageValueSource::Provider};
    status.usage.latestSampling.input = {340337, MaiUsageValueSource::Provider};
    status.usage.latestSampling.output = {433, MaiUsageValueSource::Provider};
    QVERIFY(deliver());
    for (int width : {1100, 780}) {
        panel.resize(width, 600);
        for (bool videoCircle : {false, true}) {
            panel.setVideoCircleAvailable(videoCircle);
            QTRY_VERIFY(std::abs(summary->mapTo(header, summary->rect().center()).x() -
                                 header->rect().center().x()) <= 1);
            QVERIFY(summary->mapTo(header, summary->rect().topRight()).x() <
                    more->mapTo(header, QPoint()).x());
            const QString evidence = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
            if (!evidence.isEmpty()) {
                QTest::qWait(60);
                QVERIFY(header->grab().save(
                    QDir(evidence).filePath(QStringLiteral("header-centered-%1-circle-%2.png")
                                                .arg(width)
                                                .arg(videoCircle))));
            }
        }
    }
    status = originalStatus;
    QVERIFY(deliver());
    status.usage.samplingValid = false;
    QVERIFY(deliver());
    QTRY_VERIFY(label->text().contains(QStringLiteral("等待")));
    QVERIFY(!label->text().contains(QLatin1Char('%')));
    status.usage.samplingValid = true;
    QVERIFY(deliver());
    QVERIFY(controller.contextStatus(session)->usage.samplingValid);
    // 只破坏本用例拥有的提交日志，验证缓存不能遮住权威来源读取失败。
    const auto selectedIndex = maiCurrentSessionDatabasePath(
        directory.filePath(QStringLiteral("context.db")).toUtf8().toStdString());
    QVERIFY(selectedIndex);
    const QString journalName =
        QFileInfo(QString::fromStdString(selectedIndex.value())).fileName() +
        QStringLiteral(".jsonl");
    const auto metadata =
        MaiFilePath::fromUtf8(directory.filePath(QStringLiteral("sessions/.journal/") + journalName)
                                  .toUtf8()
                                  .toStdString());
    QVERIFY(MaiFileSystem::exists(metadata));
    {
        auto corrupt = MaiAppendFile::open(metadata);
        QVERIFY(corrupt);
        QVERIFY(!corrupt.value()->lockWriter());
        QVERIFY(corrupt.value()->append("owned-invalid-tail\n"));
        QVERIFY(!corrupt.value()->flush());
    }
    const auto unavailable = controller.contextStatus(session);
    QVERIFY(unavailable);
    QVERIFY(!unavailable->usage.samplingValid);
}

void AgentPanelSessionTest::injectedContextStatusLifecycleIsVisibleAndIsolated_data() {
    QTest::addColumn<bool>("statusFails");
    QTest::addColumn<bool>("sessionError");
    QTest::addColumn<bool>("sourceIndex");
    QTest::addColumn<bool>("missingTerminalUpdate");
    QTest::newRow("injected-ready") << false << false << false << false;
    QTest::newRow("injected-failed") << true << false << false << false;
    QTest::newRow("injected-session-error") << false << true << false << false;
    QTest::newRow("injected-source-index") << false << false << true << false;
    QTest::newRow("injected-terminal-update-unavailable") << true << false << false << true;
}

void AgentPanelSessionTest::injectedContextStatusLifecycleIsVisibleAndIsolated() {
    QFETCH(bool, statusFails);
    QFETCH(bool, sessionError);
    QFETCH(bool, sourceIndex);
    QFETCH(bool, missingTerminalUpdate);
    // Exercise presentation and turn/session filtering with explicit statuses.
    // The product preserves dialogue and does not invoke a semantic summarizer;
    // the separate overflow fixture below verifies that real Core contract.
    struct State { std::atomic<bool> entered{false}, release{false}; std::atomic<int> calls{0}; };
    class StatusModel final : public MaiModelClient {
    public:
        std::shared_ptr<State> state;
        explicit StatusModel(std::shared_ptr<State> value) : state(std::move(value)) {}
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
        MaiModelContextLimits contextLimits(const std::string&) const override { return {8192, 2048}; }
        MaiModelTokenEstimate estimateInputTokens(const MaiModelRequest&) const override {
            return {512, true};
        }
        MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink,
                        const std::atomic<bool>& cancel) override {
            if (state->calls++ == 1) {
                state->entered = true;
                while (!state->release && !cancel) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (cancel) return {MaiErrorCode::Canceled, "Owned context fixture canceled."};
            }
            if (sink.onText) sink.onText("Owned status-rendering answer.");
            return {};
        }
    };
    auto state = std::make_shared<State>();
    QTemporaryDir directory;
    AgentController controller(std::make_unique<StatusModel>(state), QString());
    struct ReleaseOnExit {
        std::shared_ptr<State> state;
        ~ReleaseOnExit() { state->release = true; }
    } releaseOnExit{state};
    AgentChatPanel panel(controller);
    panel.resize(760, 540);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel, 2000));
    const auto session = controller.createSession(directory.path(), QStringLiteral("Owned injected context status"));
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("agentContextStatus"));
    auto* notice = panel.findChild<QLabel*>(QStringLiteral("agentCompactionNotice"));
    QVERIFY(editor && send && status && notice);
    QVERIFY(!notice->isVisible());
    editor->setPlainText(QStringLiteral("OWNED: keep the draft private and preserve label cobalt."));
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(state->calls.load() == 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled(), 5000);
    const auto firstTurn = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(firstTurn);
    QVERIFY(!notice->isVisible()); // 普通准备不冒充一次压缩。
    editor->setPlainText(QStringLiteral("Continue the owned task."));
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(state->entered.load(), 5000);
    const auto turnId = controller.agent().activeTurnId(session.toStdString());
    QVERIFY(!turnId.empty() && turnId != firstTurn.value().turnId);
    // The gated stream has already queued its real preparation updates. Drain
    // them before direct injection so an older Ready cannot replace this phase.
    QCoreApplication::processEvents();
    MaiContextStatus injected;
    injected.phase = MaiContextPhase::Summarizing;
    injected.before = {7000, true};
    injected.after = {3000, true};
    injected.windowTokens = 8192;
    injected.inputBudgetTokens = 6144;
    injected.originalUserMessages = 1;
    injected.retainedUserMessages = 1;
    const auto deliver = [&](const MaiContextStatus& value) {
        MaiEvent event;
        event.type = MaiEventType::ContextStatusUpdated;
        event.sessionId = session.toStdString();
        event.turnId = turnId;
        event.contextStatus = value;
        return QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection,
                                         Q_ARG(MaiEvent, event));
    };
    QVERIFY(deliver(injected));
    QTRY_VERIFY(status->isVisible() && status->text().contains(QStringLiteral("正在整理")));
    QTRY_VERIFY(notice->isVisible() && notice->text().contains(QStringLiteral("正在压缩上下文")));
    QVERIFY(captureAgentFixture(panel, statusFails ? QStringLiteral("context-failure-start") : QStringLiteral("context-start")));
    const auto other = controller.createSession(directory.path());
    panel.openSession(other);
    QTRY_VERIFY(!status->isVisible());
    QTRY_VERIFY(!notice->isVisible());
    panel.openSession(session);
    QTRY_VERIFY(status->isVisible() && status->text().contains(QStringLiteral("正在整理")));
    QTRY_VERIFY(notice->isVisible() && notice->text().contains(QStringLiteral("正在压缩上下文")));
    if (missingTerminalUpdate) {
        // 模拟已观察到轮次错误、但最终上下文状态没有成功交付。不能一直显示整理中。
        MaiEvent terminalError;
        terminalError.type = MaiEventType::SessionError;
        terminalError.sessionId = session.toStdString();
        terminalError.turnId = turnId;
        terminalError.detail = "Owned terminal context state unavailable.";
        QObject::disconnect(&controller, nullptr, &controller, nullptr);
        state->release = true;
        QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
        auto staleError = terminalError;
        staleError.turnId = firstTurn.value().turnId;
        QVERIFY(QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection,
                                          Q_ARG(MaiEvent, staleError)));
        QVERIFY(status->text().contains(QStringLiteral("正在整理")));
        QVERIFY(QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection,
                                          Q_ARG(MaiEvent, terminalError)));
        QTRY_VERIFY(status->text().contains(QStringLiteral("未完成")));
        QTRY_VERIFY(notice->text().contains(QStringLiteral("压缩未完成")));
        QVERIFY(captureAgentFixture(panel, QStringLiteral("context-terminal-unavailable")));
        return; // 只处理注入的丢失/迟到通知，不把 UI 状态当作核心持久失败。
    }
    injected.phase = statusFails ? MaiContextPhase::Failed : MaiContextPhase::Ready;
    injected.checkpointRevision = statusFails || sessionError ? 0 : 1;
    injected.advancedCheckpoint = !statusFails && !sessionError;
    injected.historyIndexRecovery = sourceIndex;
    if (statusFails) injected.error = {MaiErrorCode::Network, "Owned injected context failure."};
    if (sessionError) {
        MaiEvent error;
        error.type = MaiEventType::SessionError;
        error.sessionId = session.toStdString();
        error.turnId = turnId;
        error.detail = "Owned injected exception without a final context status.";
        QVERIFY(QMetaObject::invokeMethod(&controller, "onEventQueued", Qt::DirectConnection,
                                          Q_ARG(MaiEvent, error)));
    } else {
        QVERIFY(deliver(injected));
    }
    const auto presented = controller.contextStatus(session);
    QVERIFY(presented);
    QCOMPARE(presented->historyIndexRecovery, sourceIndex);
    QCOMPARE(presented->phase, statusFails || sessionError ? MaiContextPhase::Failed : MaiContextPhase::Ready);
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains(statusFails || sessionError ? QStringLiteral("未完成")
        : sourceIndex ? QStringLiteral("摘要不完整") : QStringLiteral("上下文")), 5000);
    if (!statusFails && !sessionError) QVERIFY(status->toolTip().contains(QStringLiteral("用户消息原文")));
    if (sourceIndex) QVERIFY(status->toolTip().contains(QStringLiteral("来源索引")));
    QTRY_VERIFY(notice->isVisible());
    QVERIFY(notice->text().contains(statusFails || sessionError ? QStringLiteral("压缩未完成")
        : sourceIndex ? QStringLiteral("摘要不完整") : QStringLiteral("已压缩")));
    QVERIFY(captureAgentFixture(panel, sourceIndex ? QStringLiteral("context-source-index") : sessionError ? QStringLiteral("context-exception")
        : statusFails ? QStringLiteral("context-failed") : QStringLiteral("context-ready")));
    if (!statusFails && !sessionError && !sourceIndex) {
        QTRY_VERIFY_WITH_TIMEOUT(!notice->isVisible(), 6000);
        injected.reusedCheckpoint = true;
        injected.advancedCheckpoint = false;
        QVERIFY(deliver(injected));
        const auto reused = controller.contextStatus(session);
        QVERIFY(reused && reused->reusedCheckpoint && !reused->advancedCheckpoint);
        QVERIFY(!notice->isVisible());
    }
    state->release = true;
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    if (!statusFails && !sessionError && !sourceIndex) {
        editor->setPlainText(QStringLiteral("One more owned request without a new compaction."));
        QTest::mouseClick(send, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(state->calls.load() == 3, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
        QCoreApplication::processEvents();
        QVERIFY(!notice->isVisible());
    }
}

void AgentPanelSessionTest::preservedDialogueOverflowFailsWithoutSummarizingOrReplacingHistory() {
    // An oversized original answer must fail visibly at the next preparation;
    // the GUI fixture above must never reactivate body summarization to run.
    class OverflowModel final : public MaiModelClient {
    public:
        std::atomic<int> dialogueCalls{0};
        std::atomic<int> summaryCalls{0};
        MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
        MaiModelContextLimits contextLimits(const std::string&) const override { return {8192, 2048}; }
        MaiModelTokenEstimate estimateInputTokens(const MaiModelRequest& request) const override {
            std::size_t count = (request.baseInstructions.empty() ? 16 : 512) + request.tools.size();
            for (const auto& message : request.messages) count += message.content.size() / 4 + 16;
            return {count, false};
        }
        MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                        const std::atomic<bool>&) override {
            if (request.baseInstructions.find("Summarize earlier conversation") == 0) {
                ++summaryCalls;
                return {MaiErrorCode::Internal, "Semantic summarization must not replace dialogue."};
            }
            ++dialogueCalls;
            if (sink.onText) sink.onText(std::string(32000, 'x'));
            return {};
        }
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto model = std::make_unique<OverflowModel>();
    auto* observed = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(760, 540);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel, 2000));
    const auto session = controller.createSession(directory.path(), QStringLiteral("Owned dialogue capacity"));
    panel.openSession(session);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("agentContextStatus"));
    auto* notice = panel.findChild<QLabel*>(QStringLiteral("agentCompactionNotice"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && send && status && notice && view);
    const QString first = QStringLiteral("OWNED: keep the draft private and preserve label cobalt.");
    const QString second = QStringLiteral("Continue the owned task without replacing original dialogue.");
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    QSignalSpy failed(&controller, &AgentController::turnFailed);
    editor->setPlainText(first);
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QCOMPARE(observed->dialogueCalls.load(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled(), 5000);
    editor->setPlainText(second);
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QCOMPARE(observed->dialogueCalls.load(), 1);
    QCOMPARE(observed->summaryCalls.load(), 0);
    const auto outcome = controller.agent().getTurnOutcome(session.toStdString());
    QVERIFY(outcome && outcome.value().context);
    QCOMPARE(outcome.value().status, MaiTurnStatus::Failed);
    QCOMPARE(outcome.value().error.code(), MaiErrorCode::InvalidInput);
    QCOMPARE(outcome.value().context->phase, MaiContextPhase::Failed);
    QVERIFY(!outcome.value().context->advancedCheckpoint);
    QVERIFY(!outcome.value().context->historyIndexRecovery);
    QTRY_VERIFY(status->isVisible() && status->text().contains(QStringLiteral("未完成")));
    QVERIFY(!notice->isVisible());
    view->selectAll();
    QVERIFY(CreatorMessageRowTestHelpers::documentText(*view).contains(
        QString::fromStdString(outcome.value().error.message())));
    view->clearSelection();
    QStringList users;
    int originalAnswers = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString())) {
        if (message.role == MaiRole::User) users.append(QString::fromStdString(message.text()));
        if (message.role == MaiRole::Assistant && message.text() == std::string(32000, 'x')) ++originalAnswers;
    }
    QCOMPARE(users, (QStringList{first, second}));
    QCOMPARE(originalAnswers, 1);
    auto checkpoint = QtConcurrent::run([&controller, session] {
        return controller.agent().readContextCheckpoint(session.toStdString(), MaiContextCheckpointReadQuery{});
    });
    QTRY_VERIFY_WITH_TIMEOUT(checkpoint.isFinished(), 5000);
    const auto saved = checkpoint.result();
    QVERIFY(saved && !saved.value().available);
}

void AgentPanelSessionTest::qrCodeToolProducesOneImageLiveAndAfterReplay_data() {
    QTest::addColumn<bool>("deliver");
    QTest::addColumn<bool>("copyImage");
    QTest::newRow("generation-only") << false << false;
    QTest::newRow("generation-then-explicit-delivery") << true << false;
    QTest::newRow("different-files-with-identical-bytes-stay-separate") << true << true;
}

void AgentPanelSessionTest::qrCodeToolProducesOneImageLiveAndAfterReplay() {
    QFETCH(bool, deliver);
    QFETCH(bool, copyImage);
    // 只用自有内容走正式二维码工具；不连接截图中的服务器或读取二维码里的凭据。
    class OwnedQrModel final : public MaiModelClient {
    public:
        OwnedQrModel(QString directory, bool deliver, bool copyImage)
            : directory_(std::move(directory)), deliver_(deliver), copyImage_(copyImage) {}
        MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink, const std::atomic<bool>&) override {
            const int step = calls.fetch_add(1);
            if (step == 0) {
                sink.onToolCall(
                    {"owned-qr-call", "maichat_generate_qr_code", R"({"text":"https://example.invalid/owned-qr"})"});
            } else if (step == 1) {
                for (const auto& message : request.messages) {
                    if (message.role != MaiModelRole::ToolResult || message.toolCallId != "owned-qr-call") continue;
                    const auto receipt = QJsonDocument::fromJson(QByteArray::fromStdString(message.content)).object();
                    const QString path = receipt.value(QStringLiteral("file_path")).toString();
                    if (path.isEmpty()) return {MaiErrorCode::Internal, "owned QR receipt has no path"};
                    relative_ = QDir(directory_).relativeFilePath(path);
                    if (deliver_) {
                        send(sink, "owned-delivery", QStringLiteral("./") + relative_);
                        if (copyImage_) {
                            const QString copy = QDir(directory_).filePath(QStringLiteral("owned-qr-copy.png"));
                            if (!QFile::copy(path, copy)) return {MaiErrorCode::Internal, "owned QR copy failed"};
                            send(sink, "owned-copy-delivery", QStringLiteral("owned-qr-copy.png"));
                        }
                        return {};
                    }
                    if (sink.onText) sink.onText("![Owned QR](" + path.toStdString() + ")\n\nOwned QR is ready.");
                    return {};
                }
                return {MaiErrorCode::Internal, "owned QR tool result is missing"};
            } else if (step == 3)
                send(sink, "owned-later-delivery", relative_);
            else if (sink.onText)
                sink.onText("Owned QR is ready.");
            return {};
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }
        std::atomic<int> calls{0};

    private:
        static void send(const MaiStreamSink& sink, const char* id, const QString& relative) {
            const QJsonObject arguments{{QStringLiteral("file_path"), relative},
                                        {QStringLiteral("type"), QStringLiteral("image")},
                                        {QStringLiteral("caption"), QStringLiteral("Owned QR delivery caption")}};
            sink.onToolCall(
                {id, "agent_send_media", QJsonDocument(arguments).toJson(QJsonDocument::Compact).toStdString()});
        }
        QString directory_;
        QString relative_;
        bool deliver_;
        bool copyImage_;
    };
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    // macOS temporary directories may map /var to /private/var; match the canonical tool output.
    const QString workspacePath = QFileInfo(workspace.path()).canonicalFilePath();
    QVERIFY(!workspacePath.isEmpty());
    auto model = std::make_unique<OwnedQrModel>(workspacePath, deliver, copyImage);
    auto* observed = model.get();
    AgentController controller(std::move(model), QString());
    const QString session = controller.createSession(workspacePath);
    QVERIFY(!session.isEmpty());
    auto panel = std::make_unique<AgentChatPanel>(controller);
    bindOwnedImagePreviewHost(*panel);
    panel->resize(1000, 850);
    panel->openSession(session);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel.get()));
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Create the owned QR code once.")));
    // A private QR artifact should complete without a manual approval round trip.
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    controller.agent().waitIdle();
    QVERIFY(controller.agent().listPendingPermissions().empty());
    QCOMPARE(observed->calls.load(), deliver ? 3 : 2);
    int generations = 0;
    int images = 0;
    MaiMessage owner;
    std::string imagePart;
    for (const auto& message : controller.agent().listMessages(session.toStdString())) {
        for (const auto& part : message.parts) {
            if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                if (tool->tool == "maichat_generate_qr_code" && tool->state == MaiToolState::Completed) ++generations;
            } else if (std::holds_alternative<MaiImagePart>(part.body)) {
                ++images;
                owner = message;
                imagePart = part.id;
            }
        }
    }
    QCOMPARE(generations, 1);
    QCOMPARE(images, 1);
    DesktopSessionSyncHost sync(controller);
    const auto synchronized = sync.historyMessage(session, QString::fromStdString(owner.id));
    int publishedImages = 0;
    for (const auto& part : synchronized.value(QStringLiteral("parts")).toArray())
        if (part.toObject().value(QStringLiteral("kind")) == QStringLiteral("image")) ++publishedImages;
    QCOMPARE(publishedImages, 1);
    const int expectedImages = copyImage ? 2 : 1;
    const auto imageCount = [&] {
        return actualMediaRows(*panel, QStringLiteral("messageImageLabel")).size();
    };
    const QString evidenceTag = QString::fromLatin1(QTest::currentDataTag());
    if (deliver) {
        // Wait for the actual delivery caption: worker completion alone does not
        // mean Qt has processed the event that could create a duplicate card.
        const auto captionVisible = [&] {
            for (const auto* label : panel->findChildren<MarkdownLabel*>())
                if (label->isVisible() &&
                    label->markdown() == QStringLiteral("Owned QR delivery caption"))
                    return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(captionVisible(), 5000);
    }
    QTRY_COMPARE(imageCount(), expectedImages);
    QVERIFY(captureAgentFixture(*panel, QStringLiteral("owned-qr-live-") + evidenceTag));
    QTRY_COMPARE(imageCount(), expectedImages);
    for (int index = 0; index < 3; ++index) {
        MaiEvent updated;
        updated.id = "evt_owned_qr_replay_" + std::to_string(index);
        updated.type = MaiEventType::MessagePartUpdated;
        updated.sessionId = session.toStdString();
        updated.messageId = owner.id;
        updated.partId = imagePart;
        controller.agent().eventBus().publish(updated);
        QCoreApplication::processEvents();
    }
    QTRY_COMPARE(imageCount(), expectedImages);
    panel->openSession(controller.createSession(workspacePath));
    panel->openSession(session);
    QTRY_COMPARE(imageCount(), expectedImages);
    panel.reset();
    panel = std::make_unique<AgentChatPanel>(controller);
    bindOwnedImagePreviewHost(*panel);
    panel->resize(1000, 850);
    panel->openSession(session);
    panel->show();
    QTRY_COMPARE(imageCount(), expectedImages);
    QVERIFY(captureAgentFixture(*panel, QStringLiteral("owned-qr-restored-") + evidenceTag));
    if (deliver) {
        int captions = 0;
        for (const auto* label : panel->findChildren<MarkdownLabel*>())
            if (label->markdown() == QStringLiteral("Owned QR delivery caption")) ++captions;
        QCOMPARE(captions, expectedImages);
    }
    // 展示合并不得修改真实的 image part、工具输入输出或 part 身份。
    MaiMessage unchanged;
    QVERIFY(controller.agent().getMessage(session.toStdString(), owner.id, unchanged));
    QCOMPARE(unchanged.parts.size(), owner.parts.size());
    for (std::size_t index = 0; index < owner.parts.size(); ++index) {
        QCOMPARE(unchanged.parts[index].id, owner.parts[index].id);
        QCOMPARE(unchanged.parts[index].body.index(), owner.parts[index].body.index());
        if (const auto* tool = std::get_if<MaiToolPart>(&owner.parts[index].body)) {
            const auto& after = std::get<MaiToolPart>(unchanged.parts[index].body);
            QCOMPARE(after.input, tool->input);
            QCOMPARE(after.output, tool->output);
            QCOMPARE(after.state, tool->state);
        } else if (const auto* image = std::get_if<MaiImagePart>(&owner.parts[index].body)) {
            const auto& after = std::get<MaiImagePart>(unchanged.parts[index].body);
            QCOMPARE(after.path, image->path);
            QCOMPARE(after.mimeType, image->mimeType);
        }
    }
    if (deliver && !copyImage) {
        bool previewOpened = false;
        QTimer closeOwnedPreview;
        connect(&closeOwnedPreview, &QTimer::timeout, panel.get(), [&] {
            if (auto* dialog = panel->findChild<ImagePreviewDialog*>()) {
                previewOpened = !dialog->sourceImage().isNull();
                dialog->close();
            }
        });
        closeOwnedPreview.start(25);
        auto* image = actualMediaRows(*panel, QStringLiteral("messageImageLabel"))
                          .first()
                          ->findChild<QLabel*>(QStringLiteral("messageImageLabel"));
        QVERIFY(image);
        QTest::mouseClick(image, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(previewOpened, 5000);
        closeOwnedPreview.stop();
    }
    if (deliver) {
        QVERIFY(controller.sendPrompt(session, QStringLiteral("Show that same owned file again in a new reply.")));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
        controller.agent().waitIdle();
        QCOMPARE(observed->calls.load(), 5);
        QTRY_COMPARE(imageCount(), expectedImages + 1);
    }
    qInfo("owned-qr generation=1 stored_images=1 synchronized_images=1 visible_replayed=%d", expectedImages);
}

namespace {
int runOwnedExecSessionChild() {
    // Selected before QApplication construction: this is an owned console
    // child in the temporary session workdir, never another GUI or account.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(Q_OS_WIN)
    const auto pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const auto pid = static_cast<unsigned long>(::getpid());
#endif
    std::printf("native-pid=%lu\nnative-ready\n", pid);
    char line[256];
    while (std::fgets(line, sizeof(line), stdin)) {
        if (std::strncmp(line, "write-marker", 12) == 0) {
            QFile marker(QStringLiteral("stdin-write-marker"));
            if (!marker.open(QIODevice::WriteOnly) || marker.write("written") != 7) return 15;
        }
        std::printf("native-input:%s", line);
    }
    return 0;
}
}  // namespace

void AgentPanelSessionTest::localDirectoryDropKeepsDraftAndSendsReferences_data() {
    QTest::addColumn<bool>("editorFrame");
    QTest::addColumn<bool>("copyAllowed");
    QTest::newRow("viewport-copy") << false << true;
    QTest::newRow("frame-copy") << true << true;
    QTest::newRow("viewport-move-only") << false << false;
    QTest::newRow("frame-move-only") << true << false;
}

void AgentPanelSessionTest::localDirectoryDropKeepsDraftAndSendsReferences() {
    QFETCH(bool, editorFrame);
    QFETCH(bool, copyAllowed);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral(".codex/skills/apollo-wpk-flow"));
    QVERIFY(QDir().mkpath(path));
    const QString skillFile = QDir(path).filePath(QStringLiteral("SKILL.md"));
    const QByteArray contents(
        "---\nname: apollo-wpk-flow\ndescription: Owned test\n---\n"
        "OWNED BODY MUST NOT BE INLINED\n");
    {
        QFile file(skillFile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), contents.size());
    }
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    QVERIFY(editor);
    const QString draft = QStringLiteral("Please inspect this folder.");
    editor->setPlainText(draft);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path), QUrl::fromLocalFile(path)});
    QWidget* target = editorFrame ? editor : editor->viewport();
    const QPoint point(target->width() / 2, target->height() / 2);
    const Qt::DropActions actions =
        copyAllowed ? (Qt::CopyAction | Qt::MoveAction) : Qt::MoveAction;
#ifdef Q_OS_MACOS
    const auto modifiers = Qt::ControlModifier;
#else
    const auto modifiers = Qt::ShiftModifier;
#endif
    QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(enter.proposedAction(), Qt::MoveAction);
    QApplication::sendEvent(target, &enter);
    QCOMPARE(enter.isAccepted(), copyAllowed);
    if (copyAllowed) QCOMPARE(enter.dropAction(), Qt::CopyAction);
    QDragMoveEvent move(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &move);
    QCOMPARE(move.isAccepted(), copyAllowed);
    if (copyAllowed) QCOMPARE(move.dropAction(), Qt::CopyAction);
    QDropEvent drop(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &drop);
    QCOMPARE(drop.isAccepted(), copyAllowed);
    if (copyAllowed) QCOMPARE(drop.dropAction(), Qt::CopyAction);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(),
                 copyAllowed ? 1 : 0);
    QString plain = editor->toPlainText();
    plain.remove(QChar(0xFFFC));
    QCOMPARE(plain, draft);
    QVERIFY(captured->request().messages.empty());
    QVERIFY(controller.agent().listMessages(session.toStdString()).empty());
    if (copyAllowed) {
        bool folderSubtitle = false;
        const auto cards = panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard"));
        auto* icon = cards.front()->findChild<QLabel*>(QStringLiteral("agentDirectoryDraftIcon"));
        QVERIFY(icon);
        QVERIFY(!icon->pixmap().isNull());
        for (auto* label : cards.front()->findChildren<QLabel*>()) {
            QCOMPARE(label->textFormat(), Qt::PlainText);
            if (label->text() == QStringLiteral("文件夹")) folderSubtitle = true;
        }
        QVERIFY(folderSubtitle);
        QSignalSpy finished(&controller, &AgentController::turnFinished);
        panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"))->click();
        QVERIFY(finished.wait(15000));
        const auto request = captured->request();
        QVERIFY(!request.messages.empty());
        const QString sent = QString::fromStdString(request.messages.back().content);
        QVERIFY(sent.startsWith(draft));
        QVERIFY(!sent.contains(QStringLiteral("OWNED BODY MUST NOT BE INLINED")));
        const int begin = sent.indexOf(QLatin1Char('['));
        QVERIFY(begin >= 0);
        const auto references = QJsonDocument::fromJson(sent.mid(begin).toUtf8());
        QVERIFY(references.isArray());
        QCOMPARE(references.array(), QJsonArray::fromStringList({path}));
        QVERIFY(editor->toPlainText().isEmpty());
    }
    QVERIFY(QFileInfo(path).isDir());
    QFile source(skillFile);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), contents);
}

void AgentPanelSessionTest::directoryReferenceMissingBeforeSendKeepsDraft() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("folder reference"));
    const QString moved = directory.filePath(QStringLiteral("moved reference"));
    QVERIFY(QDir().mkpath(path));
    const QString sourceFile = QDir(path).filePath(QStringLiteral("owned.txt"));
    {
        QFile file(sourceFile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("KEEP SOURCE"), qint64(11));
    }
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor && send);
    const QString draft = QStringLiteral("Keep this draft on failure.");
    editor->setPlainText(draft);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOwnedComposerMime(*editor, mime);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    const QString attachedDraft = editor->toPlainText();
    QVERIFY(QDir().rename(path, moved));
    send->click();
    QVERIFY(captured->request().messages.empty());
    QVERIFY(controller.agent().listMessages(session.toStdString()).empty());
    QCOMPARE(editor->toPlainText(), attachedDraft);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    QVERIFY(QDir().rename(moved, path));
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    send->click();
    QVERIFY(finished.wait(15000));
    QVERIFY(!captured->request().messages.empty());
    QVERIFY(editor->toPlainText().isEmpty());
    QFile source(sourceFile);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), QByteArray("KEEP SOURCE"));
}

void AgentPanelSessionTest::dollarPathsRemainLiteralReferences_data() {
    QTest::addColumn<bool>("directoryReference");
    QTest::newRow("ordinary-file") << false;
    QTest::newRow("directory") << true;
}

void AgentPanelSessionTest::dollarPathsRemainLiteralReferences() {
    QFETCH(bool, directoryReference);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(directoryReference ? QStringLiteral("$builtin-files")
                                                               : QStringLiteral("$builtin-files.txt"));
    if (directoryReference) {
        QVERIFY(QDir().mkpath(path));
    } else {
        QFile source(path);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write("OWNED BODY"), qint64(10));
    }
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    panel.openSession(session);
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("agentSendButton"));
    QVERIFY(editor && send);
    editor->setPlainText(QStringLiteral("Inspect this reference."));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOwnedComposerMime(*editor, mime);
    QTRY_COMPARE(panel.findChildren<QWidget*>(QStringLiteral("agentFileDraftCard")).size(), 1);
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    send->click();
    QVERIFY(finished.wait(15000));
    const auto request = captured->request();
    QVERIFY(!request.messages.empty());
    const QString sent = QString::fromStdString(request.messages.back().content);
    QVERIFY(!sent.contains(QStringLiteral("$builtin-files")));
    const int begin = sent.indexOf(QLatin1Char('['));
    QVERIFY(begin >= 0);
    const auto references = QJsonDocument::fromJson(sent.mid(begin).toUtf8());
    QVERIFY(references.isArray());
    QCOMPARE(references.array(), QJsonArray::fromStringList({path}));
    for (const auto& message : request.messages)
        QVERIFY(message.content.find("selected_skill_context") == std::string::npos);
    QVERIFY(QFileInfo(path).exists());
}

// Keep QTest's existing init hooks, 96-DPI setup and source-path bookkeeping
// for ordinary runs; only the explicit owned child bypasses QApplication.
QTEST_MAIN_WRAPPER(AgentPanelSessionTest,
    if (argc == 2 && std::strcmp(argv[1], "--owned-exec-session-child") == 0)
        return runOwnedExecSessionChild();
    QTEST_MAIN_SETUP()
)
#include "AgentPanelSessionTest.moc"
