// Exercises the production creation-center conversation, Agent loop and
// computer tool. The deterministic slot uses an in-process editor; the
// native slot delegates every platform operation to production and controls a
// separately owned editor process through the same real conversation UI.
// The window slots use metadata/UIA only; their native captures remain separate
// fixture evidence. The owned window slot exercises actual PNG feedback through
// the Agent/ContextBuilder; a separate ordinary display slot retains frame and
// coordinate checks. Neither synthetic slot captures the OS or injects input.
#include <QApplication>
#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPushButton>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QThread>
#include <QUuid>
#include <QVBoxLayout>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <json.hpp>

#include "MaiChatTools/DesktopComputerBackend.h"
#include "MaiChatTools/DesktopComputerTools.h"
#include "agent/DesktopMaiAgentConversationSource.h"
#include "ui/ConversationSourceView.h"
#include "agent/AgentController.h"
#include "markdown/MarkdownView.h"
#include "markdown/MarkdownLabel.h"

namespace {
// The timeline hosts ordinary message widgets. Inspect the received body,
// excluding the submitted prompt and any inactive cached page.
bool hasRenderedAnswer(MarkdownView& history, const QString& expected) {
    for (auto* row : history.orderedWidgets()) {
        if (!row || row->objectName() != "messageRowIncoming") continue;
        const auto* body = row->findChild<MarkdownLabel*>("messageMarkdownView");
        if (body && body->isVisibleTo(&history) && body->markdown().contains(expected)) return true;
    }
    return false;
}


using Json = nlohmann::json;

QString evidenceDirectory() {
    const QString explicitPath = qEnvironmentVariable("MAICHAT_COMPUTER_AGENT_EVIDENCE_DIR");
    return explicitPath.isEmpty() ? qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR") : explicitPath;
}

bool saveEvidence(QWidget& widget, const QString& name) {
    const QString directory = evidenceDirectory();
    if (directory.isEmpty()) return true;
    return QDir().mkpath(directory) && widget.grab().save(QDir(directory).filePath(name + QStringLiteral(".png")));
}

struct ScriptState {
    std::atomic<bool> started{false};
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> verified{false};
    std::atomic<bool> declaredTool{false};
    std::atomic<bool> receivedChinesePrompt{false};
    std::mutex mutex;
    std::string error;
    std::vector<Json> calls;
    std::vector<Json> results;

    MaiError fail(const std::string& message) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            error = message;
        }
        failed = true;
        return {MaiErrorCode::Protocol, message};
    }
};

// One-shot simulation only: this adapter delegates to the fixture's existing
// UI/spy implementation. It has no physical input ledger and never injects OS
// input. Separate holds must remain unsupported rather than appear successful.
class CallbackNativeSession final : public DesktopNativeInputSession {
public:
    explicit CallbackNativeSession(std::function<MaiError(const DesktopNativeInput&)> callback)
        : callback_(std::move(callback)) {}
    MaiError input(const DesktopNativeInput& input) override {
        if (input.kind == DesktopNativeInputKind::KeyDown || input.kind == DesktopNativeInputKind::KeyUp ||
            input.kind == DesktopNativeInputKind::MouseDown || input.kind == DesktopNativeInputKind::MouseUp)
            return {MaiErrorCode::NotSupported, "this one-shot fixture does not support independent holds"};
        return callback_(input);
    }
    DesktopNativeInputState state() const override { return {}; }
    MaiError validate() const override { return {}; }
    MaiError releaseAll() override { return {}; }
private:
    std::function<MaiError(const DesktopNativeInput&)> callback_;
};

// Statistics wrap the one native session, including its state/cleanup. No
// second executor or held-state projection is introduced by the test fixture.
class CountingNativeSession final : public DesktopNativeInputSession {
public:
    using Receipt = std::function<MaiError(MaiError, const char*)>;
    CountingNativeSession(std::shared_ptr<DesktopNativeInputSession> native, std::function<void()> beganInput,
                          Receipt receipt)
        : native_(std::move(native)), beganInput_(std::move(beganInput)), receipt_(std::move(receipt)) {}
    MaiError input(const DesktopNativeInput& input) override {
        beganInput_();
        return receipt_(native_->input(input), "input");
    }
    MaiError inputEvents(const std::vector<DesktopInputEvent>& events, const DesktopNativeInput& scope,
                         const DesktopInputPort& port, const DesktopInputOptions& options) override {
        beganInput_();
        return receipt_(native_->inputEvents(events, scope, port, options), "inputEvents");
    }
    DesktopNativeInputState state() const override { return native_->state(); }
    MaiError validate() const override { return receipt_(native_->validate(), "validate"); }
    MaiError resetControls() override { return receipt_(native_->resetControls(), "resetControls"); }
    MaiError releaseAll() override { return receipt_(native_->releaseAll(), "releaseAll"); }
    DesktopInputCapabilities capabilities() const override { return native_->capabilities(); }
    DesktopInputFeedbackBatch feedback(std::uint64_t after, std::uint32_t limit) const override {
        return native_->feedback(after, limit);
    }
private:
    std::shared_ptr<DesktopNativeInputSession> native_;
    std::function<void()> beganInput_;
    Receipt receipt_;
};

// The editor operations stay on the GUI thread. This seam never uses global
// mouse/keyboard input and therefore also runs under an offscreen Qt platform.
class EditorBackend final : public DesktopComputerBackend, public std::enable_shared_from_this<EditorBackend> {
public:
    EditorBackend(QWidget& scene, QWidget& editorWindow, QLineEdit& editor)
        : scene_(scene), editorWindow_(editorWindow), editor_(editor) {}

    std::shared_ptr<DesktopNativeInputSession> createInputSession() override {
        ++sessionCreations;
        return std::make_shared<CallbackNativeSession>([owner = shared_from_this()](const DesktopNativeInput& input) {
            return owner->input(input);
        });
    }

    MaiResult<std::vector<DesktopNativeWindow>> windows() override {
        std::vector<DesktopNativeWindow> output;
        onUi([&] {
            const QPoint topLeft = editorWindow_.mapToGlobal(QPoint());
            output.push_back({9001, std::uint64_t(QCoreApplication::applicationPid()),
                "MaiChat isolated agent editor", "Integration fixture",
                double(topLeft.x()), double(topLeft.y()),
                double(editorWindow_.width()), double(editorWindow_.height())});
        });
        return output;
    }
    MaiResult<std::vector<DesktopNativeElement>> elements(const DesktopNativeWindow&) override {
        std::vector<DesktopNativeElement> output;
        onUi([&] {
            const QPoint point = editor_.mapToGlobal(QPoint());
            output.push_back({"text", "Isolated agent editor input", double(point.x()), double(point.y()),
                              double(editor_.width()), double(editor_.height()), "owned-fixture-editor", "owned-editor"});
        });
        return output;
    }
    MaiResult<DesktopNativeAccessibilitySnapshot> inspectElements(
        const DesktopNativeWindow& window, const std::function<bool()>& canceled) override {
        if (canceled && canceled()) return {MaiErrorCode::Canceled, "fixture inspection canceled"};
        const auto listed = elements(window);
        if (!listed) return listed.error();
        DesktopNativeAccessibilitySnapshot snapshot;
        snapshot.elements = listed.value();
        snapshot.provider = "owned_editor_widget";
        snapshot.countsKnown = true;
        snapshot.visitedNodes = snapshot.elements.size();
        onUi([&] {
            ++readCount;
            snapshot.documentText = editor_.text().toUtf8().toStdString();
        });
        return snapshot;
    }
    MaiResult<DesktopNativeElement> resolveElement(const DesktopNativeWindow& window,
        const DesktopNativeElement& observed, const std::function<bool()>& canceled) override {
        if (canceled && canceled()) return {MaiErrorCode::Canceled, "fixture editor resolution canceled"};
        const auto current = elements(window);
        if (!current) return current.error();
        for (const auto& element : current.value()) if (element.nativeId == observed.nativeId) return element;
        return {MaiErrorCode::NotFound, "fixture editor identity changed"};
    }
    MaiError setElementValue(const DesktopNativeWindow&, const DesktopNativeElement& element,
                             const std::string& value, const std::function<bool()>& canceled) override {
        if (canceled && canceled()) return {MaiErrorCode::Canceled, "fixture value operation canceled"};
        if (element.nativeId != "owned-fixture-editor")
            return {MaiErrorCode::NotFound, "fixture editor identity changed"};
        onUi([&] {
            editor_.setText(QString::fromUtf8(value.data(), int(value.size())));
            ++inputCount;
            if (value.empty()) sawEmptyReplacement = true;
            evidenceOk = evidenceOk && saveEvidence(scene_, QStringLiteral("computer-agent-step-%1")
                .arg(inputCount, 2, 10, QLatin1Char('0')));
        });
        return {};
    }
    MaiError capture(const DesktopNativeWindow&, MaiScreenshot& output) override {
        ++captureCount;
        QImage image;
        onUi([&] { image = editorWindow_.grab().toImage(); });
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
            return {MaiErrorCode::Internal, "could not encode isolated editor screenshot"};
        output.width = image.width();
        output.height = image.height();
        output.pngBytes.assign(png.begin(), png.end());
        return {};
    }
    MaiError activate(const DesktopNativeWindow&) override {
        onUi([&] { focused_ = true; });
        return {};
    }
    MaiResult<bool> isFocused(const DesktopNativeWindow&) override {
        bool result = false;
        onUi([&] { result = focused_; });
        return result;
    }
    MaiResult<bool> secureInput() override {
        bool secure = false;
        onUi([&] { secure = editor_.echoMode() != QLineEdit::Normal; });
        return secure;
    }
    MaiError input(const DesktopNativeInput& input) override {
        if (input.isCanceled && input.isCanceled()) return {MaiErrorCode::Canceled, "fixture input canceled"};
        MaiError result;
        onUi([&] {
            if (input.kind == DesktopNativeInputKind::Click) {
                editor_.setFocus(Qt::MouseFocusReason);
            } else if (input.kind == DesktopNativeInputKind::Type) {
                editor_.insert(QString::fromUtf8(input.text.data(), int(input.text.size())));
            } else if (input.kind == DesktopNativeInputKind::ReplaceFocusedText) {
                editor_.selectAll();
                if (input.text.empty()) QTest::keyClick(&editor_, Qt::Key_Backspace);
                else editor_.insert(QString::fromUtf8(input.text.data(), int(input.text.size())));
            } else if (input.kind == DesktopNativeInputKind::Key && input.key == "Ctrl+A") {
                QTest::keyClick(&editor_, Qt::Key_A, Qt::ControlModifier);
            } else if (input.kind == DesktopNativeInputKind::Key && input.key == "Enter") {
                QTest::keyClick(&editor_, Qt::Key_Return);
            } else {
                result = {MaiErrorCode::NotSupported, "unexpected integration fixture input"};
                return;
            }
            ++inputCount;
            if (input.kind == DesktopNativeInputKind::ReplaceFocusedText && input.text.empty()) sawEmptyReplacement = true;
            if (input.kind == DesktopNativeInputKind::Key && input.key == "Ctrl+A") sawSelectAll = true;
            evidenceOk = evidenceOk && saveEvidence(scene_, QStringLiteral("computer-agent-step-%1")
                                                                 .arg(inputCount, 2, 10, QLatin1Char('0')));
        });
        return result;
    }
    MaiResult<std::string> focusedText(const DesktopNativeWindow&) override {
        std::string output;
        onUi([&] {
            ++readCount;
            output = editor_.text().toUtf8().toStdString();
        });
        return output;
    }

    int sessionCreations = 0;
    int inputCount = 0;
    int readCount = 0;
    int captureCount = 0;
    bool sawEmptyReplacement = false;
    bool sawSelectAll = false;
    bool evidenceOk = true;

private:
    void onUi(const std::function<void()>& action) {
        if (QThread::currentThread() == scene_.thread()) action();
        else QMetaObject::invokeMethod(&scene_, action, Qt::BlockingQueuedConnection);
    }

    QWidget& scene_;
    QWidget& editorWindow_;
    QLineEdit& editor_;
    bool focused_ = false;
};

// Match the fixture's exact role/label while consuming only metadata emitted by
// the tree formatter. A longer label or unknown suffix never aliases the editor.
bool fixtureEditorLine(const std::string& line, const std::string& expectedRole,
                       const std::string& expectedLabel, std::size_t& index) {
    std::istringstream entry(line);
    std::string role, label;
    if (!(entry >> index >> role) || role != expectedRole) return false;
    std::getline(entry >> std::ws, label);
    if (label.compare(0, expectedLabel.size(), expectedLabel) != 0) return false;
    std::string suffix = label.substr(expectedLabel.size());
    for (const auto* flag : {" [disabled]", " [offscreen]"}) {
        const std::string marker(flag);
        if (suffix.compare(0, marker.size(), marker) == 0) suffix.erase(0, marker.size());
    }
    const std::string boundsPrefix = " [window-logical-bounds:";
    if (suffix.compare(0, boundsPrefix.size(), boundsPrefix) == 0) {
        const auto closing = suffix.find("]]", boundsPrefix.size());
        if (closing == std::string::npos) return false;
        const auto bounds = Json::parse(suffix.substr(boundsPrefix.size(), closing - boundsPrefix.size() + 1),
                                        nullptr, false);
        if (!bounds.is_array() || bounds.size() != 4) return false;
        for (const auto& value : bounds)
            if (!value.is_number() || !std::isfinite(value.get<double>())) return false;
        if (bounds[2].get<double>() <= 0 || bounds[3].get<double>() <= 0) return false;
        suffix.erase(0, closing + 2);
    }
    const std::string actionsPrefix = " [actions:";
    if (suffix.compare(0, actionsPrefix.size(), actionsPrefix) == 0) {
        if (suffix.back() != ']' || suffix.find('[', actionsPrefix.size()) != std::string::npos ||
            suffix.find(']', actionsPrefix.size()) != suffix.size() - 1) return false;
        suffix.clear();
    }
    return suffix.empty();
}

// The script consumes returned Sky window identities and indexed accessibility
// state. Native value mutation and final readback cross the actual tool seam.
class ComputerScriptModel final : public MaiModelClient {
public:
    ComputerScriptModel(std::shared_ptr<ScriptState> state, std::string prompt, std::string expected,
                        std::string expectedTitle = "MaiChat isolated agent editor",
                        std::string inputLabel = "Isolated agent editor input", std::string selectAllKey = "Ctrl+A",
                        bool native = false, std::function<bool()> confirmEditor = {})
        : state_(std::move(state)), prompt_(std::move(prompt)), expected_(std::move(expected)),
          expectedTitle_(std::move(expectedTitle)), inputLabel_(std::move(inputLabel)),
          selectAllKey_(std::move(selectAllKey)), confirmEditor_(std::move(confirmEditor)) {
#if defined(Q_OS_MACOS)
        inputRole_ = native ? "AXTextField" : "text";
#else
        inputRole_ = native ? "edit" : "text";
#endif
        steps_ = {
            {{"method", "list_windows"}}, {{"method", "get_window_state"}}, {{"method", "click"}},
            {{"method", "get_window_state"}}, {{"method", "type_text"}, {"text", native ? "原生中文草稿" : "Old draft"}},
            {{"method", "get_window_state"}}, {{"method", "press_key"}, {"key", "Ctrl+A"}},
            {{"method", "get_window_state"}}, {{"method", "type_text"}, {"text", native ? "组合键替换中文" : "Intermediate text"}},
            {{"method", "get_window_state"}}, {{"method", "set_value"}, {"value", ""}},
            {{"method", "get_window_state"}}, {{"method", "set_value"}, {"value", expected_}},
            {{"method", "get_window_state"}}, {{"method", "press_key"}, {"key", "Enter"}},
            {{"method", "get_window_state"}}, {{"method", "get_window_state"}}};
    }

    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        if (cancel.load()) return {MaiErrorCode::Canceled, "integration script canceled"};
        state_->started = true;
        for (const auto& tool : request.tools) {
            if (tool.name != "computer") continue;
            const auto schema = Json::parse(tool.parametersJson, nullptr, false);
            if (!schema.is_object() || !schema.contains("properties") ||
                !schema["properties"].contains("method") || !schema["properties"].contains("parameters"))
                return state_->fail("computer did not declare the canonical method/parameters envelope");
            state_->declaredTool = true;
        }
        for (const auto& message : request.messages) {
            if (!message.images.empty()) return state_->fail("text-only state workflow unexpectedly sent images");
            if (message.role == MaiModelRole::User && message.content == prompt_) state_->receivedChinesePrompt = true;
        }
        if (!state_->declaredTool.load()) return state_->fail("computer was absent from the real Agent tool list");
        if (next_ != 0) {
            Json result;
            int matches = 0;
            for (const auto& message : request.messages) {
                if (message.role != MaiModelRole::ToolResult || message.toolCallId != lastCallId_) continue;
                result = Json::parse(message.content, nullptr, false);
                ++matches;
            }
            if (matches != 1 || result.is_discarded())
                return state_->fail("the Agent lost the unique paired canonical computer result");
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->results.push_back(result);
            }
            const std::string previousMethod = steps_[next_ - 1]["method"];
            if (previousMethod == "list_windows") {
                if (!result.is_array()) return state_->fail("list_windows did not return its window array");
                int found = 0;
                for (const auto& window : result) if (window.value("title", std::string()) == expectedTitle_) {
                    window_ = window;
                    ++found;
                }
                if (found != 1 || !window_.contains("id") || !window_.contains("app"))
                    return state_->fail("the owned editor was not uniquely identified by native discovery");
            } else if (previousMethod == "get_window_state") {
                if (!result.is_object() || result.value("window", Json::object()) != window_ ||
                    !result.contains("screenshots") || !result["screenshots"].empty() ||
                    !result.contains("accessibility") || !result["accessibility"].is_object())
                    return state_->fail("get_window_state lost the listed window identity or text-only state");
                const auto& accessibility = result["accessibility"];
                const auto treeText = accessibility.value("tree", std::string());
                std::istringstream tree(treeText);
                std::string line;
                int found = 0;
                while (std::getline(tree, line)) {
                    std::size_t index = 0;
                    if (!fixtureEditorLine(line, inputRole_, inputLabel_, index)) continue;
                    elementIndex_ = index;
                    ++found;
                }
                if (found != 1) return state_->fail("the current accessibility tree did not uniquely index the editor: role=" +
                    inputRole_ + ", label=" + inputLabel_ + ", matches=" + std::to_string(found) +
                    ", tree=" + treeText.substr(0, 2048));
                if (next_ == steps_.size()) {
                    if (accessibility.value("document_text", std::string()) != expected_)
                        return state_->fail("actual native accessibility readback did not match the final editor value");
                    state_->verified = true;
                }
            } else if (!result.is_object() || !result.value("dispatched", false) || result.value("verified", true)) {
                return state_->fail("native mutation did not report dispatched=true and verified=false");
            }
        }
        if (next_ == steps_.size()) {
            if (!state_->verified.load()) return state_->fail("refusing final answer before actual editor readback");
            if (confirmEditor_ && !confirmEditor_())
                return state_->fail("native readback did not match the owned child's independent Enter confirmation");
            if (sink.onText) sink.onText("已读回确认：" + expected_);
            state_->done = true;
            return {};
        }
        Json parameters = steps_[next_];
        const auto method = parameters["method"].get<std::string>();
        parameters.erase("method");
        if (method != "list_windows") parameters["window"] = window_;
        if (method == "get_window_state") {
            parameters["include_screenshot"] = false;
            parameters["include_text"] = true;
        }
        if (method == "click" || method == "set_value") parameters["element_index"] = elementIndex_;
        if (method == "press_key" && parameters.value("key", std::string()) == "Ctrl+A") parameters["key"] = selectAllKey_;
        const Json arguments{{"method", method}, {"parameters", parameters}};
        lastCallId_ = "computer-agent-fixture-" + std::to_string(next_);
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->calls.push_back(arguments);
        }
        if (sink.onText) sink.onText("正在操作隔离编辑器：" + method + "。\n");
        if (sink.onToolCall) sink.onToolCall({lastCallId_, "computer", arguments.dump()});
        ++next_;
        return {};
    }
    MaiWireApi wireApi() const override { return MaiWireApi::Responses; }

private:
    std::shared_ptr<ScriptState> state_;
    std::string prompt_, expected_, expectedTitle_, inputLabel_, inputRole_, selectAllKey_, lastCallId_;
    std::function<bool()> confirmEditor_;
    Json window_;
    std::vector<Json> steps_;
    std::size_t next_ = 0;
    std::size_t elementIndex_ = 0;
};

// This backend owns synthetic display pixels and receives ordinary controller
// input only. It never lists real windows, captures the OS or injects input.
class FakeDisplayBackend final : public DesktopComputerBackend, public std::enable_shared_from_this<FakeDisplayBackend> {
public:
    explicit FakeDisplayBackend(bool windowMode = false) : windowMode_(windowMode), producerEpochMs_(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() + 60000) {}

    std::shared_ptr<DesktopNativeInputSession> createInputSession() override {
        ++sessionCreations;
        return std::make_shared<CallbackNativeSession>([owner = shared_from_this()](const DesktopNativeInput& input) {
            return owner->input(input);
        });
    }

    MaiResult<std::vector<DesktopNativeDisplay>> displays() override {
        return std::vector<DesktopNativeDisplay>{{71, 0, 0, 1920, 1080, true},
                                                 {72, -1600, -90, 1600, 900, false}};
    }
    MaiError captureDisplay(const DesktopNativeDisplay& display, MaiScreenshot& output,
                            const CaptureOptions& options) override {
        output = {};
        if (display.id != 72) return {MaiErrorCode::InvalidInput, "fixture display identity changed"};
        if (options.isCanceled && options.isCanceled()) return {MaiErrorCode::Canceled, "fixture capture canceled"};
        sawCancellationCallback = sawCancellationCallback && bool(options.isCanceled);
        if (captures != 0) {
            if (options.afterFrameSequence != frameSequence_ || options.afterFrameReceivedAtMs <= 0)
                return {MaiErrorCode::Protocol, "post-input observation lacked the preceding frame barrier"};
            ++freshBarrierCount;
        }
        ++captures;
        ++frameSequence_;
        // A private producer clock/tick is independent of the requested
        // threshold. Native timing/permissions are tested by the native suite.
        const std::int64_t receivedAtMs = producerEpochMs_ + std::int64_t(captures) * 16;
        if (frameSequence_ <= options.afterFrameSequence || receivedAtMs <= options.afterFrameReceivedAtMs)
            return {MaiErrorCode::Busy, "fixture producer has no fresh frame"};
        QImage image(96, 54, QImage::Format_RGB32);
        image.fill(QColor(20 + captures * 30, 80, 180));
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
            return {MaiErrorCode::Internal, "could not encode owned display pixels"};
        output.width = image.width();
        output.height = image.height();
        output.pngBytes.assign(png.begin(), png.end());
        output.frameSequence = frameSequence_;
        output.frameReceivedAtMs = receivedAtMs;
        return {};
    }
    MaiResult<std::vector<DesktopNativeWindow>> windows() override {
        ++windowBoundaryCalls;
        if (windowMode_) return std::vector<DesktopNativeWindow>{{7201, 72001, "Owned image feedback window",
            "Owned image fixture", -1600, -90, 1600, 900}};
        return std::vector<DesktopNativeWindow>{};
    }
    MaiResult<std::vector<DesktopNativeElement>> elements(const DesktopNativeWindow&) override {
        ++windowBoundaryCalls;
        return {MaiErrorCode::NotSupported, "fixture display has no window UIA"};
    }
    MaiError capture(const DesktopNativeWindow&, MaiScreenshot& output) override {
        ++windowBoundaryCalls;
        output = {};
        if (!windowMode_) return {MaiErrorCode::NotSupported, "fixture only captures its owned display"};
        ++captures;
        QImage image(96, 54, QImage::Format_RGB32);
        image.fill(QColor(20 + captures * 30, 80, 180));
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
            return {MaiErrorCode::Internal, "could not encode owned window pixels"};
        output.width = image.width();
        output.height = image.height();
        output.pngBytes.assign(png.begin(), png.end());
        return {};
    }
    MaiError activate(const DesktopNativeWindow&) override {
        ++windowBoundaryCalls;
        return windowMode_ ? MaiError{} : MaiError{MaiErrorCode::NotSupported, "display input must not activate a selected window"};
    }
    MaiResult<bool> isFocused(const DesktopNativeWindow&) override {
        ++windowBoundaryCalls;
        return windowMode_;
    }
    MaiResult<bool> secureInput() override { return false; }
    MaiError input(const DesktopNativeInput& input) override {
        if (input.isCanceled && input.isCanceled()) return {MaiErrorCode::Canceled, "fixture input canceled"};
        if (windowMode_) {
            if (input.desktopScope || input.expectedWindowId != 7201 || input.expectedProcessId != 72001)
                return {MaiErrorCode::Protocol, "owned window input lost its observed native identity"};
        } else if (!input.desktopScope || input.display.id != 72 || input.expectedWindowId || input.expectedProcessId)
            return {MaiErrorCode::Protocol, "display input was incorrectly bound to a window"};
        if (input.kind == DesktopNativeInputKind::Key && input.key == "Meta") sawLauncherKey = true;
        else if (input.kind == DesktopNativeInputKind::Type) typedText = input.text;
        else if (input.kind == DesktopNativeInputKind::Move || (windowMode_ && input.kind == DesktopNativeInputKind::Click)) {
            if (std::abs(input.x - (-1200.25)) > 0.01 || std::abs(input.y - 359.5) > 0.01)
                return {MaiErrorCode::Protocol, "display movement ignored the negative native display origin"};
            sawMove = true;
        } else return {MaiErrorCode::NotSupported, "unexpected owned display input"};
        ++inputs;
        return {};
    }
    MaiResult<std::string> focusedText(const DesktopNativeWindow&) override {
        ++windowBoundaryCalls;
        return {MaiErrorCode::NotSupported, "display fixture has no window text readback"};
    }

    int sessionCreations = 0;
    int captures = 0;
    int inputs = 0;
    int freshBarrierCount = 0;
    int windowBoundaryCalls = 0;
    bool sawCancellationCallback = true;
    bool sawLauncherKey = false;
    bool sawMove = false;
    std::string typedText;

private:
    bool windowMode_ = false;
    std::int64_t producerEpochMs_ = 0;
    std::uint64_t frameSequence_ = 0;
};

struct DisplayScriptState : ScriptState {
    std::atomic<int> imageObservations{0};
    std::vector<std::string> observedTokens;
    std::vector<std::string> imagePaths;
};

// A scripted model tests the real Agent/ContextBuilder multimodal round trip.
// Explicit fresh window-state calls replace the removed display model protocol;
// screenshot metadata indexes attached images, never a local-path URL.
class DisplayComputerScriptModel final : public MaiModelClient {
public:
    DisplayComputerScriptModel(std::shared_ptr<DisplayScriptState> state, std::string prompt, std::string workspace)
        : state_(std::move(state)), prompt_(std::move(prompt)), workspace_(std::move(workspace)) {}

    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        if (cancel.load()) return {MaiErrorCode::Canceled, "owned image Agent fixture canceled"};
        state_->started = true;
        if (QFileInfo(QString::fromStdString(request.workingDirectory)).canonicalFilePath() !=
            QFileInfo(QString::fromStdString(workspace_)).canonicalFilePath())
            return state_->fail("the image Agent request changed its working directory");
        for (const auto& tool : request.tools) {
            if (tool.name != "computer") continue;
            const auto schema = Json::parse(tool.parametersJson, nullptr, false);
            if (!schema.is_object() || !schema.contains("properties") ||
                !schema["properties"].contains("method") || !schema["properties"].contains("parameters"))
                return state_->fail("the Agent did not declare the canonical computer envelope");
            state_->declaredTool = true;
        }
        for (const auto& message : request.messages)
            if (message.role == MaiModelRole::User && message.content == prompt_) state_->receivedChinesePrompt = true;
        if (!state_->declaredTool.load()) return state_->fail("computer was absent from the image script");
        if (next_ != 0) {
            std::size_t resultIndex = request.messages.size();
            Json result;
            for (std::size_t index = 0; index < request.messages.size(); ++index) {
                const auto& message = request.messages[index];
                if (message.role != MaiModelRole::ToolResult || message.toolCallId != lastCallId_) continue;
                if (resultIndex != request.messages.size()) return state_->fail("computer tool result was duplicated");
                resultIndex = index;
                result = Json::parse(message.content, nullptr, false);
            }
            if (resultIndex == request.messages.size() || result.is_discarded())
                return state_->fail("image Agent lost the paired computer result");
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->results.push_back(result);
            }
            if (next_ == 1) {
                if (!result.is_array() || result.size() != 1) return state_->fail("owned window listing was lost");
                window_ = result.front();
                if (window_.value("title", std::string()) != "Owned image feedback window" ||
                    !window_.contains("app") || !window_.contains("id"))
                    return state_->fail("the actual owned window identity was not returned");
            } else if ((next_ % 2) == 0) {
                if (!result.is_object() || result.value("window", Json::object()) != window_ ||
                    !result.contains("screenshots") || !result["screenshots"].is_array() ||
                    result["screenshots"].size() != 1 || !result.contains("accessibility") || !result["accessibility"].is_null())
                    return state_->fail("window screenshot metadata did not survive the actual Agent round trip");
                const auto& image = result["screenshots"].front();
                const auto token = image.value("id", std::string());
                if (token.empty() || token == screenshotId_ || image.value("image_attachment_index", -1) != 0 ||
                    image.contains("url") || image.value("width", 0.0) != 1600 || image.value("height", 0.0) != 900 ||
                    image.value("originX", 0.0) != -1600 || image.value("originY", 0.0) != -90)
                    return state_->fail("screenshot identity, attachment index or logical bounds are incorrect");
                if (resultIndex + 1 >= request.messages.size()) return state_->fail("tool result has no following image message");
                const auto& pixels = request.messages[resultIndex + 1];
                if (pixels.role != MaiModelRole::User || pixels.images.size() != 1 || pixels.images.front().mimeType != "image/png")
                    return state_->fail("ContextBuilder did not send the owned PNG after its result");
                const QString path = QString::fromStdString(pixels.images.front().path);
                const QImage decoded(path);
                const auto root = QFileInfo(QString::fromStdString(workspace_)).canonicalFilePath();
                const auto imageRoot = QFileInfo(path).canonicalFilePath();
                const int frame = state_->imageObservations.load() + 1;
                if (decoded.size() != QSize(96, 54) || root.isEmpty() ||
                    !QDir::fromNativeSeparators(imageRoot).startsWith(QDir::fromNativeSeparators(root) + QLatin1Char('/')) ||
                    decoded.pixelColor(0, 0) != QColor(20 + frame * 30, 80, 180))
                    return state_->fail("the model image is not the actual PNG generated for this owned window state");
                screenshotId_ = token;
                ++state_->imageObservations;
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->observedTokens.push_back(token);
                state_->imagePaths.push_back(pixels.images.front().path);
            } else if (!result.is_object() || !result.value("dispatched", false) || result.value("verified", true)) {
                return state_->fail("owned window input did not return truthful dispatch facts");
            }
        }
        if (next_ == 8) {
            if (state_->imageObservations.load() != 4) return state_->fail("missing one of four real PNG observations");
            if (sink.onText) sink.onText("Display fixture completed: explicit fresh owned-window pixels followed every action.");
            state_->done = true;
            return {};
        }
        std::string method;
        Json parameters = Json::object();
        if (next_ == 0) method = "list_windows";
        else {
            parameters["window"] = window_;
            if (next_ % 2 == 1) method = "get_window_state";
            else if (next_ == 2) { method = "press_key"; parameters["key"] = "Meta"; }
            else if (next_ == 4) { method = "type_text"; parameters["text"] = "Owned display fixture draft"; }
            else {
                method = "click";
                parameters["x"] = 399.75;
                parameters["y"] = 449.5;
                parameters["screenshotId"] = screenshotId_;
            }
        }
        const Json arguments{{"method", method}, {"parameters", parameters}};
        lastCallId_ = "image-agent-fixture-" + std::to_string(next_);
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->calls.push_back(arguments);
        }
        if (sink.onToolCall) sink.onToolCall({lastCallId_, "computer", arguments.dump()});
        ++next_;
        return {};
    }
    MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
private:
    std::shared_ptr<DisplayScriptState> state_;
    std::string prompt_, workspace_, lastCallId_, screenshotId_;
    Json window_;
    int next_ = 0;
};

Json readOwnedEditorState(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return Json::parse(file.readAll().toStdString(), nullptr, false);
}

bool saveJsonEvidence(const QString& path, const Json& value) {
    const QByteArray bytes = QByteArray::fromStdString(value.dump(2));
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

struct OwnedNativeEditor {
    QProcess process;
    ~OwnedNativeEditor() {
        if (process.state() == QProcess::NotRunning) return;
        process.terminate();
        if (!process.waitForFinished(2000)) {
            process.kill();
            process.waitForFinished(2000);
        }
    }
};

// Only discovery is narrowed. All capture, activation, input, foreground,
// secure-input and text-read operations use the production implementation.
class ScopedNativeBackend final : public DesktopComputerBackend, public std::enable_shared_from_this<ScopedNativeBackend> {
public:
    ScopedNativeBackend(std::shared_ptr<DesktopComputerBackend> native, DesktopNativeWindow target,
                        QString screenshotDirectory)
        : native_(std::move(native)), target_(std::move(target)), screenshotDirectory_(std::move(screenshotDirectory)) {}

    std::shared_ptr<DesktopNativeInputSession> createInputSession() override {
        ++sessionCreations;
        auto native = native_->createInputSession();
        if (!native) {
            remember(MaiError{MaiErrorCode::NotSupported, "production backend has no owned input session"},
                     "createInputSession");
            return {};
        }
        const auto owner = shared_from_this();
        return std::make_shared<CountingNativeSession>(std::move(native), [owner] {
            owner->beganInput = true;
            ++owner->inputs;
        }, [owner](MaiError error, const char* operation) { return owner->remember(std::move(error), operation); });
    }
    DesktopInputCapabilities inputCapabilities() const override { return native_->inputCapabilities(); }

    MaiResult<std::vector<DesktopNativeWindow>> windows() override {
        const auto listed = remember(native_->windows(), "windows");
        if (!listed) return listed.error();
        std::vector<DesktopNativeWindow> owned;
        for (const auto& window : listed.value())
            if (window.processId == target_.processId) owned.push_back(window);
        return owned;
    }
    MaiResult<std::vector<DesktopNativeElement>> elements(const DesktopNativeWindow& window) override {
        return remember(native_->elements(window), "elements");
    }
    MaiResult<std::string> applicationId(const DesktopNativeWindow& window) override {
        return remember(native_->applicationId(window), "applicationId");
    }
    MaiResult<DesktopNativeAccessibilitySnapshot> inspectElements(
        const DesktopNativeWindow& window, const std::function<bool()>& canceled) override {
        auto snapshot = remember(native_->inspectElements(window, canceled), "inspectElements");
        if (!snapshot) return snapshot.error();
        // Dedicated owned editor: the ordinary focused-value API is genuine
        // native readback of its relevant document, not a synthetic expected value.
        const auto text = focusedText(window);
        if (!text) return text.error();
        snapshot.value().documentText = text.value();
        return snapshot;
    }
    MaiResult<DesktopNativeElement> resolveElement(const DesktopNativeWindow& window,
        const DesktopNativeElement& observed, const std::function<bool()>& canceled) override {
        return remember(native_->resolveElement(window, observed, canceled), "resolveElement");
    }
    MaiError setElementValue(const DesktopNativeWindow& window, const DesktopNativeElement& observed,
        const std::string& value, const std::function<bool()>& canceled) override {
        beganInput = true;
        ++inputs;
        return remember(native_->setElementValue(window, observed, value, canceled), "setElementValue");
    }
    MaiError capture(const DesktopNativeWindow& window, MaiScreenshot& output) override {
        const MaiError result = remember(native_->capture(window, output), "capture");
        if (result) return result;
        const int index = captures.fetch_add(1);
        if (!screenshotDirectory_.isEmpty()) {
            QSaveFile file(QDir(screenshotDirectory_).filePath(QStringLiteral("native-editor-%1.png")
                                                                 .arg(index, 3, 10, QLatin1Char('0'))));
            if (!file.open(QIODevice::WriteOnly) ||
                file.write(reinterpret_cast<const char*>(output.pngBytes.data()), qint64(output.pngBytes.size())) !=
                    qint64(output.pngBytes.size()) || !file.commit())
                return remember(MaiError{MaiErrorCode::Internal, "could not preserve production native editor screenshot"}, "evidence");
        }
        return {};
    }
    MaiError activate(const DesktopNativeWindow& window) override {
        return remember(native_->activate(window), "activate");
    }
    MaiError activateForInput(const DesktopNativeWindow& window) override {
        return remember(native_->activateForInput(window), "activateForInput");
    }
    MaiResult<bool> isFocused(const DesktopNativeWindow& window) override {
        const auto focused = remember(native_->isFocused(window), "isFocused");
#if defined(Q_OS_WIN)
        if (focused && !focused.value() &&
            GetForegroundWindow() != reinterpret_cast<HWND>(std::uintptr_t(target_.id))) lostForeground = true;
#endif
        return focused;
    }
    MaiResult<bool> inputFocused(const DesktopNativeWindow& window) override {
        const auto focused = remember(native_->inputFocused(window), "inputFocused");
#if defined(Q_OS_WIN)
        if (focused && !focused.value() &&
            GetForegroundWindow() != reinterpret_cast<HWND>(std::uintptr_t(target_.id))) lostForeground = true;
#endif
        return focused;
    }
    MaiResult<bool> secureInput() override { return remember(native_->secureInput(), "secureInput"); }
    MaiError input(const DesktopNativeInput&) override {
        // Controller dispatch must use the counted production session. Keep an
        // accidental legacy call visible without executing a second input path.
        return remember(MaiError{MaiErrorCode::NotSupported, "native integration input requires its owned session"},
                        "legacy_input");
    }
    MaiResult<std::string> focusedText(const DesktopNativeWindow& window) override {
        ++reads;
        return remember(native_->focusedText(window), "focusedText");
    }
    Json diagnostics() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return Json{{"backend", "production_native_scoped_to_owned_child"},
                    {"child_pid", target_.processId}, {"window_id", std::to_string(target_.id)},
                    {"session_creations", sessionCreations.load()},
                    {"input_attempts", inputs.load()}, {"captures", captures.load()},
                    {"text_reads", reads.load()}, {"failures", failures_}};
    }

    std::atomic<int> sessionCreations{0};
    std::atomic<int> captures{0};
    std::atomic<int> inputs{0};
    std::atomic<int> reads{0};
    std::atomic<bool> beganInput{false};
    std::atomic<bool> lostForeground{false};

private:
    MaiError remember(MaiError error, const char* operation) {
        if (error) {
            bool ownedForeground = true;
#if defined(Q_OS_WIN)
            ownedForeground = GetForegroundWindow() == reinterpret_cast<HWND>(std::uintptr_t(target_.id));
#endif
            if (error.code() == MaiErrorCode::Busy && !ownedForeground) lostForeground = true;
            std::lock_guard<std::mutex> lock(mutex_);
            failures_.push_back({{"operation", operation}, {"code", maiErrorCodeToString(error.code())},
                                 {"message", error.message()}, {"owned_foreground", ownedForeground}});
        }
        return error;
    }
    template <typename T>
    MaiResult<T> remember(MaiResult<T> result, const char* operation) {
        if (!result) remember(result.error(), operation);
        return result;
    }

    std::shared_ptr<DesktopComputerBackend> native_;
    DesktopNativeWindow target_;
    QString screenshotDirectory_;
    mutable std::mutex mutex_;
    Json failures_ = Json::array();
};

MaiResult<bool> waitForOwnedNativeForeground(DesktopComputerBackend& backend, const DesktopNativeWindow& target,
                                           QProcess& child, const QString& readyPath) {
    bool parsed = false;
    int seconds = qEnvironmentVariableIntValue("MAICHAT_COMPUTER_NATIVE_WAIT_FOCUS_SECONDS", &parsed);
    seconds = !parsed || seconds < 0 ? 0 : (seconds > 120 ? 120 : seconds);
    Json ready{{"child_pid", target.processId}, {"window_id", std::to_string(target.id)},
               {"title", target.title}, {"wait_focus_seconds", seconds}, {"state", "waiting_for_actual_foreground"}};
    if (!readyPath.isEmpty() && !saveJsonEvidence(readyPath, ready))
        return {MaiErrorCode::Internal, "could not save native creation-center readiness evidence"};
    qInfo("native creation-center editor ready: child_pid=%llu window_id=%llu title=%s wait_seconds=%d",
          static_cast<unsigned long long>(target.processId), static_cast<unsigned long long>(target.id),
          target.title.c_str(), seconds);
    QElapsedTimer elapsed;
    QElapsedTimer stable;
    elapsed.start();
    do {
        if (child.state() != QProcess::Running)
            return {MaiErrorCode::NotFound, "owned editor exited while waiting for actual foreground"};
        bool foreground = false;
        bool released = true;
#if defined(Q_OS_WIN)
        DWORD pid = 0;
        const HWND handle = reinterpret_cast<HWND>(std::uintptr_t(target.id));
        if (!GetWindowThreadProcessId(handle, &pid) || pid != target.processId)
            return {MaiErrorCode::NotFound, "owned editor window identity changed while waiting for actual foreground"};
        foreground = GetForegroundWindow() == handle;
        for (int key = 1; key < 255 && released; ++key) released = (GetAsyncKeyState(key) & 0x8000) == 0;
#else
        const auto focused = backend.isFocused(target);
        if (!focused) return focused.error();
        foreground = focused.value();
#endif
        if (foreground && released) {
            if (!stable.isValid()) stable.start();
            if (stable.elapsed() >= 200) {
                ready["state"] = "actual_foreground_and_idle";
                if (!readyPath.isEmpty() && !saveJsonEvidence(readyPath, ready))
                    return {MaiErrorCode::Internal, "could not save native foreground readiness evidence"};
                return true;
            }
        } else {
            stable.invalidate();
            if (seconds == 0) break;
        }
        QTest::qWait(10);
    } while (elapsed.elapsed() < (seconds == 0 ? 250 : seconds * 1000));
    ready["state"] = "not_foreground_no_input_sent";
    if (!readyPath.isEmpty() && !saveJsonEvidence(readyPath, ready))
        return {MaiErrorCode::Internal, "could not save native foreground timeout evidence"};
    return false;
}

// QTest assertions may exit a function early. Keep the GUI event loop alive
// while stopping the worker so a pending blocking editor call can finish.
struct StopAgentOnExit {
    AgentController& controller;
    QString session;
    ~StopAgentOnExit() {
        if (session.isEmpty() || !controller.agent().isBusy(session.toStdString())) return;
        controller.interrupt(session);
        QElapsedTimer elapsed;
        elapsed.start();
        while (controller.agent().isBusy(session.toStdString()) && elapsed.elapsed() < 5000)
            QTest::qWait(10);
    }
};

} // namespace

class DesktopComputerAgentIntegrationTest final : public QObject {
    Q_OBJECT
public:
    bool nativeSkipped = false;

private:
    void skipNative(const char* reason) {
        nativeSkipped = true;
        QSKIP(reason);
    }
    void failOrSkipNativeReadiness(const MaiError& error) {
        // Missing capabilities and foreground readiness can skip before input.
        // Unexpected identity, protocol or I/O failures must stay visible.
        if (error.code() == MaiErrorCode::Busy || error.code() == MaiErrorCode::NotConfigured ||
            error.code() == MaiErrorCode::NotSupported) return skipNative(error.message().c_str());
        QFAIL(error.message().c_str());
    }

private slots:
    void backendSessionsKeepCreationSeparateFromDispatch();
    void chinesePromptTraversesRealAgentAndReadsBackEditor();
    void displayPromptTraversesRealAgentAndReceivesFreshImages();
    void ordinaryDisplayInputRetainsFreshnessAndNativeBounds();
    void nativePromptTraversesRealAgentAndReadsBackOwnedProcess();
};

void DesktopComputerAgentIntegrationTest::backendSessionsKeepCreationSeparateFromDispatch() {
    auto backend = std::make_shared<FakeDisplayBackend>();
    auto scoped = std::make_shared<ScopedNativeBackend>(backend, DesktopNativeWindow{}, QString{});
    scoped->inputCapabilities();
    QCOMPARE(backend->sessionCreations, 0);
    QCOMPARE(scoped->sessionCreations.load(), 0);
    QCOMPARE(backend->inputs, 0);
    QVERIFY(!scoped->beganInput.load());
    const auto session = scoped->createInputSession();
    QVERIFY(session);
    QCOMPARE(backend->sessionCreations, 1);
    QCOMPARE(scoped->sessionCreations.load(), 1);
    QCOMPARE(scoped->inputs.load(), 0);
    QVERIFY(!scoped->beganInput.load());

    DesktopNativeInput move;
    move.kind = DesktopNativeInputKind::Move;
    move.desktopScope = true;
    move.display.id = 72;
    move.x = -1200.25;
    move.y = 359.5;
    QVERIFY(!session->input(move));
    QCOMPARE(backend->inputs, 1);
    QCOMPARE(scoped->inputs.load(), 1);
    QVERIFY(scoped->beganInput.load());
    QVERIFY(session->state().empty());
    QVERIFY(!session->validate());
    QVERIFY(!session->resetControls());
    QVERIFY(!session->releaseAll());
    QCOMPARE(session->feedback(42, 1).nextSequence, std::uint64_t(42));
    QCOMPARE(backend->inputs, 1);
    QCOMPARE(scoped->inputs.load(), 1);

    for (const auto kind : {DesktopNativeInputKind::KeyDown, DesktopNativeInputKind::KeyUp,
                            DesktopNativeInputKind::MouseDown, DesktopNativeInputKind::MouseUp}) {
        auto independent = move;
        independent.kind = kind;
        QCOMPARE(session->input(independent).code(), MaiErrorCode::NotSupported);
    }
    QCOMPARE(backend->inputs, 1);
    QCOMPARE(scoped->inputs.load(), 5); // Dispatch attempts include refused commands.
    QVERIFY(session->state().empty());
    DesktopInputEvent relative;
    relative.kind = DesktopInputEventKind::RelativeMove;
    relative.deltaX = 1;
    QCOMPARE(session->inputEvents({relative}, move, {}, {}).code(), MaiErrorCode::NotSupported);
    QCOMPARE(backend->inputs, 1);
    QCOMPARE(scoped->inputs.load(), 6);
    QCOMPARE(scoped->input(move).code(), MaiErrorCode::NotSupported);
    QCOMPARE(backend->inputs, 1);
    QCOMPARE(scoped->inputs.load(), 6);
    const auto failures = scoped->diagnostics()["failures"];
    QCOMPARE(failures.size(), std::size_t(6));
    QCOMPARE(failures[4]["operation"].get<std::string>(), std::string("inputEvents"));
    QCOMPARE(failures[5]["operation"].get<std::string>(), std::string("legacy_input"));
}

void DesktopComputerAgentIntegrationTest::chinesePromptTraversesRealAgentAndReadsBackEditor() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString prompt = QStringLiteral("在隔离编辑器输入中文，使用 Ctrl+A 替换草稿，清空后写入最终内容并按 Enter，最后读回确认。");
    const QString expected = QStringLiteral("自动化验证：中文内容已替换。");
    auto state = std::make_shared<ScriptState>();
    QWidget scene;
    scene.setWindowTitle(QStringLiteral("MaiChat creation center computer integration fixture"));
    auto* layout = new QHBoxLayout(&scene);
    auto* editorWindow = new QGroupBox(QStringLiteral("隔离编辑器 · 进程内测试后端"), &scene);
    auto* editorLayout = new QVBoxLayout(editorWindow);
    auto* editor = new QLineEdit(editorWindow);
    editor->setAccessibleName(QStringLiteral("Isolated agent editor input"));
    auto* confirmed = new QLabel(QStringLiteral("等待 Enter 确认"), editorWindow);
    QObject::connect(editor, &QLineEdit::returnPressed, confirmed, [editor, confirmed] { confirmed->setText(editor->text()); });
    editorLayout->addWidget(editor);
    editorLayout->addWidget(confirmed);
    editorLayout->addStretch();
    scene.resize(1300, 800);
    auto backend = std::make_shared<EditorBackend>(scene, *editorWindow, *editor);
    AgentController controller(
        std::make_unique<ComputerScriptModel>(state, prompt.toUtf8().toStdString(), expected.toUtf8().toStdString()),
        workspace.filePath(QStringLiteral("computer-agent.sqlite")),
        [backend](MaiToolRegistry& tools) {
            registerDesktopComputerTools(tools, std::make_shared<DesktopComputerController>(backend));
        });
    QVERIFY(controller.setApprovalPolicy(MaiApprovalPolicy::Never));
    // Destroy the borrowed-controller panel before the controller, while the
    // fixture editor outlives the worker and its backend callbacks.
    auto panel = std::make_unique<ConversationSourceView>(&scene);
    layout->addWidget(panel.get(), 3);
    layout->addWidget(editorWindow, 2);
    const QString session = controller.createSession(workspace.path(), QStringLiteral("电脑操作中文验收"));
    QVERIFY(!session.isEmpty());
    // Script completion precedes the Core's final commit and queued GUI idle
    // event. Observe the actual session completion acknowledgement before
    // asserting the persisted final reply and conversation projection.
    QSignalSpy finishedTurns(&controller, &AgentController::turnFinished);
    QVERIFY(finishedTurns.isValid());
    const auto finishedThisSession = [&] {
        for (const auto& signal : finishedTurns)
            if (!signal.empty() && signal.front().toString() == session) return true;
        return false;
    };
    StopAgentOnExit stop{controller, session};
    bindMaiAgentConversation(*panel, controller, "fixture", session.toStdString());
    scene.show();
    QVERIFY(QTest::qWaitForWindowExposed(&scene));
    auto* promptEditor = panel->findChild<QTextEdit*>(QStringLiteral("conversationSourceComposer"));
    auto* send = panel->findChild<QPushButton*>(QStringLiteral("conversationSourceSend"));
    QVERIFY(promptEditor && send);
    promptEditor->setPlainText(prompt);
    QVERIFY(saveEvidence(scene, QStringLiteral("computer-agent-chinese-user-input")));
    QTRY_VERIFY(send->isEnabled());
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(state->started.load(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(state->done.load() || state->failed.load(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(finishedThisSession(), 5000);
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        const QString directory = evidenceDirectory();
        if (!directory.isEmpty()) {
            Json transcript{{"prompt", prompt.toUtf8().toStdString()},
                            {"expected_text", expected.toUtf8().toStdString()},
                            {"backend", "in_process_editor_no_native_injection"},
                            {"error", state->error},
                            {"calls", state->calls}, {"results", state->results}};
            const QByteArray bytes = QByteArray::fromStdString(transcript.dump(2));
            QSaveFile file(QDir(directory).filePath(QStringLiteral("computer-agent-transcript.json")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), qint64(bytes.size()));
            QVERIFY(file.commit());
        }
        QVERIFY2(!state->failed.load(), state->error.c_str());
        QCOMPARE(state->calls.size(), std::size_t(17));
        QCOMPARE(state->results.size(), state->calls.size());
    }
    QVERIFY(state->declaredTool.load());
    QVERIFY(state->receivedChinesePrompt.load());
    QVERIFY(state->verified.load());
    QCOMPARE(editor->text(), expected);
    QCOMPARE(confirmed->text(), expected);
    QVERIFY(backend->sawSelectAll);
    QVERIFY(backend->sawEmptyReplacement);
    QCOMPARE(backend->inputCount, 7);
    QCOMPARE(backend->readCount, 9);
    QCOMPARE(backend->captureCount, 0);
    QVERIFY(backend->evidenceOk);
    QVERIFY(controller.agent().listPendingPermissions().empty());
    bool sawUser = false;
    bool sawFinal = false;
    int completedComputerTools = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString())) {
        if (message.role == MaiRole::User && QString::fromStdString(message.text()) == prompt) sawUser = true;
        if (message.role == MaiRole::Assistant && QString::fromStdString(message.text()).contains(QStringLiteral("已读回确认：") + expected))
            sawFinal = true;
        for (const auto& part : message.parts) {
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            if (tool && tool->tool == "computer" && tool->state == MaiToolState::Completed) ++completedComputerTools;
        }
    }
    QVERIFY(sawUser);
    QVERIFY(sawFinal);
    QCOMPARE(completedComputerTools, 17);
    auto* history = panel->findChild<MarkdownView*>();
    QVERIFY(history);
    QTRY_VERIFY_WITH_TIMEOUT(hasRenderedAnswer(*history, expected), 5000);
    QVERIFY(saveEvidence(scene, QStringLiteral("computer-agent-verified-editor-and-conversation")));
}

void DesktopComputerAgentIntegrationTest::displayPromptTraversesRealAgentAndReceivesFreshImages() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString prompt = QStringLiteral("观察隔离显示器，按 Meta 打开启动入口，输入草稿并移动指针，每步检查新画面。");
    auto state = std::make_shared<DisplayScriptState>();
    auto backend = std::make_shared<FakeDisplayBackend>(true);
    AgentController controller(
        std::make_unique<DisplayComputerScriptModel>(state, prompt.toUtf8().toStdString(),
                                                     workspace.path().toUtf8().toStdString()),
        workspace.filePath(QStringLiteral("display-computer-agent.sqlite")),
        [backend](MaiToolRegistry& tools) {
            registerDesktopComputerTools(tools, std::make_shared<DesktopComputerController>(backend));
        });
    QVERIFY(controller.setApprovalPolicy(MaiApprovalPolicy::Never));
    QVERIFY(controller.setDefaultModel(QStringLiteral("deepseek-flash")));
    QWidget scene;
    scene.setWindowTitle(QStringLiteral("MaiChat owned display Agent integration fixture"));
    scene.resize(1000, 700);
    auto* layout = new QVBoxLayout(&scene);
    auto panel = std::make_unique<ConversationSourceView>(&scene);
    layout->addWidget(panel.get());
    const QString session = controller.createSession(workspace.path(), QStringLiteral("整屏图像回灌契约"));
    QVERIFY(!session.isEmpty());
    StopAgentOnExit stop{controller, session};
    bindMaiAgentConversation(*panel, controller, "fixture", session.toStdString());
    scene.show();
    QVERIFY(QTest::qWaitForWindowExposed(&scene));
    auto* editor = panel->findChild<QTextEdit*>(QStringLiteral("conversationSourceComposer"));
    auto* send = panel->findChild<QPushButton*>(QStringLiteral("conversationSourceSend"));
    QVERIFY(editor && send);
    editor->setPlainText(prompt);
    QTRY_VERIFY(send->isEnabled());
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(state->started.load(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(state->done.load() || state->failed.load(), 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        const QString directory = evidenceDirectory();
        if (!directory.isEmpty()) {
            QVERIFY(QDir().mkpath(directory));
            const Json transcript{{"prompt", prompt.toUtf8().toStdString()},
                {"backend", "owned_synthetic_window_no_OS_capture_or_input"},
                {"model", "scripted_client_not_visual_model_acceptance"},
                {"error", state->error}, {"calls", state->calls}, {"results", state->results},
                {"observed_tokens", state->observedTokens}, {"image_paths", state->imagePaths},
                {"image_observations", state->imageObservations.load()}};
            QVERIFY(saveJsonEvidence(QDir(directory).filePath(QStringLiteral("display-computer-agent-transcript.json")),
                                     transcript));
        }
        QVERIFY2(!state->failed.load(), state->error.c_str());
        QCOMPARE(state->calls.size(), std::size_t(8));
        QCOMPARE(state->results.size(), std::size_t(8));
        QCOMPARE(state->observedTokens.size(), std::size_t(4));
        QCOMPARE(state->imagePaths.size(), std::size_t(4));
        for (std::size_t index = 1; index < state->observedTokens.size(); ++index) {
            QVERIFY(state->observedTokens[index] != state->observedTokens[index - 1]);
            QVERIFY(state->imagePaths[index] != state->imagePaths[index - 1]);
        }
    }
    QVERIFY(state->done.load());
    QVERIFY(state->declaredTool.load());
    QVERIFY(state->receivedChinesePrompt.load());
    QCOMPARE(state->imageObservations.load(), 4);
    QCOMPARE(backend->captures, 4);
    QCOMPARE(backend->freshBarrierCount, 0); // Frame barriers remain in the ordinary display slot.
    QCOMPARE(backend->inputs, 3);
    QVERIFY(backend->windowBoundaryCalls > 0);

    QVERIFY(backend->sawLauncherKey);
    QVERIFY(backend->sawMove);
    QCOMPARE(backend->typedText, std::string("Owned display fixture draft"));
    QVERIFY(controller.agent().listPendingPermissions().empty());
    int completedComputerTools = 0;
    int storedImages = 0;
    bool sawFinal = false;
    for (const auto& message : controller.agent().listMessages(session.toStdString())) {
        if (message.role == MaiRole::Assistant && message.text().find("Display fixture completed:") != std::string::npos)
            sawFinal = true;
        for (const auto& part : message.parts) {
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            if (tool && tool->tool == "computer" && tool->state == MaiToolState::Completed) ++completedComputerTools;
            const auto* image = std::get_if<MaiImagePart>(&part.body);
            if (image) {
                ++storedImages;
                QCOMPARE(image->mimeType, std::string("image/png"));
                QCOMPARE(QImage(QString::fromStdString(image->path)).size(), QSize(96, 54));
            }
        }
    }
    QCOMPARE(completedComputerTools, 8);
    QCOMPARE(storedImages, 4);
    QVERIFY(sawFinal);
    QVERIFY(saveEvidence(scene, QStringLiteral("display-computer-agent-completed-conversation")));
}

void DesktopComputerAgentIntegrationTest::ordinaryDisplayInputRetainsFreshnessAndNativeBounds() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    auto backend = std::make_shared<FakeDisplayBackend>();
    DesktopComputerController controller(backend);
    std::atomic<bool> canceled{false};
    const auto isCanceled = [&] { return canceled.load(); };
    const auto observed = controller.observeDisplay("ordinary-display", workspace.path().toUtf8().toStdString(), 72,
                                                    isCanceled);
    QVERIFY(observed);
    auto state = Json::parse(observed.value().json);
    QCOMPARE(state["bounds"]["x"].get<double>(), -1600.0);
    QCOMPARE(state["bounds"]["y"].get<double>(), -90.0);
    for (const char* name : {"key", "type", "move"}) {
        DesktopComputerAction action;
        action.action = name;
        action.desktopScope = true;
        action.displayId = 72;
        action.workspace = workspace.path().toUtf8().toStdString();
        action.snapshotId = state["snapshot_id"].get<std::string>();
        action.isCanceled = isCanceled;
        action.key = "Meta";
        action.text = "Owned display fixture draft";
        action.xRatio = 0.25;
        action.yRatio = 0.5;
        const auto sent = controller.perform("ordinary-display", action);
        QVERIFY(sent && sent.value().dispatched);
        const auto next = Json::parse(sent.value().observation.json);
        QVERIFY(next["snapshot_id"] != state["snapshot_id"]);
        QVERIFY(next["frame_sequence"].get<std::uint64_t>() > state["frame_sequence"].get<std::uint64_t>());
        QVERIFY(next["frame_received_at_ms"].get<std::int64_t>() > state["frame_received_at_ms"].get<std::int64_t>());
        state = next;
    }
    QCOMPARE(backend->captures, 4);
    QCOMPARE(backend->freshBarrierCount, 3);
    QCOMPARE(backend->inputs, 3);
    QCOMPARE(backend->windowBoundaryCalls, 0);
    QVERIFY(backend->sawCancellationCallback && backend->sawLauncherKey && backend->sawMove);
    QCOMPARE(backend->typedText, std::string("Owned display fixture draft"));
}

void DesktopComputerAgentIntegrationTest::nativePromptTraversesRealAgentAndReadsBackOwnedProcess() {
#if defined(Q_OS_WIN)
    if (QApplication::platformName() != QStringLiteral("windows"))
        return skipNative("Native creation-center integration requires a real Windows QPA session; no native input was sent.");
#endif
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    QString editorExecutable = QDir(QCoreApplication::applicationDirPath()).filePath(
        QStringLiteral("computer_native_integration_test"));
#if defined(Q_OS_WIN)
    editorExecutable += QStringLiteral(".exe");
#endif
    QVERIFY2(QFileInfo::exists(editorExecutable), "The separately hosted native editor target must be built beside this test.");
    QString directory = qEnvironmentVariable("MAICHAT_COMPUTER_NATIVE_EVIDENCE_DIR");
    if (directory.isEmpty()) directory = evidenceDirectory();
    const QString childImages = directory.isEmpty() ? QString() : QDir(directory).filePath(QStringLiteral("native-editor"));
    const QString panelImages = directory.isEmpty() ? QString() : QDir(directory).filePath(QStringLiteral("creation-center"));
    if (!directory.isEmpty()) {
        QVERIFY(QDir().mkpath(childImages));
        QVERIFY(QDir().mkpath(panelImages));
    }
    const QString title = QStringLiteral("MaiChat Creation Native 请单击此测试窗口 %1 %2")
        .arg(QCoreApplication::applicationPid()).arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QString statePath = workspace.filePath(QStringLiteral("owned-native-editor.json"));
    OwnedNativeEditor owned;
    owned.process.start(editorExecutable, {QStringLiteral("--editor"), title, statePath});
    QVERIFY2(owned.process.waitForStarted(5000), qPrintable(owned.process.errorString()));
    const std::uint64_t childPid = std::uint64_t(owned.process.processId());
    QVERIFY(childPid != 0 && childPid != std::uint64_t(QCoreApplication::applicationPid()));
    const auto stateBelongsToChild = [&](const Json& value) {
        return value.is_object() && value.value("ready", false) && value.value("pid", std::uint64_t(0)) == childPid &&
            value.value("title", std::string()) == title.toUtf8().toStdString();
    };
    QTRY_VERIFY_WITH_TIMEOUT(stateBelongsToChild(readOwnedEditorState(statePath)), 5000);
    auto production = makeDesktopComputerBackend();
    QVERIFY(production);
    DesktopNativeWindow target;
    MaiError discoveryError;
    const auto discoverChild = [&] {
        const auto listed = production->windows();
        if (!listed) {
            discoveryError = listed.error();
            return true;
        }
        int matches = 0;
        for (const auto& window : listed.value()) {
            if (window.processId == childPid && window.title == title.toUtf8().toStdString()) {
                target = window;
                ++matches;
            }
        }
        return matches == 1;
    };
    QTRY_VERIFY_WITH_TIMEOUT(discoverChild(), 5000);
    if (discoveryError) return failOrSkipNativeReadiness(discoveryError);
    QVERIFY(target.id != 0 && target.processId == childPid);
    auto backend = std::make_shared<ScopedNativeBackend>(production, target, childImages);
    const QString prompt = QStringLiteral("操作我打开的独立编辑器：输入中文，用全选快捷键替换草稿，清空后写入最终中文，按 Enter 并读回确认。");
    const QString expected = QStringLiteral("创作中心原生链路：中文输入与替换已读回。");
    const std::string expectedText = expected.toUtf8().toStdString();
    const auto confirmChild = [=] {
        QElapsedTimer elapsed;
        elapsed.start();
        do {
            const Json child = readOwnedEditorState(statePath);
            if (child.is_object() && child.value("pid", std::uint64_t(0)) == childPid &&
                child.value("title", std::string()) == target.title && child.value("text", std::string()) == expectedText &&
                child.value("confirmed_text", std::string()) == expectedText && child.value("enter_count", 0) == 1) return true;
            QThread::msleep(10);
        } while (elapsed.elapsed() < 2000);
        return false;
    };
    auto script = std::make_shared<ScriptState>();
#if defined(Q_OS_MACOS)
    const std::string defaultSelectAll = "Cmd+A";
#else
    const std::string defaultSelectAll = "Ctrl+A";
#endif
    AgentController controller(
        std::make_unique<ComputerScriptModel>(script, prompt.toUtf8().toStdString(), expectedText, target.title,
            "Native integration editor input", defaultSelectAll, true, confirmChild),
        workspace.filePath(QStringLiteral("native-creation-center.sqlite")),
        [backend](MaiToolRegistry& tools) {
            registerDesktopComputerTools(tools, std::make_shared<DesktopComputerController>(backend));
        });
    QVERIFY(controller.setApprovalPolicy(MaiApprovalPolicy::Never));
    ConversationSourceView panel;
    panel.setWindowTitle(QStringLiteral("创作中心 · 原生电脑操作测试"));
    panel.resize(1000, 800);
    const QString session = controller.createSession(workspace.path(), QStringLiteral("创作中心真实原生输入"));
    QVERIFY(!session.isEmpty());
    // These captures must outlive StopAgentOnExit because it pumps queued UI
    // events while a failed/early assertion stops the worker.
    bool evidenceOk = true;
    int capturedUiInput = 0;
    StopAgentOnExit stop{controller, session};
    bindMaiAgentConversation(panel, controller, "fixture", session.toStdString());
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
#if defined(Q_OS_WIN)
    // Showing the parent panel can take focus from the verified child. Make
    // one ordinary activation request for that owned PID/HWND; the readiness
    // loop below still requires actual foreground and released controls.
    const auto activated = backend->activateForInput(target);
    if (activated) return failOrSkipNativeReadiness(activated);
#endif
    const QString readyPath = QDir(directory.isEmpty() ? workspace.path() : directory)
        .filePath(QStringLiteral("creation-native-ready.json"));
    const auto foregroundReady = waitForOwnedNativeForeground(*backend, target, owned.process, readyPath);
    if (!foregroundReady) return failOrSkipNativeReadiness(foregroundReady.error());
    if (!foregroundReady.value()) {
        QVERIFY(!backend->beganInput.load());
        return skipNative(
            "Owned native editor is not the actual foreground with all keyboard/mouse input released for 200 ms; no "
            "native input was sent.");
    }
    // Capture is separate native fixture evidence. It is never returned by the
    // metadata/UIA-only model tool or attached to the real conversation.
    // Read-only preflight checks capture, UIA and secure-input permissions before
    // the real conversation is allowed to dispatch input.
    MaiScreenshot preflightCapture;
    const MaiError captured = backend->capture(target, preflightCapture);
    if (captured) return failOrSkipNativeReadiness(captured);
    QVERIFY(!preflightCapture.pngBytes.empty());
    const auto elements = backend->elements(target);
    if (!elements) return failOrSkipNativeReadiness(elements.error());
    int namedInputs = 0;
    for (const auto& element : elements.value())
        if (element.label == "Native integration editor input") ++namedInputs;
    QCOMPARE(namedInputs, 1);
    const auto secure = backend->secureInput();
    if (!secure) return failOrSkipNativeReadiness(secure.error());
    if (secure.value()) return skipNative("The focused input is secure; no native input was sent.");
    const auto initialText = backend->focusedText(target);
    if (!initialText) return failOrSkipNativeReadiness(initialText.error());
    const auto stillFocused = backend->isFocused(target);
    if (!stillFocused) return failOrSkipNativeReadiness(stillFocused.error());
    if (!stillFocused.value()) return skipNative("Owned editor lost actual foreground during read-only preflight; no native input was sent.");
    QVERIFY(!backend->beganInput.load());

    auto* promptEditor = panel.findChild<QTextEdit*>(QStringLiteral("conversationSourceComposer"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("conversationSourceSend"));
    QVERIFY(promptEditor && send);
    QObject::connect(&controller, &AgentController::toolPartChanged, &panel,
        [&](const QString& owner, const QString&, const QString&) {
            const int count = backend->inputs.load();
            if (owner != session || count <= capturedUiInput || panelImages.isEmpty()) return;
            capturedUiInput = count;
            evidenceOk = evidenceOk && panel.grab().save(QDir(panelImages).filePath(
                QStringLiteral("native-tool-input-%1.png").arg(count, 2, 10, QLatin1Char('0'))));
        });
    promptEditor->setPlainText(prompt);
    if (!panelImages.isEmpty()) QVERIFY(panel.grab().save(QDir(panelImages).filePath(QStringLiteral("chinese-user-input.png"))));
    // This local widget click submits the actual composer without activating
    // the parent window or changing the already verified OS foreground.
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(script->started.load(), 5000);
    QElapsedTimer completion;
    completion.start();
    while (!script->done.load() && !script->failed.load() && completion.elapsed() < 60000) QTest::qWait(20);
    const bool finished = script->done.load() || script->failed.load();
    if (!finished) controller.interrupt(session);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 5000);
    const Json child = readOwnedEditorState(statePath);
    std::string scriptError;
    std::size_t calls = 0;
    std::size_t results = 0;
    {
        std::lock_guard<std::mutex> lock(script->mutex);
        scriptError = script->error;
        calls = script->calls.size();
        results = script->results.size();
        if (!directory.isEmpty()) {
            const Json transcript{{"prompt", prompt.toUtf8().toStdString()}, {"expected_text", expectedText},
                                  {"backend", backend->diagnostics()}, {"script_error", scriptError},
                                  {"calls", script->calls}, {"results", script->results}, {"owned_editor_state", child}};
            QVERIFY(saveJsonEvidence(QDir(directory).filePath(QStringLiteral("native-creation-transcript.json")), transcript));
        }
    }
    if (!panelImages.isEmpty()) QVERIFY(panel.grab().save(QDir(panelImages).filePath(QStringLiteral("native-conversation-result.png"))));
    QVERIFY2(finished, "Native creation-center Agent workflow timed out; partial native screenshots and tool transcript were preserved.");
    if (script->failed.load()) {
        // Readiness may skip before input begins. Once a native operation was
        // attempted, a partial workflow must fail visibly rather than skip.
        if (backend->lostForeground.load() && !backend->beganInput.load()) {
            qWarning("Native workflow stopped after actual foreground changed: %s", scriptError.c_str());
            return skipNative("The owned editor lost actual foreground before native input began; tool/error evidence was preserved.");
        }
        QFAIL(scriptError.c_str());
    }
    QVERIFY(script->done.load());
    QVERIFY(script->verified.load());
    QVERIFY(script->receivedChinesePrompt.load());
    QVERIFY(script->declaredTool.load());
    QCOMPARE(calls, std::size_t(17));
    QCOMPARE(results, calls);
    QCOMPARE(backend->inputs.load(), 7);
    QCOMPARE(backend->captures.load(), 1);  // Only the explicit preflight capture.
    QVERIFY(backend->reads.load() >= 10);   // Native preflight plus nine accessibility readbacks.
    QVERIFY(stateBelongsToChild(child));
    QCOMPARE(child.value("text", std::string()), expectedText);
    QCOMPARE(child.value("confirmed_text", std::string()), expectedText);
    QCOMPARE(child.value("enter_count", 0), 1);
    QVERIFY(confirmChild());
    QVERIFY(evidenceOk);
    bool sawUser = false;
    bool sawFinal = false;
    int completedTools = 0;
    for (const auto& message : controller.agent().listMessages(session.toStdString())) {
        if (message.role == MaiRole::User && QString::fromStdString(message.text()) == prompt) sawUser = true;
        if (message.role == MaiRole::Assistant && QString::fromStdString(message.text()).contains(QStringLiteral("已读回确认：") + expected)) sawFinal = true;
        for (const auto& part : message.parts) {
            const auto* tool = std::get_if<MaiToolPart>(&part.body);
            if (tool && tool->tool == "computer" && tool->state == MaiToolState::Completed) ++completedTools;
        }
    }
    QVERIFY(sawUser);
    QVERIFY(sawFinal);
    QCOMPARE(completedTools, 17);
    QVERIFY(controller.agent().listPendingPermissions().empty());
    auto* history = panel.findChild<MarkdownView*>();
    QVERIFY(history);
    QTRY_VERIFY_WITH_TIMEOUT(hasRenderedAnswer(*history, expected), 5000);
    MaiScreenshot completedCapture;
    QVERIFY(!backend->capture(target, completedCapture));
    if (!panelImages.isEmpty()) QVERIFY(panel.grab().save(QDir(panelImages).filePath(QStringLiteral("native-verified-final.png"))));
}

int main(int argc, char** argv) {
    // Keep Qt's QTEST_MAIN widget setup while exposing native QSKIP as a
    // process status: Windows GUI targets may have no capturable stdout.
    TESTLIB_SELFCOVERAGE_START("DesktopComputerAgentIntegrationTest")
    QT_PREPEND_NAMESPACE(QTest::Internal::callInitMain)<DesktopComputerAgentIntegrationTest>();
    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    DesktopComputerAgentIntegrationTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    const int result = QTest::qExec(&test, argc, argv);
    return result == 0 && test.nativeSkipped ? 77 : result;
}
#include "DesktopComputerAgentIntegrationTest.moc"
