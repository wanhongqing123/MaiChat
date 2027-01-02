// Synthetic transport only. Exercise the native request encoder and the
// delivery API shared by Node, Swift and Qt without a live account.
#include "../MaiIM.h"
#include "../SessionRequests.h"
#include "../../../MaiAgent/third_party/nlohmann/json.hpp"
#include <cassert>
#include <iostream>

using J = nlohmann::json;
using MaiIM::Client;
static J parse(const MaiIM::Step& step) { return J::parse(step.json); }

// FC1 uses a public tool summary, not an attachment. Test the same workstation
// send, native session envelope and owner poll used for both kinds of turn.
// Conversation owns the inner schema; MaiIM must preserve it byte-for-byte.
static void checkChangeSummary(const std::string& turn, const J& file) {
    Client station(R"({"device":"pc","self":"im-pc","human":"user","grant_id":"g","expires":4102444800000})");
    Client phone(R"({"device":"owner","self":"user","human":"user","expires":4102444800000,
                    "peers":{"pc":"im-pc"},"grants":{"pc":"g"}})");
    const std::string item(64,'a');
    J part={{"kind","tool"},{"id",item},{"created",0},{"tool","fileChange"},{"state","completed"}};
    if (!file.is_null()) part["file"]=file;
    const J step={{"messageVersion",1},{"sessionId","work"},{"turnId",turn},{"id",item},{"seq",2},
                  {"role","assistant"},{"created",0},{"completed",0},{"active",false},{"parts",J::array({part})}};
    const J header={{"ns","mai.conversation"},{"v",1},{"kind","tool"},{"sessionId","work"},
                    {"turnId",turn},{"id",item},{"state","completed"},{"seq",2}};
    const J frame={{"ns","maistudio.session"},{"v",1},{"kind","progress"},{"id","reply"},{"replyTo",turn},
                   {"from",{{"device","pc"},{"session","work"}}},{"to",{{"device","owner"},{"session","inbox"}}},
                   {"conversation",header},{"text",step.dump()}};
    const auto request=parse(station.SendMessage(station.CreateCustomMessage(frame.dump())));
    assert(request.at("request").at("path")=="send");
    const auto wire=MaiIM::session::encode("req","studio.send",request.at("request").at("body").dump());
    assert(wire.frames.size()==1);
    const auto sent=J::parse(wire.frames.front()).at("body");
    assert(sent.at("frame")==frame && !sent.contains("attachment"));
    assert(parse(station.Complete(request.at("ticket"),200,R"({"ok":true,"id":"accepted"})")).at("ok"));
    J row={{"id","delivery"},{"sender","im-pc"},{"source_grant","g"},{"frame",sent.at("frame")}};
    const auto poll=[&] {
        const auto ticket=parse(phone.Poll()).at("ticket");
        const J page={{"messages",J::array({row})},{"more",false},{"delivery_version",2}};
        return parse(phone.Complete(ticket,200,page.dump())).at("result");
    };
    const auto body=poll();
    assert(body.at("messages").size()==1 && body.at("messages").at(0).at("frame")==frame);
    row["id"]="other-delivery";
    row["source_grant"]="expired";
    assert(poll().at("messages").empty());
}

int main() {
    checkChangeSummary("phone-input",{{"path","App/Login.swift"},{"action","update"},{"additions",3},{"deletions",1}});
    checkChangeSummary("new-file",{{"path","App/New.swift"},{"action","add"},{"additions",7},{"deletions",0}});
    checkChangeSummary("removed",{{"path","App/Old.swift"},{"action","delete"},{"additions",0},{"deletions",1}});
    checkChangeSummary("desktop-12345678-9abc-4321-8123-456789abcdef",
                       {{"path","App/Login.swift"},{"action","rename"},{"oldPath","App/SignIn.swift"},
                        {"additions",0},{"deletions",0}});
    checkChangeSummary("older-input",nullptr);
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
    // A rejected send and a lost reply need different evidence. This fixture
    // fingerprint is shared with the relay and the Electron business log.
    const auto snapshot=[] {
        char* raw=maiim_diagnostics();
        assert(raw);
        auto events=J::parse(raw);
        maiim_free(raw);
        return events;
    };
    for (int status:{409,0}) {
        const auto probe=parse(c.SendMessage(text));
        parse(c.Complete(probe["ticket"],status,R"({"error":"private-text"})"));
        const auto events=snapshot();
        const auto& event=events.back();
        assert(event["op"]=="send" && event["frame"]=="546401b5d2a8d2a4");
        assert(event["status"]==status && event["outcome_unknown"]==(status==0));
        assert(event["reason"]==(status?"conflict":"transport"));
        assert(event["ticket"]==events[events.size()-2]["next_ticket"]);
        assert(events.dump().find("private-text")==std::string::npos);
        assert(events.dump().find("hello")==std::string::npos);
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
    // Empty captions are explicit strings, only on validated file inputs.
    auto bare=input;
    bare["text"]="";
    assert(!c.CreateCustomMessage(bare.dump()));
    assert(c.CreateFileMessage(bare.dump(),info.dump()));
    auto bad=bare;
    bad.erase("text");
    assert(!c.CreateFileMessage(bad.dump(),info.dump()));
    for (const auto& value : J::array({nullptr,12," \t\n","\xe3\x80\x80"})) {
        bad["text"]=value;
        assert(!c.CreateFileMessage(bad.dump(),info.dump()));
    }
    bad=result;
    bad.update({{"kind","attachment"},{"text",""}});
    assert(!c.CreateFileMessage(bad.dump(),info.dump()));
    // Exercise limits through both public routes, without allocating media.
    for (std::string kind : {"image","voice","video","file"}) {
        const int maximum = (kind=="image" || kind=="voice" ? 28 : 100) * 1024 * 1024;
        const auto name = kind=="image" ? "test.png" : kind=="voice" ? "studio-voice-2s.m4a" :
                          kind=="video" ? "clip.mp4" : "test.bin";
        for (const int size : {0,maximum-1,maximum,maximum+1}) {
            const bool valid = size > 0 && size <= maximum;
            J desc={{"kind",kind=="image"?"image":"file"},{"name",name},{"size",size}};
            assert(bool(c.CreateFileMessage(input.dump(),desc.dump()))==valid);
            desc["kind"]=kind;
            desc["sha256"]=std::string(64,'a');
            if (kind=="voice" || kind=="video") desc["duration"]=2;
            J msg={{"operation","operation"},{"kind",kind},{"receiver","user"},{"attachment",desc}};
            J req={{"action","start"},{"message",msg}};
            auto* raw=maiim_chat_step(req.dump().c_str());
            assert(raw);
            auto response=J::parse(raw);
            maiim_free(raw);
            assert((response["action"]=="upload")==valid);
        }
    }
    auto file=c.CreateFileMessage(input.dump(),info.dump());
    assert(file);
    auto upload=parse(c.SendMessage(c.CreateFileMessage(bare.dump(),info.dump())));
    auto url="http://127.0.0.1:19000/__test/object/"+std::string(43,'a');
    // A local account fixture must opt in at the caller boundary. Message
    // metadata and server replies cannot enable or redirect this transport.
    const auto download = [&](int localPort) {
        const auto id = "99999999-9999-4999-8999-999999999999";
        const J attachment = {{"kind","image"},{"name","test.png"},{"size",42},{"sha256",std::string(64,'a')}};
        J request = {{"action","download"},
                     {"message",{{"file_id",id},{"kind","image"},{"attachment",attachment},{"loopback_port",19000}}},
                     {"reply",{{"read_url",url},{"attachment",attachment},{"loopback_port",19000}}}};
        if (localPort) request["loopback_port"] = localPort;
        auto* bytes = maiim_chat_step(request.dump().c_str());
        assert(bytes);
        auto result = J::parse(bytes);
        maiim_free(bytes);
        return result;
    };
    assert(download(0)["error"]=="invalid_url");
    assert(snapshot().back()["reason"]=="invalid_url");
    assert(snapshot().dump().find("127.0.0.1")==std::string::npos);
    assert(snapshot().dump().find("test.png")==std::string::npos);
    assert(download(19001)["error"]=="invalid_url");
    assert(download(19000)["action"]=="GET");
    J plan={{"ok",true},{"upload_url",url},{"file_id","owned-file"},
            {"upload_headers",{{"Content-Type","application/octet-stream"},{"Content-Length","42"},{"x-oss-forbid-overwrite","true"}}}};
    auto put=parse(c.Complete(upload["ticket"],200,plan.dump()));
    assert(put["request"]["method"]=="PUT");
    auto publish=parse(c.Complete(put["ticket"],200,"{}",42));
    assert(publish["request"]["body"]["file_id"]=="owned-file");
    assert(publish["request"]["body"]["frame"]==bare);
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
    const auto image=info;
    info["name"]="../invalid";
    assert(!c.CreateFileMessage(bare.dump(),info.dump()));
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
    // The Android JSON route must not turn a missing or mistyped field into "".
    auto* binding=maiim_create(cfg.dump().c_str());
    assert(binding);
    auto to=machine;
    to["epoch"]="v1";
    J request={{"op","create"},{"sessionRoute",{{"to",to}}},{"id","message"},{"attachment",image}};
    auto createInput=[&] {
        char* bytes=maiim_call(binding,request.dump().c_str());
        assert(bytes);
        auto result=J::parse(bytes);
        maiim_free(bytes);
        return result;
    };
    assert(!createInput()["ok"]);
    request["text"]=nullptr;
    assert(!createInput()["ok"]);
    request["text"]="";
    assert(createInput()["message"]["frame"]==bare);
    request["text"]="  caption\n ";
    assert(createInput()["message"]["frame"]["text"]==request["text"]);
    maiim_destroy(binding);

    auto stationCfg=cfg;
    stationCfg.update({{"device","laptop"},{"self","im-laptop"}});
    Client station(stationCfg.dump());
    auto forwarded=bare;
    forwarded["from"]={{"device","laptop"},{"session","source"}};
    assert(!station.CreateFileMessage(forwarded.dump(),image.dump()));
    forwarded["text"]="caption";
    assert(station.CreateFileMessage(forwarded.dump(),image.dump()));
    Client peer(cfg.dump());
    const MaiIM::SessionRoute toRoom{{"computer","work","v1"},{}};
    const auto typed=peer.CreateTextMessage(toRoom,"hello","text-id");
    assert(typed && J::parse(typed.json)["frame"]["from"]==owner);
    assert(!peer.CreateTextMessage({toRoom.to,"unowned"},"text","bad-source"));
    // An approval can only travel on the original grant, never as chat text.
    J choice={{"ns","maistudio.session"},{"v",1},{"id","decision"},{"kind","approval_decision"},
              {"from",owner},{"to",{{"device","computer"},{"session","work"}}},{"replyTo","original"},
              {"approvalId","f0000000-0000-4000-8000-000000000001"},{"text","allow_once"}};
    auto decision=peer.CreateCustomMessage(choice.dump());
    assert(decision && parse(peer.SendMessage(decision))["request"]["body"]["target_grant"]=="v1");
    choice["text"]="allow_always";
    assert(!peer.CreateCustomMessage(choice.dump()));
    auto original=peer.CreateCustomMessage(input.dump());
    assert(parse(peer.SendMessage(original))["request"]["body"]["target_grant"]=="v1");
    J directory={{"self","human"},{"human","human"},{"devices",J::array()},
                 {"peers",config["peers"]},{"grants",{{"computer","v2"}}},{"delivery_version",2}};
    auto roster=parse(peer.GetDeviceList());
    assert(parse(peer.Complete(roster["ticket"],200,directory.dump()))["ok"]);
    assert(parse(peer.SendMessage(original))["error"]=="refresh_roster");
    assert(parse(peer.SendMessage(decision))["error"]=="refresh_roster");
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
    auto siblingFile=projection;
    siblingFile.update({{"frame",bare},{"id","copy2"},{"attachment",image},{"file_id","owned-file"}});
    siblingPoll=parse(sibling.Poll());
    const auto attachments=parse(sibling.Complete(siblingPoll["ticket"],200,
        J{{"ok",true},{"delivery_version",2},{"messages",J::array({siblingFile})}}.dump()));
    assert(attachments["result"]["messages"].at(0)["frame"]==bare);
    assert(parse(sibling.DownloadFile({siblingFile.dump()}))["ok"]);
    auto oldPoll=parse(peer.Poll());
    assert(parse(peer.Complete(oldPoll["ticket"],200,page.dump()))["result"]["messages"].empty());
    projection["target_grant"]="other";
    page["messages"]=J::array({projection});
    siblingPoll=parse(sibling.Poll());
    assert(parse(sibling.Complete(siblingPoll["ticket"],200,page.dump()))["result"]["needs_roster"]==true);
    for (int i=0;i<260;++i) parse(c.Ack({"invalid-private-id"}));
    const auto retainedEvents=snapshot();
    assert(retainedEvents.size()==256 && retainedEvents.back()["reason"]=="invalid_ack");
    assert(retainedEvents.dump().find("invalid-private-id")==std::string::npos);
    std::cout<<"MaiIM native delivery checks passed\n";
}
