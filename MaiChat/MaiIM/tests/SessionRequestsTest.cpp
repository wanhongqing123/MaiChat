// The SDK owns the wire limits. A partial catalog is never a valid request.
#include "../SessionRequests.h"

#include <cassert>
#include <iostream>

using Json=nlohmann::json;
using MaiIM::session::encode;
using Status=MaiIM::SessionClient::Status;

static void checkCatalog(int count, size_t titleLength) {
    Json rows=Json::array();
    for (int i=0;i<count;++i) {
        rows.push_back({{"id",std::to_string(i)},{"title",std::string(titleLength,'x')}});
    }
    const auto packets=encode("one","presence",Json{{"sessions",rows},{"device_id","local"}}.dump());
    assert(packets.status==Status::Queued && !packets.frames.empty());
    Json rebuilt=Json::array();
    for (const auto& packet:packets.frames) {
        const auto request=Json::parse(packet);
        assert(request["op"]=="presence" && request["id"]=="one" && packet.size()<=96*1024-512);
        const auto& body=request["body"];
        if (packets.frames.size()==1) rebuilt=body["sessions"];
        else {
            assert(body["page"]==rebuilt.size() && !body.contains("sessions"));
            for (const auto& row:body["rows"]) rebuilt.push_back(row);
            assert(body["final"]==(rebuilt.size()==rows.size()));
        }
    }
    assert(rebuilt==rows);
}

int main() {
    for (int count:{0,1,200,201,4096}) checkCatalog(count,24);
    checkCatalog(150,850);
    Json tooMany; tooMany["sessions"]=std::vector<int>(4097);
    assert(encode("a","presence",tooMany.dump()).frames.empty());
    Json invalid={{"sessions",Json::array({Json{{"id","ok"}},Json{{"id",std::string(96000+4096,'x')}}})}};
    assert(encode("a","presence",invalid.dump()).status==Status::TooLarge);
    assert(encode("a","presence",R"({"page":0,"sessions":[]})").status==Status::Invalid);
    assert(encode("a","send","[]").status==Status::Invalid);
    for (auto op:{"history","publish","session.submit","session.control","session.invoke",
                  "session.query","session.commit","session.resolve","local.watch","ack"}) {
        const auto data=encode("req",op,R"({"request_id":"stable"})");
        assert(data.frames.size()==1);
        auto decoded=Json::parse(data.frames.front());
        assert(decoded["op"]==op && decoded["body"]["request_id"]=="stable");
    }
    // File details use the existing request correlation, but the payload is
    // a snapshot, never command/output. Preserve raw file text and diff lines.
    for (const auto& content : {"line one\nline two\n", "@@ -1 +1 @@\n-before\n+after\n", ""}) {
        const Json reply={{"requestId","12345678-9abc-4321-8123-456789abcdef"},
                          {"detail",{{"content",content},{"truncated",false}}}};
        const auto wire=encode("detail","studio.detail-reply",reply.dump());
        assert(wire.status==Status::Queued && wire.frames.size()==1);
        assert(Json::parse(wire.frames.front()).at("body")==reply);
    }
    const auto blob=Json{{"result",std::string(100000,'x')}}.dump();
    assert(encode("a","session.invoke",blob).status==Status::TooLarge);
    assert(encode("a","session.resolve",blob).status==Status::Queued);
    std::cout << "MaiIM native session requests passed\n";
}
