#include "MaiAgentConversationProjection.h"

#include <type_traits>

#include "MaiMessage.h"
#include "MaiToolDetail.h"
#include "MaiConversationStep.h"

namespace {
MaiConversationPart projectTool(const std::string& name, MaiToolState nativeState, bool declined,
                                std::optional<int> exitCode) {
    // MaiAgent's persisted enum is independent of display/transport codes.
    const char* state = "unknown";
    switch (nativeState) {
        case MaiToolState::Pending: state = "pending"; break;
        case MaiToolState::Running: state = "running"; break;
        case MaiToolState::Completed: state = "completed"; break;
        case MaiToolState::Error: state = "error"; break;
        case MaiToolState::Canceled:
            state = declined ? "declined" : "canceled";
            break;
    }
    MaiConversationPart part;
    maiConversationSetTool(part, name, state, exitCode);
    return part;
}

}  // namespace

MaiConversationPart maiProjectAgentTool(const MaiToolPart& tool) {
    return projectTool(tool.tool, tool.state, tool.execution && tool.execution->permissionDeclined,
                       tool.execution ? tool.execution->exitCode : std::nullopt);
}

const char* maiAgentDetailState(const MaiToolDetailPage& page) {
    const auto projected = projectTool(page.tool, page.state, page.permissionDeclined, page.exitCode);
    return maiConversationToolStateName(projected.toolState);
}

MaiConversationMessage maiProjectAgentConversationMessage(const MaiMessage& message) {
    MaiConversationMessage result;
    result.id = message.id;
    result.turnId = message.turnId;
    result.role = message.role == MaiRole::User ? MaiConversationRole::User : MaiConversationRole::Assistant;
    result.direction =
        message.role == MaiRole::User ? MaiConversationDirection::Outgoing : MaiConversationDirection::Incoming;
    result.delivery = message.role == MaiRole::User ? MaiConversationDelivery::Sent : MaiConversationDelivery::Received;
    result.createdMillis = message.created;
    result.completedMillis = message.completed;
    result.imported = message.contextImportOrigin.has_value();
    for (const auto& source : message.parts) {
        // 原生响应边界没有可见正文，也不是一个真实工具/推理项。
        if (const auto* reasoning = std::get_if<MaiReasoningPart>(&source.body)) {
            if (source.created == 0 && reasoning->text.empty() && !reasoning->continuation) continue;
        }
        if (const auto* quote = std::get_if<MaiQuotePart>(&source.body)) {
            result.quote = MaiConversationQuote{quote->messageId, quote->preview};
            continue;
        }
        MaiConversationPart part;
        std::visit(
            [&](const auto& body) {
                using Body = std::decay_t<decltype(body)>;
                if constexpr (std::is_same_v<Body, MaiTextPart>) {
                    part.kind = MaiConversationPartKind::Text;
                    part.text = body.text;
                } else if constexpr (std::is_same_v<Body, MaiReasoningPart>) {
                    part.kind = MaiConversationPartKind::Reasoning;
                    part.text = body.text;
                } else if constexpr (std::is_same_v<Body, MaiToolPart>) {
                    part = maiProjectAgentTool(body);
                } else if constexpr (std::is_same_v<Body, MaiImagePart>) {
                    part.kind = MaiConversationPartKind::Image;
                    part.attachmentId = source.id;
                } else if constexpr (std::is_same_v<Body, MaiVideoPart>) {
                    part.kind = MaiConversationPartKind::Video;
                    part.attachmentId = source.id;
                } else {
                    static_assert(std::is_same_v<Body, MaiQuotePart>, "Unhandled source message part");
                }
            },
            source.body);
        part.id = source.id;
        part.createdMillis = source.created;
        part.modelDraft = source.modelDraft;
        result.parts.push_back(std::move(part));
    }
    return result;
}
