// Synthetic transport only. Build with the same single source as the Node,
// Swift and Qt adapters. No account database or Tencent SDK is involved.
#include "../MaiIM.h"
#include "../../../MaiAgent/third_party/nlohmann/json.hpp"
#include <cassert>
#include <iostream>

using J = nlohmann::json;
using MaiIM::Client;
static J parse(const MaiIM::Step& step) { return J::parse(step.json); }
// The same public intermediate reply can be delivered under different
// envelope IDs. Rehydrate after every part, as the mobile inbox does.
static void publicCommentary() {
    J rows=J::array();
    unsigned shown=0;
    auto merge=[&](const J& part) {
        char* raw=maiim_studio_commentary(rows.dump().c_str(),part.dump().c_str());
        if (!raw) return false;
        auto result=J::parse(raw);
        maiim_free(raw);
        rows=result.at("entries");
        if (!result.at("completed").get<std::string>().empty()) ++shown;
        return true;
    };
    J item={{"state","commentary"},{"itemId","final-demo"},{"seq",2},{"part",2},{"parts",2},{"text","second"}};
    assert(merge(item) && merge(item) && shown==0 && !rows[0].contains("text"));
    item["text"]="conflicting";
    assert(!merge(item));
    item["part"]=1;
    item["text"]="first\n";
    assert(merge(item) && merge(item) && shown==1);
    assert(merge({{"state","commentary"},{"itemId","intro"},{"seq",1},{"text","visible"}}));
    assert(rows.size()==2 && shown==2 && rows[0]["text"]=="visible" && rows[1]["text"]=="first\nsecond");
    item["parts"]=257;
    assert(!merge(item));
    item.erase("parts");
    assert(!merge(item));
    assert(!merge({{"state","item"},{"itemId","command"},{"text","private"}}));
}

int main() {
    publicCommentary();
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
    for (int status : {0, 503, 200, 403}) {
        const auto probe = parse(c.SendMessage(text));
        auto error = parse(c.Complete(probe["ticket"], status, "{}"));
        assert(!error["ok"].get<bool>());
        assert(error.value("outcome_unknown", false) == (status != 403));
    }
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
    // Unknown capability must never silently downgrade to the legacy SDK.
    assert(maiim_resolve_route("studio","","file",0)==MaiIMUnsupported);
    assert(maiim_resolve_route("studio","","file",1)==MaiIMTencent);
    assert(maiim_resolve_route("studio","future","file",1)==MaiIMUnsupported);
    assert(maiim_resolve_route("direct","tencent","image",0)==MaiIMTencent);
    assert(maiim_resolve_route("studio","maiim","video",0)==MaiIMUnsupported);
    assert(maiim_resolve_route("session","maiim","text",0)==MaiIMNative);
    J cfg=config;
    cfg["grants"]={{"computer","v1"}};
    Client peer(cfg.dump());
    const MaiIM::SessionRoute toRoom{{"computer","work","v1"},{}};
    const auto typed=peer.CreateTextMessage(toRoom,"hello","text-id");
    assert(typed && J::parse(typed.json)["frame"]["from"]==owner);
    assert(!peer.CreateTextMessage({toRoom.to,"unowned"},"text","bad-source"));
    auto original=peer.CreateCustomMessage(input.dump());
    assert(parse(peer.SendMessage(original))["request"]["body"]["target_grant"]=="v1");
    J directory={{"self","human"},{"human","human"},{"devices",J::array()},
                 {"peers",config["peers"]},{"grants",{{"computer","v2"}}},{"delivery_version",2}};
    auto roster=parse(peer.GetDeviceList());
    assert(parse(peer.Complete(roster["ticket"],200,directory.dump()))["ok"]);
    assert(parse(peer.SendMessage(original))["error"]=="refresh_roster");
    assert(!peer.CreateTextMessage(toRoom,"stale","text-id"));
    assert(!peer.CreateTextMessage({{"other","work","v2"},{}},"wrong device","other"));
    page.update({{"next_cursor","first"},{"more",true},{"delivery_version",2}});
    auto early=parse(peer.Poll()), recent=parse(peer.Poll());
    assert(parse(peer.Complete(recent["ticket"],200,page.dump()))["ok"]);
    assert(parse(peer.Complete(early["ticket"],200,page.dump()))["error"]=="stale_page");
    auto following=parse(peer.Poll());
    assert(following["request"]["body"]["after"]=="first");
    auto defer=parse(peer.Defer({"file"},3000));
    assert(defer["request"]["path"]=="defer");
    assert(!parse(peer.Defer({"file"},1))["ok"]);
    assert(parse(peer.Complete(defer["ticket"],200,R"({"ok":true})"))["ok"]);
    assert(!parse(peer.Ack({"file"}))["ok"]);
    page.erase("next_cursor");
    page["more"]=false;
    assert(parse(peer.Complete(following["ticket"],200,page.dump()))["result"]["messages"].size()==1);
    assert(!parse(peer.Poll())["request"]["body"].contains("after"));
    assert(parse(peer.Ack({"file"}))["ok"]);
    cfg["sync_inputs"]=true;
    Client sibling(cfg.dump());
    auto projection=J{{"id","copy1"},{"sender","human"},{"projection",true},
                      {"frame",input},{"target_grant","v1"}};
    auto retry=parse(sibling.SendMessage(file));
    assert(retry["request"]["body"]["frame"]==input);
    auto replay=parse(sibling.Complete(retry["ticket"],200,R"({"ok":true,"accepted_id":"old-receipt"})"));
    assert(!replay.contains("request") && replay["result"]["id"]=="old-receipt");
    auto siblingPoll=parse(sibling.Poll());
    assert(siblingPoll["request"]["body"]["sync_inputs"]==true);
    page["messages"]=J::array({projection});
    auto copies=parse(sibling.Complete(siblingPoll["ticket"],200,page.dump()));
    assert(copies["result"]["messages"].size()==1);
    assert(parse(sibling.Ack({"copy1"}))["ok"]);
    auto oldPoll=parse(peer.Poll());
    assert(parse(peer.Complete(oldPoll["ticket"],200,page.dump()))["result"]["messages"].empty());
    projection["target_grant"]="other";
    page["messages"]=J::array({projection});
    siblingPoll=parse(sibling.Poll());
    assert(parse(sibling.Complete(siblingPoll["ticket"],200,page.dump()))["result"]["needs_roster"]==true);
    std::cout<<"MaiIM native delivery checks passed\n";
}
