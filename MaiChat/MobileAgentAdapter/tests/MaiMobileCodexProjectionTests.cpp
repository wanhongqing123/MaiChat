#include "MaiMobileCodexProjection.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <json.hpp>

namespace {
using Json = nlohmann::json;
void check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}
Json read(const std::string& root, const char* name) {
    auto* file = std::fopen((root + "/" + name).c_str(), "rb");
    check(file != nullptr, "owned native fixture missing");
    std::string text;
    char bytes[4096];
    for (std::size_t count; (count = std::fread(bytes, 1, sizeof(bytes), file));) {
        text.append(bytes, count);
        check(text.size() < 1024 * 1024, "fixture budget exceeded");
    }
    std::fclose(file);
    return Json::parse(text);
}
Json project(const Json& packet) {
    return Json::parse(
        maiMobileCodexDisplayEvents("owned-account", 77, packet.at("thread_id").get<std::string>(), packet.dump()));
}
}  // namespace
int main(int argc, char** argv) {
    check(argc == 2, "supply original fixture directory");
    const std::string root = argv[1];
    bool receipt = false, assistant = false, outcome = false;
    for (const auto& packet : read(root, "owned_codex_message_events.json")) {
        for (const auto& event : project(packet)) {
            if (event.at("type") == "receipt") {
                check(event.at("requestId") == "owned-input", "original input receipt identity lost");
                check(!event.at("messageId").get<std::string>().empty(), "receipt lacks original message identity");
                receipt = true;
            }
            if (event.at("type") == "message") {
                const auto& message = event.at("value");
                check(message.at("created").is_number_integer() && message.at("completed").is_number_integer(),
                      "Swift numeric DTO changed");
                check(message.at("parts").is_array() && message.at("active").is_boolean(), "Swift message DTO changed");
                assistant = assistant || message.at("role") == "assistant";
            }
            outcome = outcome || event.at("type") == "outcome";
        }
    }
    check(receipt && assistant && outcome, "real native message/receipt/outcome path missing");
    bool history = false;
    for (const auto& packet : read(root, "owned_codex_history_events.json")) {
        for (const auto& event : project(packet)) {
            if (event.at("type") != "history") continue;
            check(event.at("requestId") == packet.at("request_id"), "history request correlation lost");
            check(event.at("hasMore").get<bool>() == !event.at("cursor").get<std::string>().empty(),
                  "opaque native cursor lost");
            history = true;
        }
    }
    check(history, "real native history missing");
    const auto approval = project(read(root, "owned_codex_live_approval.json"));
    check(approval.size() == 1 && approval[0].at("type") == "approval", "live approval was not projected");
    check(approval[0].at("choices")[0].at("kind") == "approve" && !approval[0].at("id").get<std::string>().empty(),
          "original approval choice/nonce lost");
    const auto question = project(read(root, "owned_codex_live_question.json"));
    check(question.size() == 1 && question[0].at("type") == "question" && !question[0].at("fields").empty(),
          "original multi-field question missing");
    const auto model = project(read(root, "owned_codex_model_configuration.json"));
    check(model.size() == 1 && model[0].at("model") == "owned-A2" && model[0].at("effort") == "low",
          "actual selected model/effort lost");
    check(model[0].at("choices").size() == 2, "original route choices changed");
    std::puts(
        "Original native receipts, messages, outcomes, history cursors, live approvals/questions and model DTO PASS");
}
