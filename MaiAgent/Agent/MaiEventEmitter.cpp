// 文件作用：构造和发布 Agent 执行过程中的事件。
// 主要实现：emitSession、emitMessage；对应公开接口中的状态和错误处理。
#include "MaiEventEmitter.h"

#include "MaiIdGenerator.h"

MaiEventEmitter::MaiEventEmitter(MaiEventBus& bus) : mBus(bus) {}

namespace {

// 所有事件共有的字段只在这一处填。加新事件类型时不会漏掉 id 或 time——漏了不会编译报错，
// 只会在界面上表现成某些更新莫名其妙丢了。
MaiEvent makeEvent(MaiEventType type, const std::string& sessionId) {
    MaiEvent event;
    event.id = MaiIdGenerator::newEventId();
    event.type = type;
    event.sessionId = sessionId;
    event.time = MaiTime::getCurrentTime();
    return event;
}

}  // namespace

void MaiEventEmitter::emitTurnOutcome(const std::string& sessionId, const std::string& turnId,
                                      const std::optional<MaiContextStatus>& context) {
    MaiEvent event = makeEvent(MaiEventType::TurnOutcomeUpdated, sessionId);
    event.turnId = turnId;
    event.messageId = turnId;
    event.contextStatus = context;
    mBus.publish(event);
}

void MaiEventEmitter::emitContextStatus(const std::string& sessionId, const std::string& turnId,
                                        const MaiContextStatus& status) {
    MaiEvent event = makeEvent(MaiEventType::ContextStatusUpdated, sessionId);
    event.turnId = turnId;
    event.contextStatus = status;
    mBus.publish(event);
}

void MaiEventEmitter::emitSession(MaiEventType type, const std::string& sessionId,
                                  const std::string& detail, const std::string& field) {
    MaiEvent event = makeEvent(type, sessionId);
    event.detail = detail;
    if (type == MaiEventType::SessionUpdated) event.field = field;
    mBus.publish(event);
}

void MaiEventEmitter::emitMessage(MaiEventType type, const std::string& sessionId,
                                  const std::string& messageId) {
    MaiEvent event = makeEvent(type, sessionId);
    event.messageId = messageId;
    mBus.publish(event);
}

void MaiEventEmitter::emitTurnStarted(const std::string& sessionId, const std::string& turnId) {
    MaiEvent event = makeEvent(MaiEventType::SessionStatus, sessionId);
    event.turnId = turnId;
    event.detail = "running";
    mBus.publish(event);
}

void MaiEventEmitter::emitTurnIdle(const std::string& sessionId, const std::string& turnId) {
    MaiEvent event = makeEvent(MaiEventType::SessionIdle, sessionId);
    event.turnId = turnId;
    mBus.publish(event);
}

void MaiEventEmitter::emitTurnPhase(const std::string& sessionId, const std::string& turnId,
                                    MaiTurnPhase phase) {
    MaiEvent event = makeEvent(MaiEventType::TurnPhaseChanged, sessionId);
    event.turnId = turnId;
    event.detail = maiTurnPhaseToString(phase);
    mBus.publish(event);
}

void MaiEventEmitter::emitModelRetry(const std::string& sessionId, const std::string& turnId,
                                     int retry, int limit, long delayMs, bool waitingForConnection) {
    MaiEvent event = makeEvent(MaiEventType::ModelRequestRetrying, sessionId);
    event.turnId = turnId;
    event.modelRetry = MaiModelRetryStatus{retry, limit, delayMs, waitingForConnection};
    event.detail = (limit == 0 ? "Reconnecting... waiting for network"
                               : "Reconnecting to model " + std::to_string(retry) + "/" +
                                     std::to_string(limit)) +
                   " (waiting " + std::to_string(delayMs) + " ms)";
    mBus.publish(event);
}

void MaiEventEmitter::emitTurnError(const std::string& sessionId, const std::string& turnId,
                                    const std::string& detail) {
    MaiEvent event = makeEvent(MaiEventType::SessionError, sessionId);
    event.turnId = turnId;
    event.detail = detail;
    mBus.publish(event);
}

void MaiEventEmitter::emitPart(MaiEventType type, const std::string& sessionId,
                               const std::string& messageId, const std::string& partId,
                               const std::string& turnId) {
    MaiEvent event = makeEvent(type, sessionId);
    event.messageId = messageId;
    event.partId = partId;
    event.turnId = turnId;
    mBus.publish(event);
}

void MaiEventEmitter::emitTextCommitted(const std::string& sessionId, const std::string& turnId,
                                        const std::string& messageId, const std::string& partId) {
    MaiEvent event = makeEvent(MaiEventType::MessageTextCommitted, sessionId);
    event.turnId = turnId;
    event.messageId = messageId;
    event.partId = partId;
    mBus.publish(event);
}

void MaiEventEmitter::emitSteeringApplied(const std::string& sessionId, const std::string& turnId,
                                          const std::string& messageId,
                                          const std::vector<std::string>& inputMessageIds) {
    MaiEvent event = makeEvent(MaiEventType::TurnSteeringApplied, sessionId);
    event.turnId = turnId;
    event.messageId = messageId;
    event.inputMessageIds = inputMessageIds;
    mBus.publish(event);
}

void MaiEventEmitter::emitDelta(const std::string& sessionId, const std::string& messageId,
                                const std::string& partId, const char* field,
                                std::string_view chunk) {
    MaiEvent event = makeEvent(MaiEventType::MessagePartDelta, sessionId);
    event.messageId = messageId;
    event.partId = partId;
    event.field = field;
    event.delta.assign(chunk);
    mBus.publish(event);
}

void MaiEventEmitter::emitPermissionAsked(const MaiPermissionRequest& request) {
    MaiEvent event = makeEvent(MaiEventType::PermissionAsked, request.sessionId);
    event.messageId = request.messageId;
    event.partId = request.partId;
    event.permissionId = request.id;
    mBus.publish(event);
}

void MaiEventEmitter::emitQuestion(const std::string& sessionId,
                                   const MaiQuestionRequest& request) {
    MaiEvent event = makeEvent(MaiEventType::QuestionAsked, sessionId);
    event.messageId = request.messageId;
    event.partId = request.partId;
    event.questionId = request.id;
    // 问题本身不塞进事件：它已经在 partId 指向的那个工具 part 的参数里了，
    // 重复一份就会有两个真相。
    mBus.publish(event);
}

void MaiEventEmitter::emitQuestionAnswered(const MaiQuestionRequest& request) {
    MaiEvent event = makeEvent(MaiEventType::QuestionAnswered, request.sessionId);
    event.messageId = request.messageId;
    event.partId = request.partId;
    event.questionId = request.id;
    mBus.publish(event);
}

void MaiEventEmitter::emitPermissionReplied(const MaiPermissionRequest& request,
                                            MaiPermissionDecision decision) {
    MaiEvent event = makeEvent(MaiEventType::PermissionReplied, request.sessionId);
    event.messageId = request.messageId;
    event.partId = request.partId;
    event.permissionId = request.id;
    event.detail = maiPermissionDecisionToString(decision);
    mBus.publish(event);
}
