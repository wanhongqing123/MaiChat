// No SDK is linked. Recreate the inbox from serialized state after each
// delivery and verify ordering separately from the transport acknowledgements.
#include "MaiStudioConversation.h"
#include "MaiSessionEvents.h"
#include "MaiConversationWire.h"
#include "json.hpp"
#include <cassert>
#include <memory>
using Json = nlohmann::json;

int main() {
    // Use the same event identity as the Electron producers, while the
    // native room retains ownership of its original parts and cursors.
    const Json row = {{"id","step"},{"role","assistant"},{"turnId","turn"},
                      {"parts",Json::array({{{"id","call"},{"kind","tool"},{"state","declined"}}})}};
    const Json original = {{"session_id","room"},{"messages",Json::array({row})},{"busy",true},{"turnId","turn"}};
    const auto wire = Json::parse(MaiConversation::sessionEvents("publish",original.dump()));
    const auto event = MaiConversation::readRemoteHeader(wire.at("messages")[0].at("conversation"));
    assert(event && event->kind=="tool" && event->id=="step" && event->turnId=="turn" &&
           event->state=="declined" && event->sessionId=="room");
    assert(wire.at("messages")[0]["parts"]==row.at("parts"));
    const auto activity = MaiConversation::readRemoteHeader(wire.at("conversation"));
    assert(activity && activity->kind=="activity" && activity->state=="running");
    auto terminal = original;
    terminal["busy"]=false;
    terminal["outcome"]={{"state","canceled"},{"id","turn"}};
    const auto ended=Json::parse(MaiConversation::sessionEvents("publish",terminal.dump()));
    assert(ended.at("conversation").at("state")=="idle" && ended.at("outcome").at("state")=="canceled");
    assert(MaiConversation::sessionEvents("history",original.dump())==original.dump());
    Json rows = Json::array();
    int unread = 0;
    const auto receive = [&](const Json& frame) {
        std::unique_ptr<char, decltype(&mai_studio_merge_free)> raw(
            mai_studio_merge("workstation", "room", "input", rows.dump().c_str(), frame.dump().c_str()),
            mai_studio_merge_free);
        if (!raw) return false;
        const auto result = Json::parse(raw.get());
        if (result.at("completed") != "") ++unread;
        rows = result.at("entries");
        return true;
    };
    // Externally authored fixture. The message's seq survives fragmentation.
    const auto last = Json::parse(R"({"messageVersion":1,"sessionId":"room","turnId":"input","id":"answer",
        "role":"assistant","seq":3,"created":0,"completed":0,"active":false,
        "fragment":{"index":2,"count":2},"parts":[{"id":"answer","kind":"text","created":0,"text":"two"}]})");
    assert(receive(last) && receive(last) && unread == 0);
    auto bad = last;
    bad["parts"][0]["text"] = "conflict";
    assert(!receive(bad));
    bad = last;
    bad["fragment"]["count"] = 257;
    assert(!receive(bad));
    auto first = last;
    first["fragment"]["index"] = 1;
    first["parts"][0]["text"] = "one\n";
    assert(receive(first) && receive(first) && unread == 1);
    auto tool = Json::parse(R"({"messageVersion":1,"sessionId":"room","turnId":"input","id":"command",
        "role":"assistant","seq":2,"created":0,"completed":0,"active":false,
        "parts":[{"id":"command","kind":"tool","created":0,"tool":"commandExecution","state":"declined"}]})");
    for (const auto& patch : {Json{{"turnId","another"}},Json{{"sessionId","another"}},Json{{"active",true}},
                              Json{{"messageVersion",2}},Json{{"seq",3}},Json{{"action","allow"}}}) {
        auto invalid = tool;
        invalid.update(patch);
        assert(!receive(invalid));
    }
    auto injected = tool;
    injected["parts"][0]["output"] = "private";
    assert(!receive(injected));
    assert(receive(tool) && receive(tool) && unread == 2);
    MaiConversationMessage intro;
    intro.id = "intro";
    intro.turnId = "input";
    intro.parts.push_back({"intro",MaiConversationPartKind::Text,"first"});
    assert(receive(Json::parse(MaiConversation::EncodeConversation("room",{intro,false,1}))));
    assert(unread==3 && rows.size()==3 && rows[0]["text"]=="first" && rows[2]["text"]=="one\ntwo");
    const auto card = Json::parse(rows[1]["toolCard"].get<std::string>());
    assert(card["phase"]=="declined" && card["output"]=="" && !card["failed"].get<bool>());
    assert(!receive({{"state","commentary"},{"itemId","old"},{"text","obsolete"}}));
    const std::string commandId(64,'a');
    auto summary=card;
    summary["itemId"]=summary["item"]["id"]=commandId;
    Json detail={{"ok",true},{"device","mac"},{"grant","generation"},{"session","room"},
        {"turn","input"},{"item",commandId},{"command","echo synthetic"},{"output","synthetic\n"},
        {"truncated",false},{"unrelated","omit"}};
    const auto merge=[&](const Json& value) {
        auto* raw=mai_studio_command_card(summary.dump().c_str(),"mac","generation","room",
                                         "input",commandId.c_str(),value.dump().c_str());
        if (!raw) return Json();
        auto result=Json::parse(raw);mai_studio_merge_free(raw);return result;
    };
    auto stored=merge(detail);
    assert(stored["item"]["command"]=="echo synthetic" && stored["output"]=="synthetic\n");
    assert(!stored.contains("unrelated") && stored["cardKey"]==card["cardKey"]);
    for (const char* key:{"device","grant","session","turn","item","truncated","ok"}) {
        auto invalid=detail;invalid[key]="different";assert(merge(invalid).is_null());
    }
    detail["truncated"]=true;assert(merge(detail)["outputTruncated"]==true);
    const std::string desktop="desktop-12345678-1234-4abc-8def-123456789abc";
    Json file={{"path","App/Login.swift"},{"action","update"},{"additions",3},{"deletions",1}};
    // A file send stays on the attachment route, even with an assistant
    // role, a tool-shaped ID and the same filename as the edit.
    for (const char* name:{"Existing.swift","Login.swift","remote-im-diff-archive.html"}) {
        auto send=tool;
        send["id"]=commandId;
        send["seq"]=4;
        send["parts"][0]={{"id",commandId},{"kind","file"},{"created",0},{"remotePartId",name}};
        const auto attachment=MaiConversation::DecodeConversation("room",send.dump());
        assert(attachment && !attachment->message.parts.front().file && !receive(send));
        send["parts"][0]["file"]=file;
        assert(!MaiConversation::DecodeConversation("room",send.dump()));
    }
    auto pretend=tool;
    pretend["id"]=pretend["parts"][0]["id"]=commandId;
    pretend["seq"]=4;
    pretend["parts"][0]["tool"]="sendFile";
    pretend["parts"][0]["file"]=file;
    assert(!receive(pretend) && rows.size()==3 && unread==3);
    tool["id"]=tool["parts"][0]["id"]=commandId;
    tool["parts"][0]["tool"]="fileChange";
    tool["parts"][0]["file"]=file;
    for (const std::string& turn:{std::string("input"),desktop}) {
        tool["turnId"]=turn;
        for (const char* state:{"completed","error","declined","canceled"}) {
            tool["parts"][0]["state"]=state;
            std::unique_ptr<char,decltype(&mai_studio_merge_free)> raw(
                mai_studio_merge("workstation","room",turn.c_str(),"[]",tool.dump().c_str()),mai_studio_merge_free);
            assert(raw);
            const auto entry=Json::parse(raw.get()).at("entries")[0];
            const auto fc=Json::parse(entry["toolCard"].get<std::string>());
            assert(fc["item"]["file"]==file && !fc["item"].contains("content"));
            assert(fc["phase"]==(std::string(state)=="error"?"failed":state));
            const auto attach=[&](Json d) {
                std::unique_ptr<char,decltype(&mai_studio_merge_free)> enriched(
                    mai_studio_command_card(fc.dump().c_str(),"mac","generation","room",turn.c_str(),
                                            commandId.c_str(),d.dump().c_str()),mai_studio_merge_free);
                return enriched?Json::parse(enriched.get()):Json();
            };
            Json reply={{"ok",true},{"device","mac"},{"grant","generation"},{"session","room"},{"turn",turn},
                {"item",commandId},{"content","@@ -1 +1 @@\n-old\n+new"},{"truncated",true}};
            auto result=attach(reply);
            assert(result["item"]["content"]==reply["content"] && result["item"]["truncated"]==true);
            assert(result["phase"]==fc["phase"] && result["cardKey"]==fc["cardKey"]);
            for (const char* key:{"device","grant","session","turn","item","content","truncated","ok"}) {
                auto invalid=reply;invalid[key]=nullptr;assert(attach(invalid).is_null());
            }
            reply["command"]="not a command";assert(attach(reply).is_null());
            if (turn=="input") { summary=fc;assert(merge(detail).is_null()); }
        }
    }
}
