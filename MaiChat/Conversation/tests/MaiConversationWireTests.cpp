// This executable links no transport, GUI, model runtime or account client.
#include "MaiConversationWire.h"
#include "../../../MaiAgent/third_party/nlohmann/json.hpp"
#include <fstream>
#include <iostream>

using namespace MaiConversation;
using J = nlohmann::json;
#define CHECK(x) do { if (!(x)) { std::cerr << "check failed at " << __LINE__ << "\n"; return 1; } } while(false)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    std::ifstream input(argv[1]);
    const J fixture = J::parse(input);
    const auto bytes = fixture.dump();
    const std::string room = "owned-room";
    auto step = DecodeConversation(room,bytes);
    CHECK(step && !step->active && step->seq == 1 && step->message.parts.size() == 10);
    // A JS integer duration and its C++ double are the same JSON value.
    const auto canonical = EncodeConversation(room,*step);
    CHECK(J::parse(canonical) == fixture);
    CHECK(!DecodeConversation("other-room",bytes));
    CHECK(!DecodeConversation(room,"{\"id\":\"other\","+bytes.substr(1)));
    CHECK(!DecodeConversation(room,std::string(1000,'[')));
    const auto& parts = step->message.parts;
    CHECK(parts[1].durationMillis == 0 && parts[1].exitCode == 0);
    CHECK(!parts[2].durationMillis && !parts[2].exitCode);
    CHECK(parts[2].toolState == MaiConversationToolState::Unknown);
    CHECK(parts[3].text == "Next" && parts[4].toolState == MaiConversationToolState::Failed);
    CHECK(step->message.quote && step->message.quote->senderId.empty());
    for (const auto& patch : {J{{"messageVersion",2}},J{{"seq",0}},J{{"role","owner"}},
                              J{{"active",true}},J{{"created",-1}},J{{"parts",J::array()}},
                              J{{"senderId","owner"}},J{{"action","approve"}},J{{"seq",9007199254740992ULL}}}) {
        auto invalid = fixture;
        invalid.update(patch);
        CHECK(!DecodeConversation(room,invalid.dump()));
    }
    for (const auto& patch : {J{{"kind","reasoning"}},J{{"id","intro"}},J{{"state","forged"}},
                              J{{"input","private"}},J{{"exitCode",1.25}},J{{"durationMs",-1}}}) {
        auto invalid = fixture;
        invalid["parts"][1].update(patch);
        CHECK(!DecodeConversation(room,invalid.dump()));
    }
    auto& m = step->message;
    m.parts[1].text = "private output";
    m.parts[1].detailRevision = "local revision";
    m.senderId = "local sender";
    m.quote->senderId = "local quote sender";
    MaiConversationPart draft;
    draft.kind = MaiConversationPartKind::Reasoning;
    draft.text = "internal";
    m.parts.push_back(draft);
    draft.kind = MaiConversationPartKind::Text;
    draft.modelDraft = true;
    m.parts.push_back(draft);
    CHECK(EncodeConversation(room,*step) == canonical);
    for (const auto& path : {"/local/path","C:\\Files","local-image-1234","https://example.invalid/path"}) {
        m.parts[5].attachmentId = path;
        CHECK(EncodeConversation(room,*step).empty());
    }
    m.parts[5].attachmentId = "asset1";
    m.imported = true;
    CHECK(EncodeConversation(room,*step).empty());
}
