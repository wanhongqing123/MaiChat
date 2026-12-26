// Compile against the distributed umbrella, without Qt, vendor types or a
// Session address. Controlled providers check synchronous and late callbacks.
#include <MaiIM.h>
#include <cassert>
#include <vector>

using namespace MaiIM;

int main(int argc, char**) {
    // CTest runs this binary twice in separate processes. Only a restart
    // can adopt the other preference, including after a connection failure.
    const bool nativeFirst = argc > 1;
    const auto selected = nativeFirst ? MaiIMNative : MaiIMTencent;
    assert(maiim_chat_startup_route(nativeFirst ? "maiim" : nullptr) == selected);
    assert(maiim_chat_startup_route(nativeFirst ? "tencent" : "maiim") == selected);
    using Manager = MessageManager;
    std::vector<OutgoingMessage> sent;
    std::vector<SendCallback> pending;
    Manager manager([&](const OutgoingMessage& request, SendCallback cb) {
        sent.push_back(request);
        pending.push_back(std::move(cb));
    });
    const auto text = manager.CreateTextMessage("hello");
    auto custom = manager.CreateCustomMessage(std::string("a\0b", 3));
    auto image = manager.CreateImageMessage("a.png");
    image.text = "caption";
    image.captionAbove = true;
    auto file = manager.CreateFileMessage("local", "a.txt");
    file.cloudCustomData = "metadata";
    assert(sent.empty());
    int ok = 0, invalid = 0, unknown = 0, unsupported = 0;
    SendCallback cb{
        [&](const SendReceipt& r) {
            assert(r.messageID == "remote" && r.timestampMillis == 123);
            ++ok;
        },
        [&](SendError error, const std::string&) {
            if (error == SendError::InvalidArgument) ++invalid;
            else if (error == SendError::OutcomeUnknown) ++unknown;
            else if (error == SendError::Unsupported) ++unsupported;
            else assert(false);
        }};
    manager.SendMessage(text, "B", "", cb);
    manager.SendMessage(text, "", "G", cb);
    manager.SendMessage(custom, "B", "", cb);
    manager.SendMessage(image, "B", "", cb);
    manager.SendMessage(file, "B", "", cb);
    assert(sent.size() == 5 && sent[0].receiver == "B" && sent[1].groupID == "G");
    assert(sent[2].message.data == custom.data && custom.data.size() == 3);
    assert(sent[3].message.captionAbove && sent[3].message.text == "caption");
    assert(sent[4].message.cloudCustomData == "metadata" && sent[4].message.fileName == "a.txt");

    manager.SendMessage(text, "B", "G", cb);
    manager.SendMessage(text, "", "", cb);
    manager.SendMessage(manager.CreateTextMessage(""), "B", "", cb);
    custom.path = "unexpected";
    manager.SendMessage(custom, "B", "", cb);
    assert(invalid == 4 && sent.size() == 5);
    Manager({}).SendMessage(text, "B", "", cb);
    assert(unsupported == 1);

    // Provider acceptance may race a timeout. No second transport dispatch
    // or business result is implied by the terminal callback.
    pending[1].OnSuccess({"remote", 123});
    pending[1].OnError(SendError::OutcomeUnknown, "late");
    pending[0].OnError(SendError::OutcomeUnknown, "timeout");
    pending[0].OnSuccess({"remote", 123});
    assert(ok == 1 && unknown == 1 && sent.size() == 5);
    Manager immediate([](const OutgoingMessage&, SendCallback cb) {
        cb.OnSuccess({"remote", 123});
        cb.OnSuccess({"remote", 123});
    });
    immediate.SendMessage(text, "B", "", cb);
    assert(ok == 2);
    int posts = 0;
    Manager native(ChatTransport([&](std::string action, std::string body, ChatReply reply) {
        assert(action == "send");
        assert(body.find(R"("receiver":"B")") != std::string::npos);
        assert(body.find(R"("operation":"r1")") != std::string::npos);
        ++posts;
        if (posts == 1) reply(200, R"({"ok":true,"id":"remote","created":123})");
        else reply(503, "{}");
    }));
    auto protocol = Manager::CreateCustomMessage(R"({"ns":"maichat.session.relay","v":1})");
    protocol.clientID = "r1";
    native.SendMessage(protocol, "B", "", cb);
    assert(posts == 1 && ok == 3);
    native.SendMessage(protocol, "B", "", cb);
    assert(posts == 2 && unknown == 2);
    assert(maiim_chat_startup_route(nativeFirst ? "tencent" : "maiim") == selected);
    native.SendMessage(image, "B", "", cb);
    assert(unsupported == 2 && posts == 2);
    protocol.data = std::string("a\0b", 3);
    native.SendMessage(protocol, "B", "", cb);
    assert(invalid == 5 && posts == 2);
    assert(maiim_resolve_route("direct", "maiim", "text", 0) == MaiIMNative);
    assert(maiim_resolve_route("direct", "maiim", "custom", 0) == MaiIMNative);
    assert(maiim_resolve_route("direct", "tencent", "custom", 0) == MaiIMTencent);
    assert(maiim_resolve_route("session", "tencent", "text", 0) == MaiIMUnsupported);
    assert(maiim_resolve_route("session-sync", "maiim", "sync", 0) == MaiIMNative);
    assert(maiim_resolve_route("session-sync", "tencent", "sync", 0) == MaiIMUnsupported);
    assert(maiim_resolve_route("group", "maiim", "text", 0) == MaiIMNative);
}
