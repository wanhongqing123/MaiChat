#pragma once
#include "MaiModelClient.h"
#include "MaiTool.h"
#include <atomic>
#include <memory>
#include <chrono>
#include <thread>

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
