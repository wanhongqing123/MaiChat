// Host adapter only. Studio v1 still transports completed commentary in
// fragments. Never pass an Agent event, tool or execution handle to the SDK.
#include "MaiStudioConversation.h"
#include "../Conversation/MaiConversationWire.h"
#include "../MaiIM/MaiIMC.h"
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <cstring>
#include <memory>

namespace {
using J = nlohmann::json;
// The existing IM card renderer consumes a summary only. Identity comes from
// the authenticated room and original input, not a peer-supplied card key.
static std::string studioCard(const std::string& peer, const std::string& session,
                              const MaiConversation::ConversationSnapshot& snapshot) {
    const auto& m = snapshot.message;
    const auto& p = m.parts.front();
    const auto scope = J::array({"studio",peer,session}).dump();
    const bool failed = p.toolState == MaiConversationToolState::Failed;
    const bool canceled = p.toolState == MaiConversationToolState::Canceled;
    const auto phase = failed ? "failed" : canceled ? "canceled" : "completed";
    J item = {{"id",p.id},{"type",p.toolName},{"tool",p.toolName},{"status",phase}};
    if (p.durationMillis) item["durationMs"] = *p.durationMillis;
    if (p.exitCode) item["exitCode"] = *p.exitCode;
    return J{{"schema","multi-ai-code-tool-card"},{"version",1},{"scopeKey",scope},
             {"cardKey","tool-card:"+J::array({scope,peer,session,session,m.turnId,p.id}).dump()},{"peerId",peer},
             {"sourceSessionId",session},{"threadId",session},{"turnId",m.turnId},
             {"itemId",p.id},{"toolType",p.toolName},{"title",p.toolName},{"phase",phase},
             {"output",""},{"running",false},{"completed",true},{"failed",failed},
             {"incomplete",false},{"sequence",snapshot.seq},{"item",std::move(item)}}.dump();
}

} // namespace

extern "C" char* mai_studio_merge(const char* peer, const char* session, const char* input,
                                  const char* saved, const char* event) {
    if (!peer || !*peer || !session || !input || !*input || !saved || !event ||
        std::strlen(event)>8000 || std::strlen(saved)>8*1024*1024) return nullptr;
    try {
        auto e = J::parse(event);
        std::string card;
        if (e.contains("messageVersion")) {
            const auto step = MaiConversation::DecodeConversation(session,event);
            if (!step || !step->seq || step->seq>1000000 || step->active || step->message.turnId!=input ||
                step->message.role!=MaiConversationRole::Assistant || step->message.quote ||
                step->message.parts.size()!=1) return nullptr;
            const auto& p=step->message.parts.front();
            if (p.id!=step->message.id) return nullptr;
            if (p.kind==MaiConversationPartKind::Tool) {
                using State=MaiConversationToolState;
                if (p.id.rfind("final-",0)==0 || (p.toolState!=State::Completed &&
                    p.toolState!=State::Failed && p.toolState!=State::Canceled)) return nullptr;
                card=studioCard(peer,session,*step);
            } else if (p.kind!=MaiConversationPartKind::Text) return nullptr;
            e={{"state","commentary"},{"itemId",p.id},{"seq",step->seq},
               {"text",card.empty()?p.text:p.toolName}};
        }
        // A complete step is a one-piece transfer. The existing fragment
        // store owns ordering and deduplication across both carrier versions.
        std::unique_ptr<char,decltype(&maiim_free)> merged(
            maiim_studio_commentary(saved,e.dump().c_str()),maiim_free);
        if (!merged) return nullptr;
        auto result = J::parse(merged.get());
        const auto id = e.at("itemId").get<std::string>();
        for (auto& row : result.at("entries")) {
            if (row.at("itemId")!=id) continue;
            if (result.at("completed")==id) {
                if (!card.empty()) row["toolCard"]=card;
            } else if (row.value("toolCard","")!=card ||
                       (!e.contains("part") && row.at("text")!=e.at("text"))) return nullptr;
        }
        const auto bytes = result.dump();
        if (bytes.size()>8*1024*1024) return nullptr;
        auto* copy = new char[bytes.size()+1];
        std::memcpy(copy,bytes.c_str(),bytes.size()+1);
        return copy;
    } catch (...) { return nullptr; }
}

extern "C" void mai_studio_merge_free(char* value) { delete[] value; }
