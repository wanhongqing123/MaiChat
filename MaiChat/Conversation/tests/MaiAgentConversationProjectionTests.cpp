#include "MaiAgentConversationProjection.h"

#include <cstdio>

#include "MaiMessage.h"

int main() {
    MaiMessage source;
    source.id = "owned-message";
    source.turnId = "owned-turn";
    source.role = MaiRole::Assistant;
    source.created = 12;
    source.completed = 34;
    source.parts.push_back({"boundary", MaiReasoningPart{}});
    source.parts.push_back({"first", MaiTextPart{"owned first body"}});
    MaiToolPart tool;
    tool.tool = "mcp__owned__tool";
    tool.state = MaiToolState::Completed;
    tool.input = "owned private tool input";
    tool.output = "owned detail output";
    source.parts.push_back({"tool", tool});
    source.parts.push_back({"image", MaiImagePart{"owned-private-image-path", "image/png"}});
    source.parts.push_back({"quote", MaiQuotePart{"owned-original-message", "owned quote preview"}});
    source.parts.push_back({"last", MaiTextPart{"owned final body"}});
    const auto projected = maiProjectAgentConversationMessage(source);
    if (projected.id != source.id || projected.turnId != source.turnId || projected.parts.size() != 4) return 1;
    if (projected.parts[0].id != "first" || projected.parts[3].id != "last") return 2;
    if (projected.parts[1].id != "tool" || projected.parts[1].toolName != tool.tool ||
        projected.parts[1].toolState != MaiConversationToolState::Completed || !projected.parts[1].text.empty())
        return 3;
    if (projected.parts[2].attachmentId != "image" || !projected.parts[2].text.empty()) return 4;
    if (!projected.quote || projected.quote->messageId != "owned-original-message") return 5;
    if (projected.createdMillis != 12 || projected.completedMillis != 34) return 6;
    if (source.parts.size() != 6 || std::get<MaiToolPart>(source.parts[2].body).output != tool.output) return 7;
    std::puts("conversation actual-source projection controls passed");
    return 0;
}
