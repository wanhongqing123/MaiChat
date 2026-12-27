// Different native item shapes must produce the same public steps.
#include "MaiAgentConversationProjection.h"
#include "MaiCodexConversationProjection.h"
#include "MaiConversationWire.h"
#include "MaiMessage.h"
#include "json.hpp"
#include <iostream>

using Json = nlohmann::json;
using State = MaiConversationToolState;
#define CHECK(condition) do { if (!(condition)) { std::cerr << "failed line " << __LINE__ << "\n"; return 1; } } while (false)

int main() {
    const MaiConversationScope scope{{"codex","owner","room"},1};
    auto events = [&](const Json& item, const char* type) {
        Json msg = {{"type",type},{"turn_id","turn"},{"item",item},{"started_at_ms",1}};
        Json frame = {{"thread_id","room"},{"sequence",1},{"kind","core_event"},{"payload",{{"msg",msg}}}};
        return maiProjectCodexConversationEvent(scope,frame.dump());
    };
    MaiMessage original;
    original.id = "row";
    original.role = MaiRole::Assistant;
    original.turnId = "turn";
    original.parts.push_back({"intro",MaiTextPart{"progress"},1});
    MaiToolPart rejected;
    rejected.state = MaiToolState::Canceled;
    rejected.tool = "exec_command";
    rejected.execution.emplace().permissionDeclined = true;
    original.parts.push_back({"cmd",rejected,1});
    original.parts.push_back({"update",MaiTextPart{"checking"},1});
    MaiToolPart exited;
    exited.tool = "exec_command";
    exited.state = MaiToolState::Completed;
    exited.execution.emplace().exitCode = 7;
    original.parts.push_back({"cmd2",exited,1});
    original.parts.push_back({"answer",MaiTextPart{"done"},1});
    original.parts.push_back({"draft",MaiTextPart{"uncommitted"},1,true});
    const auto own = maiProjectAgentConversationMessage(original);
    const auto bytes = MaiConversation::EncodeConversation("room",{own});
    CHECK(!bytes.empty() && bytes.find("uncommitted")==std::string::npos);
    const auto parts = Json::parse(bytes).at("parts");
    CHECK(parts.size()==5);
    CHECK(parts[1]["state"]=="declined");
    CHECK(parts[3]["state"]=="error" && parts[3]["exitCode"]==7);
    for (int i=0;i<5;++i) {
        Json item = {{"id",parts[i]["id"]},{"type",i%2?"CommandExecution":"AgentMessage"}};
        if (i%2) {
            item["status"] = i==1?"declined":"completed";
            if (i==3) item["exit_code"] = 7;
        } else {
            item["phase"] = i==4?"final_answer":i==2?"partial_answer":"commentary";
            item["content"] = Json::array({{{"type","Text"},{"text",parts[i]["text"]}}});
        }
        const auto result = events(item,"item_completed");
        CHECK(result.size()==1);
        const auto& row = std::get<MaiConversationMessage>(result[0].body);
        CHECK(row.turnId==original.turnId);
        const auto wire = Json::parse(MaiConversation::EncodeConversation("room",{row}));
        CHECK(wire["parts"][0]==parts[i]);
    }
    const Json command = {{"type","CommandExecution"},{"id","tool"}};
    for (const auto* status : {"interrupted","canceled","cancelled","declined"}) {
        auto item = command;
        item["status"]=status;
        const auto result = events(item,"item_completed");
        CHECK(result.size()==1 && std::get<MaiConversationMessage>(result[0].body).parts[0].toolState==(std::string(status)=="declined"?State::Declined:State::Canceled));
    }
    return 0;
}
