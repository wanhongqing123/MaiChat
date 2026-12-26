// Synthetic transport only. Build with the same single source as the Node,
// Swift and Qt adapters. No account database or Tencent SDK is involved.
#include "../MaiIM.h"
#include "../../../MaiAgent/third_party/nlohmann/json.hpp"
#include <cassert>
#include <iostream>

using J = nlohmann::json;
using MaiIM::Client;
static J parse(const MaiIM::Step& step) { return J::parse(step.json); }
int main() {
    const J owner = {{"device","owner"},{"session","inbox"}};
    const J machine = {{"device","computer"},{"session","work"}};
    const J config = {{"device","owner"},{"self","human"},{"human","human"},{"expires",4102444800000LL},
                      {"peers",{{"computer","im-computer"}}},{"loopback_port",19000}};
    Client c(config.dump());
    assert(c.IsLoggedIn());
    const J input = {{"ns","maistudio.session"},{"v",1},{"id","message"},{"kind","input"},
                     {"from",owner},{"to",machine},{"text","hello"}};
    const auto text = c.CreateCustomMessage(input.dump());
    assert(text);
    auto wire = parse(c.SendMessage(text));
    assert(wire["request"]["body"]["frame"] == input);
    auto poll = parse(c.Poll());
    int events = 0;
    auto listener = c.AddAdvancedMsgListener([&](const MaiIM::Message& m) {
        assert(J::parse(m.json)["sender"] == "im-computer");
        ++events;
    });
    auto result = input;
    result.update({{"id","result"},{"kind","result"},{"from",machine},{"to",owner},{"replyTo","message"}});
    auto incoming = J{{"frame",result},{"id","first"},{"sender","im-computer"}};
    auto unknown = incoming;
    unknown["sender"]="third";
    unknown["frame"]["from"]["device"]="new";
    unknown["id"]="second";
    J page = {{"messages",J::array({unknown,incoming})},{"more",false}};
    auto accepted=parse(c.Complete(poll["ticket"],200,page.dump()));
    assert(events==1 && accepted["result"]["needs_roster"]==true);
    assert(accepted["result"]["messages"].size()==1);
    assert(!parse(c.Complete(poll["ticket"],200,page.dump()))["ok"]);
    assert(!parse(c.Ack({"second"}))["ok"]);
    J receipt={{"ok",true},{"id","accepted"}};
    assert(parse(c.Complete(wire["ticket"],200,receipt.dump()))["result"]==receipt);
    auto ack=parse(c.Ack({"first"}));
    assert(!parse(c.Complete(ack["ticket"],503))["ok"]);
    ack=parse(c.Ack({"first"}));
    assert(parse(c.Complete(ack["ticket"],200,R"({"ok":true})"))["ok"]);
    poll=parse(c.Poll());
    assert(parse(c.Complete(poll["ticket"],200,page.dump()))["result"]["messages"].empty());
    c.RemoveAdvancedMsgListener(listener);
    J info={{"name","owned.png"},{"size",42},{"kind","image"}};
    auto file=c.CreateFileMessage(input.dump(),info.dump());
    assert(file);
    auto upload=parse(c.SendMessage(file));
    auto url="http://127.0.0.1:19000/__test/object/"+std::string(43,'a');
    J plan={{"ok",true},{"upload_url",url},{"file_id","owned-file"},
            {"upload_headers",{{"Content-Type","application/octet-stream"},{"Content-Length","42"},{"x-oss-forbid-overwrite","true"}}}};
    auto put=parse(c.Complete(upload["ticket"],200,plan.dump()));
    assert(put["request"]["method"]=="PUT");
    auto publish=parse(c.Complete(put["ticket"],200,"{}",42));
    assert(publish["request"]["body"]["file_id"]=="owned-file");
    assert(!publish["request"]["body"].contains("upload_url"));
    incoming["id"]="file";
    incoming["frame"]["id"]="file-result";
    incoming["frame"]["kind"]="attachment";
    incoming["attachment"]=info;
    incoming["file_id"]="owned-file";
    page["messages"]=J::array({incoming});
    poll=parse(c.Poll());
    assert(parse(c.Complete(poll["ticket"],200,page.dump()))["ok"]);
    auto read=parse(c.DownloadFile({incoming.dump()}));
    J link={{"ok",true},{"read_url",url},{"attachment",info}};
    auto get=parse(c.Complete(read["ticket"],200,link.dump()));
    assert(get["request"]["method"]=="GET");
    assert(!parse(c.Complete(get["ticket"],200,"{}",41))["ok"]);
    info["name"]="../invalid";
    assert(!c.CreateFileMessage(input.dump(),info.dump()));
    Client production(R"({"device":"owner","self":"human","human":"human","peers":{"computer":"im-computer"},"expires":4102444800000})");
    auto prod=parse(production.SendMessage(file));
    assert(!parse(production.Complete(prod["ticket"],200,plan.dump()))["ok"]);
    std::cout<<"MaiIM native delivery checks passed\n";
}
