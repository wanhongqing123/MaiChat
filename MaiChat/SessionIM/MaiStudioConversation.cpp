// Display assembly is owned by the application. The IM transport does not
// parse Agent events, order steps, or grant permission to execute anything.
#include "MaiStudioConversation.h"
#include "../Conversation/MaiConversationWire.h"
#include <algorithm>
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <cstring>


const char* mai_studio_joined_receipt(void) {
    return "已合并到本轮处理";
}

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
    const auto phase = failed ? "failed" : canceled ? "canceled" :
        p.toolState == MaiConversationToolState::Declined ? "declined" :
        p.toolState == MaiConversationToolState::Completed ? "completed" : "unknown";
    J item = {{"id",p.id},{"type",p.toolName},{"tool",p.toolName},{"status",phase}};
    if (p.file) {
        const auto& file=*p.file;
        item["file"]={{"path",file.path},{"action",file.action},
                      {"additions",file.additions},{"deletions",file.deletions}};
        if (file.oldPath) item["file"]["oldPath"]=*file.oldPath;
    }
    if (p.durationMillis) item["durationMs"] = *p.durationMillis;
    if (p.exitCode) item["exitCode"] = *p.exitCode;
    return J{{"schema","multi-ai-code-tool-card"},{"version",1},{"scopeKey",scope},
             {"cardKey","tool-card:"+J::array({scope,peer,session,session,m.turnId,p.id}).dump()},{"peerId",peer},
             {"sourceSessionId",session},{"threadId",session},{"turnId",m.turnId},
             {"itemId",p.id},{"toolType",p.toolName},{"title",p.toolName},{"phase",phase},
             {"output",""},{"running",false},{"completed",true},{"failed",failed},
             {"incomplete",false},{"sequence",snapshot.seq},{"item",std::move(item)}}.dump();
}

// Desktop history has no phone input. Only an already published FC1 tool
// may use its desktop UUID as the detail turn; commands stay input-bound.
static bool desktopTurn(const std::string& id) {
    if (id.size()!=44 || id.compare(0,8,"desktop-")!=0) return false;
    for (std::size_t i=8;i<id.size();++i) {
        const bool dash=i==16 || i==21 || i==26 || i==31;
        if (dash ? id[i]!='-' : !std::strchr("0123456789abcdef",id[i])) return false;
    }
    return true;
}
} // namespace

extern "C" char* mai_studio_merge(const char* peer, const char* session, const char* input,
                                  const char* saved, const char* event) {
    if (!peer || !*peer || !session || !input || !*input || !saved || !event ||
        std::strlen(event)>8000 || std::strlen(saved)>8*1024*1024) return nullptr;
    try {
        auto step = MaiConversation::DecodeConversation(session,event);
        if (!step || !step->seq || step->seq > 1000000 || step->active || step->message.turnId != input ||
            step->message.role != MaiConversationRole::Assistant || step->message.quote ||
            step->message.parts.size() != 1) return nullptr;
        const auto& p = step->message.parts.front();
        const auto& id = step->message.id;
        if (p.id != id || id.size() > 96) return nullptr;
        if (step->message.turnId.rfind("desktop-",0)==0 &&
            (!p.file || !desktopTurn(step->message.turnId))) return nullptr;
        std::string card;
        if (p.kind == MaiConversationPartKind::Tool) {
            using State = MaiConversationToolState;
            if (id.rfind("final-",0)==0 || p.toolState == State::Pending || p.toolState == State::Running)
                return nullptr;
            card = studioCard(peer,session,*step);
        } else if (p.kind != MaiConversationPartKind::Text || p.text.empty()) return nullptr;
        auto rows = J::parse(saved);
        if (!rows.is_array()) return nullptr;
        const unsigned total = step->fragmentCount ? step->fragmentCount : 1;
        const unsigned index = step->fragmentIndex ? step->fragmentIndex - 1 : 0;
        auto found = rows.end();
        for (auto it=rows.begin(); it!=rows.end(); ++it) {
            if (it->at("itemId")==id) found=it;
            else if (it->at("seq")==step->seq) return nullptr;
        }
        // All fragments and their stable index live under the already
        // authenticated input. Persist intermediate state before ACK.
        if (found==rows.end()) {
            if (rows.size()>=512) return nullptr;
            J pieces = J::array();
            for (unsigned i=0; i<total; ++i) pieces.push_back(nullptr);
            rows.push_back({{"itemId",id},{"seq",step->seq},{"pieces",std::move(pieces)}});
            found=rows.end()-1;
        }
        auto& row = *found;
        if (row.at("seq")!=step->seq) return nullptr;
        const auto& body = card.empty() ? p.text : p.toolName;
        bool complete = false;
        if (row.contains("text")) {
            if (row.value("toolCard","")!=card || (total==1 && row.at("text")!=body)) return nullptr;
        } else {
            auto& pieces = row.at("pieces");
            if (!pieces.is_array() || pieces.size()!=total) return nullptr;
            auto& slot = pieces.at(index);
            if (!slot.is_null() && slot!=body) return nullptr;
            slot = body;
            if (std::all_of(pieces.begin(),pieces.end(),[](const J& value){ return value.is_string(); })) {
                std::string text;
                for (const auto& piece : pieces) text += piece.get_ref<const std::string&>();
                if (text.find_first_not_of(" \r\n\t")==std::string::npos) return nullptr;
                row.erase("pieces");
                row["text"]=std::move(text);
                if (!card.empty()) row["toolCard"]=card;
                complete=true;
            }
        }
        std::stable_sort(rows.begin(),rows.end(),[](const J& a,const J& b) {
            return a.at("seq") < b.at("seq");
        });
        const auto bytes = J{{"entries",std::move(rows)},{"completed",complete?id:""}}.dump();
        if (bytes.size()>8*1024*1024) return nullptr;
        auto* copy = new char[bytes.size()+1];
        std::memcpy(copy,bytes.c_str(),bytes.size()+1);
        return copy;
    } catch (...) { return nullptr; }
}

extern "C" char* mai_studio_command_card(const char* summary, const char* device, const char* grant,
                                         const char* session, const char* turn, const char* item,
                                         const char* reply) {
    if (!summary || !reply || !device || !*device || !grant || !*grant || !session || !*session ||
        !turn || !*turn || !item || std::strlen(item) != 64 || std::strlen(reply) > 1024*1024 ||
        std::strspn(item, "0123456789abcdef") != 64)
        return nullptr;
    try {
        auto card = J::parse(summary);
        const auto data = J::parse(reply);
        if (card.at("schema") != "multi-ai-code-tool-card" || card.at("version") != 1 ||
            card.at("sourceSessionId") != session || card.at("turnId") != turn || card.at("itemId") != item ||
            card.at("item").at("id") != item || card.at("completed") != true || data.at("ok") != true ||
            data.at("device") != device || data.at("grant") != grant || data.at("session") != session ||
            data.at("turn") != turn || data.at("item") != item || !data.at("truncated").is_boolean()) return nullptr;
        // Project only typed fields from the authenticated response, never
        // replace public metadata, the card identity or its terminal state.
        auto& record=card["item"];
        if (card.at("toolType")=="fileChange") {
            if (record.at("type")!="fileChange" || !record.at("file").is_object() ||
                (std::strncmp(turn,"desktop-",8)==0 && !desktopTurn(turn)) ||
                data.contains("command") || data.contains("output") || !data.at("content").is_string() ||
                data.at("content").get_ref<const std::string&>().find('\0')!=std::string::npos) return nullptr;
            record["content"]=data.at("content");
            record["truncated"]=data.at("truncated");
        } else {
            if (card.at("toolType")!="commandExecution" || std::strncmp(turn,"desktop-",8)==0 ||
                std::strlen(reply)>32768 || data.contains("content") || !data.at("command").is_string() ||
                !data.at("output").is_string()) return nullptr;
            const auto& command=data.at("command").get_ref<const std::string&>();
            if (command.find_first_not_of(" \t\r\n")==std::string::npos) return nullptr;
            record["command"]=command;
            card["output"]=data.at("output");
            card["truncated"]=card["outputTruncated"]=card["incomplete"]=data.at("truncated");
        }
        auto bytes = card.dump();
        auto* copy = new char[bytes.size()+1];
        std::memcpy(copy,bytes.c_str(),bytes.size()+1);
        return copy;
    } catch (...) { return nullptr; }
}

extern "C" void mai_studio_merge_free(char* value) { delete[] value; }
