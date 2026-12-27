// 文件作用：验证“MaiStore”的正确行为和边界条件。
// 验证入口：test_survives_reopen、test_specialist_reply_survives_reopen、test_migrates_unfinished_tool_index；检查可观察结果而非实现细节。
// 存储层测试。
//
// 核心是一组**契约用例**：同一套断言对内存存储和 SQLite 存储各跑一遍。
// 这是这个文件存在的主要理由——MaiSessionStore 有两个实现，
// 而上层（MaiAgent / MaiTurnRunner）只认接口。两个实现行为不一致的话，
// 换存储就会冒出一堆"只在落盘时才出现"的怪毛病，而且很难联想到存储层。
//
// 契约之外还有两类：
//   - 只有 SQLite 才有的性质：关掉再打开、坏文件、目录自动创建。
//   - 顺序依赖：listMessages 按 id 排，而 id 的单调性是 MaiIdGenerator
//     许诺的。这里盯着这个许诺，免得哪天换 id 方案时静默出错。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <json.hpp>
#include <sqlite3.h>

#include "MaiIdGenerator.h"
#include "MaiContextBuilder.h"
#include "MaiSessionStore.h"
#include "MaiAgent.h"
#include "MaiMemoryStore.h"
#include "MaiSqliteStore.h"
#include "MaiSessionJournal.h"
#include "support/MaiLegacySessionFixture.h"
#include "MaiTime.h"

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

namespace {

// 临时目录。SQLite 的用例要真的落盘才能验"关掉再打开还在"。
struct TempDir {
    fs::path root;
    TempDir() {
        root = fs::temp_directory_path() / ("maiagent-store-" + std::to_string(std::rand()));
        fs::create_directories(root);
    }
    ~TempDir() {
        std::error_code errorCode;
        fs::remove_all(root, errorCode);
    }
    std::string file(const char* name) const {
        return (root / name).u8string();
    }
};

// 仅用于自有测试目录：读取正式投影后以冻结 v15 DDL 导出旧夹具。
// 日志改名保留在临时目录，测试随后操作的确实是普通旧表，不能降级正式生成列。
bool freezeOwnedLegacyFixture(const std::string& path) {
    sqlite3* source = nullptr;
    sqlite3* legacy = nullptr;
    if (sqlite3_open(path.c_str(), &source) != SQLITE_OK) return false;
    const auto native = MaiFilePath::fromUtf8(path);
    auto journal = MaiSessionJournal::open(source, native.dirName(), native.baseName().toUtf8());
    if (!journal) {
        sqlite3_close(source);
        return false;
    }
    const std::string output = path + ".legacy-fixture";
    bool ok =
        sqlite3_open(output.c_str(), &legacy) == SQLITE_OK &&
        sqlite3_exec(legacy, kMaiLegacySessionSchemaV15, nullptr, nullptr, nullptr) == SQLITE_OK;
    ok = ok &&
         sqlite3_exec(legacy, "CREATE INDEX parts_unfinished_tool ON parts(kind,state,message_id)",
                      nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_stmt* tables = nullptr;
    ok = ok && sqlite3_prepare_v2(legacy, "SELECT name FROM sqlite_master WHERE type='table'", -1,
                                  &tables, nullptr) == SQLITE_OK;
    std::vector<std::string> names;
    while (ok && sqlite3_step(tables) == SQLITE_ROW)
        names.emplace_back(reinterpret_cast<const char*>(sqlite3_column_text(tables, 0)));
    sqlite3_finalize(tables);
    for (const auto& table : names) {
        sqlite3_stmt* info = nullptr;
        ok = ok && sqlite3_prepare_v2(legacy, ("PRAGMA table_info(" + table + ")").c_str(), -1,
                                      &info, nullptr) == SQLITE_OK;
        std::string columns, parameters;
        int count = 0;
        while (ok && sqlite3_step(info) == SQLITE_ROW) {
            if (count) {
                columns += ',';
                parameters += ',';
            }
            columns += '"' +
                       std::string(reinterpret_cast<const char*>(sqlite3_column_text(info, 1))) +
                       '"';
            parameters += '?' + std::to_string(++count);
        }
        sqlite3_finalize(info);
        sqlite3_stmt* read = nullptr;
        sqlite3_stmt* write = nullptr;
        const std::string selection = table == "tool_outputs"
                                          ? "id,session_id,message_id,part_id,call_id,mai_output_"
                                            "slice(payload_ref,0,payload_size),truncated,created"
                                          : columns;
        ok = ok &&
             sqlite3_prepare_v2(source, ("SELECT " + selection + " FROM " + table).c_str(), -1,
                                &read, nullptr) == SQLITE_OK &&
             sqlite3_prepare_v2(
                 legacy,
                 ("INSERT INTO " + table + "(" + columns + ") VALUES(" + parameters + ")").c_str(),
                 -1, &write, nullptr) == SQLITE_OK;
        int code = SQLITE_DONE;
        while (ok && (code = sqlite3_step(read)) == SQLITE_ROW) {
            for (int i = 0; i < count; ++i)
                sqlite3_bind_value(write, i + 1, sqlite3_column_value(read, i));
            ok = sqlite3_step(write) == SQLITE_DONE;
            sqlite3_reset(write);
            sqlite3_clear_bindings(write);
        }
        ok = ok && code == SQLITE_DONE;
        sqlite3_finalize(read);
        sqlite3_finalize(write);
    }
    journal.value().reset();
    sqlite3_close(source);
    sqlite3_close(legacy);
    if (!ok) return false;
    std::error_code error;
    const auto directory = fs::u8path(path).parent_path();
    fs::rename(directory / "sessions", directory / "sessions-formal-seed", error);
    if (error) return false;
    fs::remove(fs::u8path(path), error);
    if (error) return false;
    fs::rename(fs::u8path(output), fs::u8path(path), error);
    return !error;
}

MaiSession makeSession(const std::string& id, const std::string& title, MaiMillis updated) {
    MaiSession session;
    session.id = id;
    session.title = title;
    session.directory = "/tmp/work";
    session.model = "glm-5.3";
    session.created = 1000;
    session.updated = updated;
    return session;
}

MaiMessage makeMessage(const std::string& id, MaiRole role) {
    MaiMessage message;
    message.id = id;
    message.role = role;
    message.created = 2000;
    message.completed = 2001;
    return message;
}

MaiMessagePart textPart(const std::string& id, const std::string& text) {
    MaiMessagePart part;
    part.id = id;
    part.created = 2000;
    part.body = MaiTextPart{text};
    return part;
}

MaiModelContinuationState syntheticContinuationState() {
    return {
        "responses.output.v1", "openrouter", "particle-ai/particle-1:free",
        R"([{"type":"reasoning","id":"rs_synthetic","encrypted_content":"synthetic-only","signature":"fake-signature","unknown":{"nested":[1,"two"]}},{"type":"function_call","id":"fc_synthetic","call_id":"call_synthetic","name":"echo","arguments":"{\"text\":\"hello\"}"},{"type":"message","id":"msg_synthetic","content":[{"type":"output_text","text":"answer"}]}])"};
}

void checkContinuationState(const MaiMessage& message, std::size_t index,
                            const MaiModelContinuationState& expected) {
    CHECK(index < message.parts.size());
    if (index >= message.parts.size()) return;
    const auto* reasoning = std::get_if<MaiReasoningPart>(&message.parts[index].body);
    CHECK(reasoning && reasoning->continuation.has_value());
    if (!reasoning || !reasoning->continuation) return;
    const auto& actual = *reasoning->continuation;
    CHECK(actual.format == expected.format);
    CHECK(actual.provider == expected.provider);
    CHECK(actual.model == expected.model);
    CHECK(actual.payload == expected.payload);
}

// ── 契约用例：对每个实现都必须成立 ─────────────────────────────

void contract_continuation_state(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] continuation metadata updates retain independent response snapshots\n",
                which);
    const auto sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "continuation owner", 1));
    auto message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
    MaiMessagePart first;
    first.id = MaiIdGenerator::newPartId();
    first.created = 2000;
    first.body = MaiReasoningPart{"Visible reasoning."};
    message.parts.push_back(first);
    store.putMessage(sessionId, message);

    // 只补完整成功快照，没有显示文本 delta，也必须更新持久存储。
    const auto firstState = syntheticContinuationState();
    std::get<MaiReasoningPart>(message.parts[0].body).continuation = firstState;
    auto secondState = firstState;
    secondState.payload =
        R"([{"type":"reasoning","id":"rs_second","encrypted_content":"second-synthetic-only"}])";
    MaiMessagePart second;
    second.id = MaiIdGenerator::newPartId();
    second.created = 2001;
    second.body = MaiReasoningPart{"", secondState};
    message.parts.push_back(second);
    store.putMessage(sessionId, message);
    CHECK(!store.lastWriteError());

    // 存储拥有值副本，调用方之后修改原快照不能改写已提交的响应。
    std::get<MaiReasoningPart>(message.parts[0].body).continuation->payload = "caller-mutated";
    MaiMessage loaded;
    CHECK(store.getMessage(sessionId, message.id, loaded));
    checkContinuationState(loaded, 0, firstState);
    checkContinuationState(loaded, 1, secondState);
    if (loaded.parts.size() == 2) {
        CHECK(std::get<MaiReasoningPart>(loaded.parts[0].body).text == "Visible reasoning.");
        CHECK(std::get<MaiReasoningPart>(loaded.parts[1].body).text.empty());
    }
    const auto history = store.listMessages(sessionId);
    CHECK(history.size() == 1);
    if (history.size() == 1) checkContinuationState(history[0], 0, firstState);
    const auto page = store.listMessagesPage(sessionId, "", 1);
    CHECK(page.size() == 1);
    if (page.size() == 1) checkContinuationState(page[0], 1, secondState);

    // 覆写为空状态时不能复活旧列；同消息的另一个成功响应仍然独立保存。
    std::get<MaiReasoningPart>(message.parts[0].body).continuation.reset();
    store.putMessage(sessionId, message);
    CHECK(store.getMessage(sessionId, message.id, loaded));
    if (!loaded.parts.empty())
        CHECK(!std::get<MaiReasoningPart>(loaded.parts[0].body).continuation);
    checkContinuationState(loaded, 1, secondState);
    CHECK(store.removeSession(sessionId));
}

void contract_session_crud(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] session create/read/update/delete\n", which);

    const std::string id = MaiIdGenerator::newSessionId();
    MaiSession loaded;
    CHECK(!store.getSession(id, loaded));  // 还没存

    store.putSession(makeSession(id, "first title", 5000));
    CHECK(store.getSession(id, loaded));
    CHECK(loaded.title == "first title");
    CHECK(loaded.directory == "/tmp/work");
    CHECK(loaded.model == "glm-5.3");
    CHECK(loaded.reasoningEffort.empty());
    CHECK(loaded.agent == "build");  // 默认值也要存下来
    CHECK(loaded.created == 1000);
    CHECK(loaded.updated == 5000);

    // 同 id 再 put 是覆盖，不是插一条新的
    store.putSession(makeSession(id, "second title", 6000));
    CHECK(store.getSession(id, loaded));
    CHECK(loaded.title == "second title");
    store.mutateSession(id, [](MaiSession& session) { session.reasoningEffort = "low"; });
    CHECK(store.getSession(id, loaded));
    CHECK(loaded.reasoningEffort == "low");
    CHECK(store.listSessions().front().reasoningEffort == "low");

    CHECK(store.removeSession(id));
    CHECK(!store.getSession(id, loaded));
    CHECK(!store.removeSession(id));  // 删第二次要说"没这条"
}

void contract_list_sessions_ordering(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] sessions listed newest-updated first\n", which);

    const std::string oldest = MaiIdGenerator::newSessionId();
    const std::string newest = MaiIdGenerator::newSessionId();
    const std::string middle = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(oldest, "oldest", 100));
    store.putSession(makeSession(newest, "newest", 900));
    store.putSession(makeSession(middle, "middle", 500));

    const auto listed = store.listSessions();
    CHECK(listed.size() == 3);
    if (listed.size() == 3) {
        // 界面左侧列表靠这个顺序，排错了看起来就像"新会话跑到下面去了"
        CHECK(listed[0].id == newest);
        CHECK(listed[1].id == middle);
        CHECK(listed[2].id == oldest);
    }

    for (const auto& session : listed) store.removeSession(session.id);
    CHECK(store.listSessions().empty());
}

// 同一组消息与片段契约同时运行在内存和 SQLite 存储上；顺序、关联和修改语义必须一致。
void contract_messages_and_parts(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] messages and parts round-trip\n", which);

    const std::string sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "chat", 1));
    CHECK(store.listMessages(sessionId).empty());

    MaiMessage user = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    user.parts.push_back(textPart(MaiIdGenerator::newPartId(), "hello"));
    MaiMessagePart image;
    image.id = MaiIdGenerator::newPartId();
    image.created = 2000;
    image.body = MaiImagePart{"photo.png", "image/png"};
    user.parts.push_back(image);
    MaiMessagePart video;
    video.id = MaiIdGenerator::newPartId();
    video.body = MaiVideoPart{"clip.mp4", "video/mp4"};
    user.parts.push_back(video);
    MaiMessagePart quote;
    quote.id = MaiIdGenerator::newPartId();
    quote.body = MaiQuotePart{"msg_source", "Earlier video"};
    user.parts.push_back(quote);
    store.putMessage(sessionId, user);

    // assistant 消息把三种 part 都带上：文本、推理、工具
    MaiMessage assistant = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
    MaiMessagePart reasoning;
    reasoning.id = MaiIdGenerator::newPartId();
    reasoning.body = MaiReasoningPart{"thinking"};
    assistant.parts.push_back(reasoning);

    MaiMessagePart toolCall;
    toolCall.id = MaiIdGenerator::newPartId();
    MaiToolPart tool;
    tool.tool = "write";
    tool.callId = "call_1";
    tool.input = R"({"path":"a.txt"})";
    tool.output = "wrote a.txt";
    tool.error = "";
    tool.state = MaiToolState::Completed;
    toolCall.body = tool;
    assistant.parts.push_back(toolCall);

    MaiMessagePart canceledCall;
    canceledCall.id = MaiIdGenerator::newPartId();
    tool.callId = "call_2";
    tool.state = MaiToolState::Canceled;
    tool.error = "The user canceled this tool call.";
    tool.output = tool.error;
    canceledCall.body = tool;
    assistant.parts.push_back(canceledCall);

    assistant.parts.push_back(textPart(MaiIdGenerator::newPartId(), "done"));
    store.putMessage(sessionId, assistant);

    const auto loaded = store.listMessages(sessionId);
    CHECK(loaded.size() == 2);
    if (loaded.size() != 2) return;

    CHECK(loaded[0].id == user.id);
    CHECK(loaded[0].role == MaiRole::User);
    CHECK(loaded[0].parts.size() == 4);
    if (loaded[0].parts.size() == 4) {
        const auto* readImage = std::get_if<MaiImagePart>(&loaded[0].parts[1].body);
        CHECK(readImage && readImage->path == "photo.png");
        CHECK(readImage && readImage->mimeType == "image/png");
        const auto* readVideo = std::get_if<MaiVideoPart>(&loaded[0].parts[2].body);
        CHECK(readVideo && readVideo->path == "clip.mp4");
        CHECK(readVideo && readVideo->mimeType == "video/mp4");
        const auto* readQuote = std::get_if<MaiQuotePart>(&loaded[0].parts[3].body);
        CHECK(readQuote && readQuote->messageId == "msg_source");
        CHECK(readQuote && readQuote->preview == "Earlier video");
    }

    CHECK(loaded[1].id == assistant.id);
    CHECK(loaded[1].role == MaiRole::Assistant);
    CHECK(loaded[1].created == 2000);
    CHECK(loaded[1].completed == 2001);
    CHECK(loaded[1].parts.size() == 4);
    if (loaded[1].parts.size() != 4) return;

    // part 的顺序必须和放进去时一致：界面就按这个顺序渲染，
    // 乱了的话工具卡会跑到它触发的那段文字前面去。
    const auto* readReasoning = std::get_if<MaiReasoningPart>(&loaded[1].parts[0].body);
    CHECK(readReasoning && readReasoning->text == "thinking");

    const auto* readTool = std::get_if<MaiToolPart>(&loaded[1].parts[1].body);
    CHECK(readTool != nullptr);
    if (readTool) {
        CHECK(readTool->tool == "write");
        CHECK(readTool->callId == "call_1");
        CHECK(readTool->input == R"({"path":"a.txt"})");
        CHECK(readTool->output == "wrote a.txt");
        CHECK(readTool->state == MaiToolState::Completed);
    }

    const auto* readCanceled = std::get_if<MaiToolPart>(&loaded[1].parts[2].body);
    CHECK(readCanceled && readCanceled->state == MaiToolState::Canceled);
    CHECK(readCanceled && readCanceled->callId == "call_2");

    const auto* readText = std::get_if<MaiTextPart>(&loaded[1].parts[3].body);
    CHECK(readText && readText->text == "done");
}

void contract_message_pages(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] message pages keep session and cursor boundaries\n", which);
    const std::string sessionId = MaiIdGenerator::newSessionId();
    const std::string otherSessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "paged", 1));
    store.putSession(makeSession(otherSessionId, "other", 1));

    std::vector<std::string> ids;
    for (int index = 0; index < 5; ++index) {
        MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
        message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "page text"));
        ids.push_back(message.id);
        store.putMessage(sessionId, message);
    }
    store.putMessage(otherSessionId, makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User));

    const auto newest = store.listMessagesPage(sessionId, "", 2);
    CHECK(newest.size() == 2);
    if (newest.size() != 2) return;
    CHECK(newest[0].id == ids[4]);
    CHECK(newest[1].id == ids[3]);
    CHECK(newest[0].parts.size() == 1);

    const auto older = store.listMessagesPage(sessionId, newest.back().id, 2);
    CHECK(older.size() == 2);
    if (older.size() != 2) return;
    CHECK(older[0].id == ids[2]);
    CHECK(older[1].id == ids[1]);
    const auto oldest = store.listMessagesPage(sessionId, older.back().id, 2);
    CHECK(oldest.size() == 1);
    if (oldest.size() == 1) CHECK(oldest[0].id == ids[0]);
    CHECK(store.listMessagesPage(sessionId, ids[0], 2).empty());
    CHECK(store.listMessagesPage(sessionId, "", 0).empty());

    MaiMessage later = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
    store.putMessage(sessionId, later);
    const auto afterAppend = store.listMessagesPage(sessionId, newest.back().id, 2);
    CHECK(afterAppend.size() == 2);
    if (afterAppend.size() == 2) CHECK(afterAppend[0].id == ids[2]);
}

void contract_exact_message_lookup(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] exact message lookup preserves session and output boundaries\n", which);
    const std::string owner = MaiIdGenerator::newSessionId();
    const std::string other = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "lookup owner", 1));
    store.putSession(makeSession(other, "lookup other", 1));
    const std::vector<std::string> keys{"msg_lookup_A", "msg_lookup_AA", "msg_lookup_A~"};
    for (const auto& key : keys) {
        MaiMessage value = makeMessage(key, MaiRole::Assistant);
        value.parts.push_back(textPart(MaiIdGenerator::newPartId(), "exact payload " + key));
        store.putMessage(owner, value);
    }
    MaiMessage foreign = makeMessage("msg_lookup_B", MaiRole::User);
    foreign.parts.push_back(textPart(MaiIdGenerator::newPartId(), "other session payload"));
    store.putMessage(other, foreign);
    for (const auto& key : keys) {
        MaiMessage loaded;
        CHECK(store.getMessage(owner, key, loaded));
        CHECK(loaded.id == key);
        CHECK(loaded.role == MaiRole::Assistant);
        CHECK(loaded.completed == 2001);
        CHECK(loaded.parts.size() == 1);
        CHECK(loaded.text() == "exact payload " + key);
    }
    MaiMessage untouched = makeMessage("sentinel", MaiRole::User);
    untouched.parts.push_back(textPart("sentinel_part", "do not modify output"));
    CHECK(!store.getMessage(owner, foreign.id, untouched));
    CHECK(!store.getMessage(owner, "msg_lookup_A_missing", untouched));
    CHECK(!store.getMessage("missing_session", keys.front(), untouched));
    CHECK(untouched.id == "sentinel");
    CHECK(untouched.text() == "do not modify output");
    CHECK(untouched.parts.size() == 1);
    MaiMessage revised = makeMessage(keys.front(), MaiRole::Assistant);
    revised.parts.push_back(textPart(MaiIdGenerator::newPartId(), "new snapshot"));
    store.putMessage(owner, revised);
    MaiMessage loaded;
    CHECK(store.getMessage(owner, revised.id, loaded));
    CHECK(loaded.text() == "new snapshot");
    CHECK(store.removeSession(owner));
    CHECK(!store.getMessage(owner, revised.id, untouched));
    CHECK(untouched.id == "sentinel");
}

// 复用同一存储契约验证中断后的工具调用能恢复为明确状态。
// 重启后不得把半完成的工具片段当成已成功结果。
void contract_recovers_interrupted_tools(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] interrupted tools recover without changing completed calls\n", which);
    const std::string sessionId = MaiIdGenerator::newSessionId();
    const std::string otherSessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "recover", 1));
    store.putSession(makeSession(otherSessionId, "other", 1));

    auto saveTool = [&](const std::string& session, MaiToolState state, bool finished) {
        MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
        if (!finished) message.completed = 0;
        MaiMessagePart part;
        part.id = MaiIdGenerator::newPartId();
        MaiToolPart tool;
        tool.tool = "shell";
        tool.state = state;
        if (state == MaiToolState::Running) tool.output = "captured before interruption";
        part.body = tool;
        message.parts.push_back(part);
        store.putMessage(session, message);
        return message.id;
    };

    const std::string pendingId = saveTool(sessionId, MaiToolState::Pending, false);
    const std::string completedId = saveTool(sessionId, MaiToolState::Completed, true);
    const std::string runningId = saveTool(otherSessionId, MaiToolState::Running, false);
    store.recoverInterruptedTools("interrupted", 3000);

    auto findMessage = [&](const std::string& session, const std::string& id) {
        for (const auto& message : store.listMessages(session))
            if (message.id == id) return message;
        return MaiMessage{};
    };
    const auto pending = findMessage(sessionId, pendingId);
    const auto completed = findMessage(sessionId, completedId);
    const auto running = findMessage(otherSessionId, runningId);
    CHECK(pending.completed == 3000);
    CHECK(running.completed == 3000);
    CHECK(completed.completed == 2001);
    CHECK(pending.parts.size() == 1);
    CHECK(running.parts.size() == 1);
    CHECK(completed.parts.size() == 1);
    if (pending.parts.size() != 1 || running.parts.size() != 1 || completed.parts.size() != 1)
        return;
    for (const MaiMessage* message : {&pending, &running}) {
        const auto* tool = std::get_if<MaiToolPart>(&message->parts[0].body);
        CHECK(tool && tool->state == MaiToolState::Error);
        // 恢复只补执行状态，不能拿错误文案覆盖此前已捕获的原始输出。
        CHECK(tool && tool->error == "interrupted");
        CHECK(tool && tool->output == (message == &running ? "captured before interruption" : ""));
        CHECK(tool && tool->execution.has_value());
        if (tool && tool->execution) {
            CHECK(tool->execution->status == (message == &running
                                                  ? MaiToolExecutionStatus::Unknown
                                                  : MaiToolExecutionStatus::NotStarted));
            CHECK(tool->execution->effectStatus ==
                  (message == &running ? MaiToolEffectStatus::Unknown : MaiToolEffectStatus::None));
        }
    }
    const auto* finishedTool = std::get_if<MaiToolPart>(&completed.parts[0].body);
    CHECK(finishedTool && finishedTool->state == MaiToolState::Completed);
    store.recoverInterruptedTools("second pass", 4000);
    CHECK(findMessage(sessionId, pendingId).completed == 3000);
}

void contract_put_message_replaces_parts(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] re-putting a message replaces it\n", which);

    // 跑一轮的过程中，assistant 消息会被反复 put：先一个 part，再两个，再三个。
    // 要是每次都追加而不是覆盖，界面上就会看到内容重复。
    const std::string sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "growing", 1));

    MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
    message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "one"));
    store.putMessage(sessionId, message);

    message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "two"));
    store.putMessage(sessionId, message);

    const auto loaded = store.listMessages(sessionId);
    CHECK(loaded.size() == 1);
    if (loaded.size() == 1) CHECK(loaded[0].parts.size() == 2);
}

void contract_remove_session_takes_messages(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] deleting a session takes its messages\n", which);

    const std::string sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "doomed", 1));
    MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "bye"));
    store.putMessage(sessionId, message);
    CHECK(store.listMessages(sessionId).size() == 1);

    CHECK(store.removeSession(sessionId));
    // 留着孤儿消息的话，建一个同 id 的新会话会诡异地带着上一个的历史
    CHECK(store.listMessages(sessionId).empty());
}

void contract_clear_messages_keeps_the_session(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] clearMessages drops the history, keeps the session\n", which);

    const std::string sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "keep me", 7));
    for (int i = 0; i < 3; ++i) {
        MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
        message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "say something"));
        store.putMessage(sessionId, message);
    }
    CHECK(store.listMessages(sessionId).size() == 3);

    CHECK(store.clearMessages(sessionId));
    CHECK(store.listMessages(sessionId).empty());

    // 和 removeSession 的**全部区别**就在下面这两条：会话还在，还能接着用。
    MaiSession still;
    CHECK(store.getSession(sessionId, still));
    CHECK(still.title == "keep me");

    // 清完之后还能正常写。SQLite 那边是在一个事务里逐级删的，
    // 少了 COMMIT 的话后面的写会一直卡在锁上——这条盯着那个。
    MaiMessage fresh = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    fresh.parts.push_back(textPart(MaiIdGenerator::newPartId(), "starting over"));
    store.putMessage(sessionId, fresh);
    CHECK(store.listMessages(sessionId).size() == 1);

    // 不存在的会话要明确说"没有"，不能假装清成功了。
    CHECK(!store.clearMessages("ses_does_not_exist"));
}

void contract_mutate_session(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] mutateSession does read-modify-write\n", which);

    const std::string sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "before", 10));

    const bool changed = store.mutateSession(sessionId, [](MaiSession& session) {
        session.title = "after";
        session.updated = 20;
    });
    CHECK(changed);

    MaiSession loaded;
    CHECK(store.getSession(sessionId, loaded));
    CHECK(loaded.title == "after");
    CHECK(loaded.updated == 20);
    CHECK(loaded.directory == "/tmp/work");  // 没动的字段不能被清掉

    // 会话不存在时返回 false，而且不能凭空造一条出来
    CHECK(!store.mutateSession("ses_nope", [](MaiSession&) {}));
    MaiSession ghost;
    CHECK(!store.getSession("ses_nope", ghost));

    store.removeSession(sessionId);
}

// 切模型：M5 明确要的能力之一。改 model 不能碰到别的字段。
void contract_switch_model(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] switching model touches only model\n", which);

    const std::string sessionId = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(sessionId, "keep this title", 10));

    CHECK(store.mutateSession(sessionId, [](MaiSession& session) {
        session.model = "glm-4.6";
        session.updated = 30;
    }));

    MaiSession loaded;
    CHECK(store.getSession(sessionId, loaded));
    CHECK(loaded.model == "glm-4.6");
    CHECK(loaded.title == "keep this title");  // 标题不能被顺手覆盖
    CHECK(loaded.created == 1000);

    store.removeSession(sessionId);
}

void contract_concurrent_writes(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] concurrent writes\n", which);

    // 多个会话各跑各的线程，都会写同一个 store。这条不是测性能，是测"同时写不会丢行、不会崩"。
    constexpr int kThreads = 4;
    constexpr int kPerThread = 20;
    std::vector<std::string> sessionIds;
    for (int i = 0; i < kThreads; ++i) {
        const std::string id = MaiIdGenerator::newSessionId();
        sessionIds.push_back(id);
        store.putSession(makeSession(id, "concurrent", 1));
    }

    std::vector<std::thread> workers;
    for (int i = 0; i < kThreads; ++i) {
        workers.emplace_back([&store, kPerThread, id = sessionIds[static_cast<std::size_t>(i)]] {
            for (int n = 0; n < kPerThread; ++n) {
                MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
                message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "x"));
                store.putMessage(id, message);
                store.mutateSession(id, [](MaiSession& session) { session.updated += 1; });
            }
        });
    }
    for (auto& worker : workers) worker.join();

    for (const auto& id : sessionIds) {
        CHECK(store.listMessages(id).size() == kPerThread);
        MaiSession loaded;
        CHECK(store.getSession(id, loaded));
        // 读-改-写必须原子，不然这里会少于 1 + kPerThread
        CHECK(loaded.updated == 1 + kPerThread);
    }
    for (const auto& id : sessionIds) store.removeSession(id);

    CHECK(!store.lastWriteError().hasError());
}

// 模拟异步任务回执落库和再次读取；回复只能挂在原任务与原会话上，避免续领时丢结果。
void contract_specialist_reply(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] specialist text stream notifies parent once without an artifact\n", which);
    const std::string owner = MaiIdGenerator::newSessionId();
    const std::string stranger = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "owner", 1));
    store.putSession(makeSession(stranger, "stranger", 1));
    MaiSpecialistTask task;
    task.id = MaiIdGenerator::generate("spt_");
    task.ownerSessionId = owner;
    task.specialistName = "text_specialist";
    task.providerTaskId = "provider-task";
    task.intent = "Write a short summary";
    task.created = 1000;
    CHECK(!store.insertSpecialistTask(task));
    CHECK(!store.listActiveSpecialistTasks(10).empty());
    CHECK(
        store.finishSpecialistTask(task.id, owner, MaiSpecialistTaskStatus::Succeeded, "", "", 1000)
            .hasError());
    CHECK(!store.appendSpecialistText(task.id, owner, "hello ", 1001));
    CHECK(!store.appendSpecialistText(task.id, owner, "world", 1002));
    CHECK(!store.finishSpecialistTask(task.id, owner, MaiSpecialistTaskStatus::Succeeded, "", "",
                                      1003));
    MaiSpecialistTask loaded;
    CHECK(store.getSpecialistTask(task.id, owner, loaded));
    CHECK(loaded.status == MaiSpecialistTaskStatus::Succeeded);
    CHECK(loaded.finalText == "hello world");
    CHECK(loaded.outputPath.empty());
    CHECK(store.listActiveSpecialistTasks(10).empty());
    auto pending = store.listUnnotifiedSpecialistTasks(10);
    CHECK(pending.size() == 1);
    if (pending.size() == 1) CHECK(pending[0].finalText == "hello world");
    const std::string firstMessage = MaiIdGenerator::newMessageId();
    const std::string secondMessage = MaiIdGenerator::newMessageId();
    const auto reserved = store.reserveSpecialistNotification(task.id, owner, firstMessage, 2000);
    CHECK(reserved);
    if (reserved) CHECK(reserved.value() == firstMessage);
    const auto retried = store.reserveSpecialistNotification(task.id, owner, secondMessage, 3000);
    CHECK(retried);
    if (retried) CHECK(retried.value() == firstMessage);
    CHECK(store.markSpecialistNotified(task.id, stranger, firstMessage, 4000).hasError());
    CHECK(store.markSpecialistNotified(task.id, owner, secondMessage, 4000).hasError());
    CHECK(!store.markSpecialistNotified(task.id, owner, firstMessage, 4000));
    CHECK(store.listUnnotifiedSpecialistTasks(10).empty());
    CHECK(store.appendSpecialistText(task.id, owner, "again", 4001).hasError());
    MaiSpecialistTask failed = task;
    failed.id = MaiIdGenerator::generate("spt_");
    CHECK(!store.insertSpecialistTask(failed));
    CHECK(!store.appendSpecialistText(failed.id, owner, "partial result", 4002));
    CHECK(!store.finishSpecialistTask(failed.id, owner, MaiSpecialistTaskStatus::Failed, "", "",
                                      4003));
    CHECK(store.getSpecialistTask(failed.id, owner, loaded));
    CHECK(loaded.errorText == "partial result");
    CHECK(store.removeSession(owner));
    CHECK(!store.getSpecialistTask(task.id, owner, loaded));
    CHECK(!store.lastWriteError().hasError());
}

void contract_specialist_delete(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] only delivered terminal specialist tasks can be deleted\n", which);
    const std::string owner = MaiIdGenerator::newSessionId();
    const std::string foreign = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "task owner", 1));
    store.putSession(makeSession(foreign, "other owner", 1));
    MaiSpecialistTask task;
    task.id = MaiIdGenerator::generate("spt_");
    task.ownerSessionId = owner;
    task.specialistName = "wan_video";
    task.providerTaskId = "provider-1";
    task.intent = "Create a video";
    task.created = 1000;
    CHECK(!store.insertSpecialistTask(task));
    CHECK(store.deleteCompletedSpecialistTask(task.id, foreign).hasError());
    CHECK(store.deleteCompletedSpecialistTask(task.id, owner).hasError());
    CHECK(!store.finishSpecialistTask(task.id, owner, MaiSpecialistTaskStatus::Canceled,
                                      "Canceled by provider", {}, 1001));
    CHECK(store.deleteCompletedSpecialistTask(task.id, owner).hasError());
    const auto reservation =
        store.reserveSpecialistNotification(task.id, owner, "notification", 1002);
    CHECK(reservation.isOk());
    if (!reservation.isOk()) return;
    CHECK(!store.markSpecialistNotified(task.id, owner, reservation.value(), 1003));
    MaiSpecialistTask child = task;
    child.id = MaiIdGenerator::generate("spt_");
    child.parentTaskId = task.id;
    CHECK(!store.insertSpecialistTask(child));
    CHECK(store.deleteCompletedSpecialistTask(task.id, owner).hasError());
    CHECK(!store.finishSpecialistTask(child.id, owner, MaiSpecialistTaskStatus::Failed,
                                      "Synthetic failure", {}, 1004));
    const auto childNotice =
        store.reserveSpecialistNotification(child.id, owner, "child-notification", 1005);
    CHECK(childNotice.isOk());
    if (!childNotice.isOk()) return;
    CHECK(!store.markSpecialistNotified(child.id, owner, childNotice.value(), 1006));
    CHECK(!store.deleteCompletedSpecialistTask(child.id, owner));
    CHECK(!store.deleteCompletedSpecialistTask(task.id, owner));
    MaiSpecialistTask loaded;
    CHECK(!store.getSpecialistTask(task.id, owner, loaded));
}

void contract_specialist_status_recovery(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] recover only unverified cloud status checks\n", which);
    const std::string owner = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "recovery owner", 1));
    MaiSpecialistTask task;
    task.id = MaiIdGenerator::generate("spt_");
    task.ownerSessionId = owner;
    task.specialistName = "wan_video";
    task.providerTaskId = "provider-accepted";
    task.intent = "Replace one person";
    task.created = 1000;
    CHECK(!store.insertSpecialistTask(task));
    CHECK(!store.finishSpecialistTask(task.id, owner, MaiSpecialistTaskStatus::Failed,
                                      "Status check failed: unsupported media parameter: message",
                                      {}, 1001));
    const auto notice = store.reserveSpecialistNotification(task.id, owner, "old-notice", 1002);
    CHECK(notice.isOk());
    if (notice.isOk()) CHECK(!store.markSpecialistNotified(task.id, owner, notice.value(), 1003));
    MaiSpecialistTask providerFailure = task;
    providerFailure.id = MaiIdGenerator::generate("spt_");
    CHECK(!store.insertSpecialistTask(providerFailure));
    CHECK(!store.finishSpecialistTask(providerFailure.id, owner, MaiSpecialistTaskStatus::Failed,
                                      "Provider reported generation failure", {}, 1004));
    CHECK(!store.recoverStatusCheckFailures());
    MaiSpecialistTask loaded;
    CHECK(store.getSpecialistTask(task.id, owner, loaded));
    CHECK(loaded.status == MaiSpecialistTaskStatus::Running);
    CHECK(loaded.providerTaskId == task.providerTaskId);
    CHECK(loaded.errorText.empty());
    CHECK(loaded.finalText.empty());
    CHECK(loaded.notificationMessageId.empty());
    CHECK(loaded.notifiedAt == 0);
    CHECK(store.getSpecialistTask(providerFailure.id, owner, loaded));
    CHECK(loaded.status == MaiSpecialistTaskStatus::Failed);
}

void contract_specialist_media_delivery_dedup(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] mark an already delivered media result without a fake message\n", which);
    const std::string owner = MaiIdGenerator::newSessionId();
    const std::string stranger = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "media owner", 1));
    store.putSession(makeSession(stranger, "different owner", 1));
    MaiSpecialistTask task;
    task.id = MaiIdGenerator::generate("spt_");
    task.ownerSessionId = owner;
    task.specialistName = "wan_video";
    task.providerTaskId = "provider-original";
    task.intent = "Create one video";
    task.created = 1000;
    CHECK(!store.insertSpecialistTask(task));
    CHECK(store.markSpecialistResultAlreadyDelivered(task.id, owner, 1001).hasError());
    CHECK(!store.finishSpecialistTask(task.id, owner, MaiSpecialistTaskStatus::Succeeded, "Ready",
                                      "video.mp4", 1002));
    CHECK(store.markSpecialistResultAlreadyDelivered(task.id, stranger, 1003).hasError());
    CHECK(!store.markSpecialistResultAlreadyDelivered(task.id, owner, 1003));
    CHECK(store.markSpecialistResultAlreadyDelivered(task.id, owner, 1004).hasError());
    MaiSpecialistTask loaded;
    CHECK(store.getSpecialistTask(task.id, owner, loaded));
    CHECK(loaded.notifiedAt == 1003);
    CHECK(loaded.notificationMessageId.empty());
    for (const MaiSpecialistTask& pending : store.listUnnotifiedSpecialistTasks(100))
        CHECK(pending.id != task.id);
}

// 压缩只推进独立检查点，原始消息仍可精确读取；同一契约同时约束两个后端。
void contract_context_checkpoint_atomicity(MaiSessionStore& store, const char* which) {
    std::printf("   [%s] context checkpoint source identity and compare-and-swap\n", which);
    const auto owner = MaiIdGenerator::newSessionId();
    const auto other = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "summary owner", 1));
    store.putSession(makeSession(other, "other owner", 1));
    auto user = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    user.parts.push_back(
        textPart(MaiIdGenerator::newPartId(), "Keep https://original.example/source exactly."));
    auto assistant = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
    assistant.parts.push_back(
        textPart(MaiIdGenerator::newPartId(), "Inspected the original source."));
    store.putMessage(owner, user);
    store.putMessage(owner, assistant);
    const auto snapshot = store.listMessages(owner);
    MaiContextCheckpoint checkpoint;
    checkpoint.sessionId = owner;
    checkpoint.revision = 1;
    checkpoint.sourceMessageCount = snapshot.size();
    checkpoint.firstMessageId = user.id;
    checkpoint.throughMessageId = assistant.id;
    checkpoint.sourceFingerprint = maiContextSourceFingerprint(owner, snapshot, snapshot.size());
    checkpoint.summary = "A validated summary supplied by the compactor.";
    checkpoint.references = "[]";
    checkpoint.model = "fixture";
    checkpoint.created = 100;
    CHECK(!store.advanceContextCheckpoint(owner, 0, checkpoint));
    MaiContextCheckpoint loaded;
    CHECK(store.getContextCheckpoint(owner, loaded));
    CHECK(loaded.sourceFingerprint == checkpoint.sourceFingerprint);
    CHECK(loaded.summary == checkpoint.summary);
    CHECK(loaded.revision == 1);
    CHECK(store.advanceContextCheckpoint(owner, 0, checkpoint).code() == MaiErrorCode::Busy);
    CHECK(store.advanceContextCheckpoint(other, 0, checkpoint).hasError());
    CHECK(!store.getContextCheckpoint(other, loaded));
    MaiMessage exact;
    CHECK(store.getMessage(owner, user.id, exact));
    CHECK(exact.text() == user.text());
    auto appended = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    appended.parts.push_back(textPart(MaiIdGenerator::newPartId(), "Concurrent new input."));
    store.putMessage(owner, appended);
    checkpoint.revision = 2;
    checkpoint.summary = "Updated valid summary.";
    CHECK(!store.advanceContextCheckpoint(owner, 1, checkpoint));
    CHECK(store.listMessages(owner).size() == 3);
    auto changed = user;
    std::get<MaiTextPart>(changed.parts[0].body).text += " Changed old source.";
    store.putMessage(owner, changed);
    checkpoint.revision = 3;
    CHECK(store.advanceContextCheckpoint(owner, 2, checkpoint).code() == MaiErrorCode::Busy);
    CHECK(store.getContextCheckpoint(owner, loaded));
    CHECK(loaded.revision == 2);
    CHECK(!maiContextCheckpointMatches(loaded, owner, store.listMessages(owner)));
    CHECK(store.clearMessages(owner));
    CHECK(!store.getContextCheckpoint(owner, loaded));
    CHECK(store.removeSession(owner));
    CHECK(store.removeSession(other));
}

void contract_partial_context_checkpoint(MaiSessionStore& store, const char* which) {
    std::printf(
        "   [%s] partial source CAS ignores appended tail and completion, rejects changed sealed "
        "parts\n",
        which);
    const auto owner = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "partial source owner", 1));
    auto user = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    user.parts.push_back(textPart(MaiIdGenerator::newPartId(), "Keep the current user original."));
    store.putMessage(owner, user);
    auto assistant = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
    assistant.completed = 0;
    for (int index = 0; index < 4; ++index) {
        MaiToolPart tool;
        tool.tool = "read";
        tool.callId = "partial_" + std::to_string(index);
        tool.input = "{}";
        tool.output = "Original source " + std::to_string(index);
        tool.state = index == 3 ? MaiToolState::Running : MaiToolState::Completed;
        assistant.parts.push_back({MaiIdGenerator::newPartId(), tool, 1});
    }
    store.putMessage(owner, assistant);
    const auto source = store.listMessages(owner);
    MaiContextCheckpoint checkpoint;
    checkpoint.sessionId = owner;
    checkpoint.revision = 1;
    checkpoint.sourceMessageCount = 1;
    checkpoint.firstMessageId = user.id;
    checkpoint.throughMessageId = user.id;
    checkpoint.sourceFingerprint = maiContextSourceFingerprint(owner, source, 1);
    checkpoint.partialMessageId = assistant.id;
    checkpoint.partialPartCount = 2;
    checkpoint.throughPartId = assistant.parts[1].id;
    checkpoint.preservedUserMessageId = user.id;
    checkpoint.partialSourceFingerprint = maiContextPartialSourceFingerprint(checkpoint, source);
    checkpoint.summary = "Validated partial source summary.";
    checkpoint.references = "[]";
    CHECK(!store.advanceContextCheckpoint(owner, 0, checkpoint));
    MaiContextCheckpoint loaded;
    CHECK(store.getContextCheckpoint(owner, loaded));
    CHECK(loaded.partialMessageId == assistant.id && loaded.partialPartCount == 2);
    CHECK(loaded.partialSourceFingerprint == checkpoint.partialSourceFingerprint);
    // 未覆盖的 Running/tail 和消息收尾变更不影响已覆盖源身份。
    std::get<MaiToolPart>(assistant.parts.back().body).input = "{\"appended_state\":true}";
    assistant.completed = 500;
    assistant.parts.push_back(textPart(MaiIdGenerator::newPartId(), "New final text."));
    store.putMessage(owner, assistant);
    CHECK(maiContextCheckpointMatches(loaded, owner, store.listMessages(owner)));
    checkpoint.revision = 2;
    CHECK(!store.advanceContextCheckpoint(owner, 1, checkpoint));
    // 任何已封存原字节变化仍须拒绝，不能对指纹做 UTF-8 replacement 归一化。
    std::get<MaiToolPart>(assistant.parts[0].body).output += " Changed sealed source.";
    store.putMessage(owner, assistant);
    checkpoint.revision = 3;
    CHECK(store.advanceContextCheckpoint(owner, 2, checkpoint).code() == MaiErrorCode::Busy);
    CHECK(store.getContextCheckpoint(owner, loaded) && loaded.revision == 2);
    auto active = loaded;
    active.revision = 3;
    active.partialPartCount = 4;
    active.throughPartId = assistant.parts[3].id;
    active.partialSourceFingerprint =
        maiContextPartialSourceFingerprint(active, store.listMessages(owner));
    CHECK(store.advanceContextCheckpoint(owner, 2, active).code() == MaiErrorCode::Busy);
    CHECK(store.removeSession(owner));
}

// 对内存和 SQLite 实现运行相同的会话、消息、工具与任务存储契约。
// 每项断言只依赖公开接口和可读取的持久化结果。
void runContract(MaiSessionStore& store, const char* which) {
    contract_continuation_state(store, which);
    contract_partial_context_checkpoint(store, which);
    contract_context_checkpoint_atomicity(store, which);
    contract_session_crud(store, which);
    contract_list_sessions_ordering(store, which);
    contract_messages_and_parts(store, which);
    contract_message_pages(store, which);
    contract_exact_message_lookup(store, which);
    contract_recovers_interrupted_tools(store, which);
    contract_put_message_replaces_parts(store, which);
    contract_remove_session_takes_messages(store, which);
    contract_clear_messages_keeps_the_session(store, which);
    contract_mutate_session(store, which);
    contract_switch_model(store, which);
    contract_concurrent_writes(store, which);
    contract_specialist_reply(store, which);
    contract_specialist_delete(store, which);
    contract_specialist_status_recovery(store, which);
    contract_specialist_media_delivery_dedup(store, which);
    const std::string owner = MaiIdGenerator::newSessionId();
    const std::string other = MaiIdGenerator::newSessionId();
    store.putSession(makeSession(owner, "specialist owner", 1));
    store.putSession(makeSession(other, "other owner", 1));
    MaiSpecialistTask first;
    first.id = MaiIdGenerator::generate("spt_");
    first.ownerSessionId = owner;
    first.specialistName = "seedance_video";
    first.providerTaskId = "provider-1";
    first.intent = "Replace the background";
    first.contextSummary = "Keep the subject unchanged";
    first.outputPath = "/tmp/result.mp4";
    first.created = 1234;
    CHECK(!store.insertSpecialistTask(first));
    MaiSpecialistTask loaded;
    CHECK(store.getSpecialistTask(first.id, owner, loaded));
    CHECK(loaded.intent == first.intent);
    CHECK(loaded.contextSummary == first.contextSummary);
    CHECK(loaded.providerTaskId == first.providerTaskId);
    CHECK(!store.getSpecialistTask(first.id, other, loaded));
    CHECK(store.insertSpecialistTask(first).hasError());
    MaiSpecialistTask revision = first;
    revision.id = MaiIdGenerator::generate("spt_");
    revision.parentTaskId = first.id;
    revision.intent = "Fix the white halo";
    CHECK(!store.insertSpecialistTask(revision));
    CHECK(store.getSpecialistTask(revision.id, owner, loaded));
    CHECK(loaded.parentTaskId == first.id);
    MaiSpecialistTask crossOwner = revision;
    crossOwner.id = MaiIdGenerator::generate("spt_");
    crossOwner.ownerSessionId = other;
    CHECK(store.insertSpecialistTask(crossOwner).hasError());
    CHECK(store.clearMessages(owner));
    CHECK(!store.getSpecialistTask(first.id, owner, loaded));
    CHECK(!store.getSpecialistTask(revision.id, owner, loaded));
    CHECK(!store.lastWriteError().hasError());
}

// ── 只有 SQLite 才有的性质 ─────────────────────────────────────

void test_continuation_survives_reopen() {
    std::printf("-> continuation output bytes survive close and reopen\n");
    TempDir temp;
    const auto path = temp.file("continuation.sqlite");
    const auto sessionId = MaiIdGenerator::newSessionId();
    const auto messageId = MaiIdGenerator::newMessageId();
    auto firstState = syntheticContinuationState();
    // 合成的长字段证明不会依赖 UI 文本长度截断续接数据。
    firstState.payload = "[{\"type\":\"reasoning\",\"encrypted_content\":\"" +
                         std::string(80 * 1024, 's') + "\",\"signature\":\"synthetic-only\"}]";
    auto secondState = syntheticContinuationState();
    secondState.provider = "glm";
    secondState.model = "glm-5.3";
    secondState.payload = "[ ]";
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened);
        if (!opened) return;
        opened.value()->putSession(makeSession(sessionId, "continuation reopen", 1));
        auto message = makeMessage(messageId, MaiRole::Assistant);
        message.parts.push_back({MaiIdGenerator::newPartId(), MaiReasoningPart{"", firstState}, 1});
        message.parts.push_back(
            {MaiIdGenerator::newPartId(), MaiReasoningPart{"Visible only.", secondState}, 2});
        opened.value()->putMessage(sessionId, message);
        CHECK(!opened.value()->lastWriteError());
    }
    auto reopened = makeMaiSqliteStore(path);
    CHECK(reopened);
    if (!reopened) return;
    MaiMessage loaded;
    CHECK(reopened.value()->getMessage(sessionId, messageId, loaded));
    checkContinuationState(loaded, 0, firstState);
    checkContinuationState(loaded, 1, secondState);
    if (loaded.parts.size() == 2) {
        CHECK(std::get<MaiReasoningPart>(loaded.parts[0].body).text.empty());
        CHECK(std::get<MaiReasoningPart>(loaded.parts[1].body).text == "Visible only.");
    }
}

void test_continuation_v12_migration_preserves_history() {
    std::printf("-> v12 reasoning rows migrate without inventing continuation state\n");
    TempDir temp;
    const auto path = temp.file("continuation-v12.sqlite");
    const auto sessionId = MaiIdGenerator::newSessionId();
    const auto messageId = MaiIdGenerator::newMessageId();
    std::string originalFingerprint;
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened);
        if (!opened) return;
        opened.value()->putSession(makeSession(sessionId, "legacy continuation", 1));
        auto message = makeMessage(messageId, MaiRole::Assistant);
        message.parts.push_back({"prt_legacy_01", MaiReasoningPart{"Legacy reasoning."}, 1});
        message.parts.push_back({"prt_legacy_02", MaiReasoningPart{""}, 2});
        opened.value()->putMessage(sessionId, message);
        originalFingerprint = maiContextSourceFingerprint(sessionId, {message}, 1);
    }
    CHECK(freezeOwnedLegacyFixture(path));
    sqlite3* database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    if (!database) return;
    sqlite3_stmt* columns = nullptr;
    CHECK(sqlite3_prepare_v2(database, "PRAGMA table_info(parts)", -1, &columns, nullptr) ==
          SQLITE_OK);
    std::vector<std::string> continuationColumns;
    if (columns) {
        while (sqlite3_step(columns) == SQLITE_ROW) {
            const auto* name = reinterpret_cast<const char*>(sqlite3_column_text(columns, 1));
            if (name && std::string(name).find("continuation_") == 0)
                continuationColumns.emplace_back(name);
        }
        sqlite3_finalize(columns);
    }
    // 真正删除新列再降回 v12，避免拿新库的默认字段冒充旧库升级。
    for (const auto& column : continuationColumns) {
        const auto sql = "ALTER TABLE parts DROP COLUMN " + column;
        CHECK(sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    CHECK(sqlite3_exec(database, "PRAGMA user_version=12", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    {
        auto migrated = makeMaiSqliteStore(path);
        CHECK(migrated);
        if (!migrated) return;
        const auto history = migrated.value()->listMessages(sessionId);
        CHECK(history.size() == 1);
        CHECK(maiContextSourceFingerprint(sessionId, history, 1) == originalFingerprint);
        if (history.size() == 1 && history[0].parts.size() == 2) {
            CHECK(!std::get<MaiReasoningPart>(history[0].parts[0].body).continuation);
            CHECK(!std::get<MaiReasoningPart>(history[0].parts[1].body).continuation);
        }
    }
    database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    if (!database) return;
    int count = 0;
    const auto countColumn = [](void* result, int, char**, char**) -> int {
        ++*static_cast<int*>(result);
        return 0;
    };
    CHECK(sqlite3_exec(database,
                       "SELECT name FROM pragma_table_xinfo('parts') WHERE name IN "
                       "('continuation_format','continuation_provider','continuation_model',"
                       "'continuation_payload') AND type='TEXT'",
                       countColumn, &count, nullptr) == SQLITE_OK);
    CHECK(count == 4);
    sqlite3_close(database);
    // NULL 与全空续接字段是另一份真实旧夹具，不能直接改写正式生成列。
    TempDir nullableFixture;
    const auto nullablePath = nullableFixture.file("nullable-continuation.db");
    CHECK(sqlite3_open(nullablePath.c_str(), &database) == SQLITE_OK);
    CHECK(sqlite3_exec(database, kMaiLegacySessionSchemaV15, nullptr, nullptr, nullptr) ==
          SQLITE_OK);
    const std::string nullableSql =
        "INSERT INTO sessions(id) VALUES('" + sessionId +
        "');INSERT INTO messages(id,session_id,role) VALUES('" + messageId + "','" + sessionId +
        "',1);INSERT INTO "
        "parts(id,message_id,kind,continuation_format,continuation_provider,continuation_model,"
        "continuation_payload) VALUES('prt_legacy_01','" +
        messageId + "',1,NULL,NULL,NULL,NULL),('prt_legacy_02','" + messageId + "',1,'','','','');";
    CHECK(sqlite3_exec(database, nullableSql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    auto reopened = makeMaiSqliteStore(nullablePath);
    CHECK(reopened);
    if (!reopened) return;
    MaiMessage loaded;
    CHECK(reopened.value()->getMessage(sessionId, messageId, loaded));
    CHECK(loaded.parts.size() == 2);
    for (const auto& part : loaded.parts) {
        const auto* reasoning = std::get_if<MaiReasoningPart>(&part.body);
        CHECK(reasoning && !reasoning->continuation);
    }
}

void test_continuation_fingerprint_preserves_legacy_hashes() {
    std::printf("-> continuation fingerprints preserve old hashes and cover every state field\n");
    const std::string sessionId = "ses_fingerprint_legacy";
    auto message = makeMessage("msg_fingerprint_legacy", MaiRole::Assistant);
    message.parts.push_back({"prt_fingerprint_reasoning", MaiReasoningPart{"thinking"}, 2000});
    message.parts.push_back(textPart("prt_fingerprint_text", "answer"));
    std::vector<MaiMessage> history{message};
    const auto legacyFingerprint = maiContextSourceFingerprint(sessionId, history, 1);
    // 由旧 v1 长度分隔字节序列独立计算，不能用新版函数自己生成预期值。
    CHECK(legacyFingerprint == "6ba9c7b065b0fa5a632e0858d09b07d73ea6e84bda94fa71893b22a0333e1f45");
    MaiContextCheckpoint partial;
    partial.sessionId = sessionId;
    partial.sourceFingerprint = "legacy-prefix-fingerprint";
    partial.preservedUserMessageId = "msg_user_legacy";
    partial.partialMessageId = message.id;
    partial.partialPartCount = 1;
    const auto legacyPartial = maiContextPartialSourceFingerprint(partial, history);
    CHECK(legacyPartial == "4e4d396b0f133fc3502c79990b715dd605bcbf3c62bf38ee2a4aaec7b3d11502");
    auto& continuation = std::get<MaiReasoningPart>(history[0].parts[0].body).continuation;
    continuation = syntheticContinuationState();
    const auto full = maiContextSourceFingerprint(sessionId, history, 1);
    const auto coveredPart = maiContextPartialSourceFingerprint(partial, history);
    CHECK(full != legacyFingerprint);
    CHECK(coveredPart != legacyPartial);
    for (const auto field :
         {&MaiModelContinuationState::format, &MaiModelContinuationState::provider,
          &MaiModelContinuationState::model, &MaiModelContinuationState::payload}) {
        continuation = syntheticContinuationState();
        ((*continuation).*field) += "-changed";
        CHECK(maiContextSourceFingerprint(sessionId, history, 1) != full);
        CHECK(maiContextPartialSourceFingerprint(partial, history) != coveredPart);
    }
    continuation.reset();
    CHECK(maiContextSourceFingerprint(sessionId, history, 1) == legacyFingerprint);
    CHECK(maiContextPartialSourceFingerprint(partial, history) == legacyPartial);
}

void test_survives_reopen() {
    std::printf("-> test_survives_reopen\n");
    TempDir temp;
    const std::string path = temp.file("agent.db");

    std::string sessionId;
    std::string messageId;
    std::string specialistTaskId;
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened.isOk()) return;
        auto store = std::move(opened.value());

        sessionId = MaiIdGenerator::newSessionId();
        store->putSession(makeSession(sessionId, "persisted", 42));

        MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
        messageId = message.id;
        message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "still here"));
        store->putMessage(sessionId, message);
        MaiSpecialistTask task;
        task.id = MaiIdGenerator::generate("spt_");
        task.ownerSessionId = sessionId;
        task.specialistName = "seedream_image";
        task.intent = "Make a blue background";
        task.outputPath = "/tmp/result.png";
        task.created = 42;
        specialistTaskId = task.id;
        CHECK(!store->insertSpecialistTask(task));
        CHECK(!store->lastWriteError().hasError());
    }  // 析构 = 关库

    // 重新打开：这才是"落库"这两个字的全部意义
    auto reopened = makeMaiSqliteStore(path);
    CHECK(reopened.isOk());
    if (!reopened.isOk()) return;
    auto store = std::move(reopened.value());

    MaiSession loaded;
    CHECK(store->getSession(sessionId, loaded));
    CHECK(loaded.title == "persisted");
    CHECK(loaded.updated == 42);
    MaiSpecialistTask loadedTask;
    CHECK(store->getSpecialistTask(specialistTaskId, sessionId, loadedTask));
    CHECK(loadedTask.intent == "Make a blue background");
    CHECK(loadedTask.outputPath == "/tmp/result.png");

    const auto messages = store->listMessages(sessionId);
    CHECK(messages.size() == 1);
    if (messages.size() == 1) {
        CHECK(messages[0].id == messageId);
        CHECK(messages[0].parts.size() == 1);
        if (messages[0].parts.size() == 1) {
            const auto* text = std::get_if<MaiTextPart>(&messages[0].parts[0].body);
            CHECK(text && text->text == "still here");
        }
    }
}

// 新流式草稿只保留在内存展示；重启只回读已完成的片段。旧草稿另由冻结迁移夹具保留。
// 同轮输入超过缓存窗口时，已落库的用户行不能挤掉仅存于内存的助手草稿。
void test_live_draft_survives_newer_durable_inputs() {
    TempDir temp;
    const auto path = temp.file("live-draft.db");
    const auto session = MaiIdGenerator::newSessionId();
    const auto id = MaiIdGenerator::newMessageId();
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened);
        if (!opened) return;
        auto store = std::move(opened.value());
        store->putSession(makeSession(session, "live draft", 42));
        auto message = makeMessage(id, MaiRole::Assistant);
        message.completed = 0;
        message.turnId = id;
        auto draft = textPart(MaiIdGenerator::newPartId(), "LIVE_DRAFT");
        draft.modelDraft = true;
        message.parts.push_back(draft);
        store->putMessage(session, message);
        for (int i = 0; i < 32; ++i) {
            auto input = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
            input.turnId = id;
            input.parts.push_back(textPart(MaiIdGenerator::newPartId(), "Follow-up"));
            store->putMessage(session, input);
            CHECK(!store->lastWriteError());
        }
        MaiMessage current;
        CHECK(store->getMessage(session, id, current));
        CHECK(current.parts.size() == 1 && current.parts[0].modelDraft);
    }
    auto reopened = makeMaiSqliteStore(path);
    CHECK(reopened);
    if (!reopened) return;
    MaiMessage restored;
    CHECK(reopened.value()->getMessage(session, id, restored));
    CHECK(restored.parts.empty());
}

void test_new_model_draft_is_ephemeral_and_completed_history_survives() {
    TempDir temp;
    const auto path = temp.file("draft.db");
    std::string session;
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened);
        if (!opened) return;
        auto store = std::move(opened.value());
        session = MaiIdGenerator::newSessionId();
        store->putSession(makeSession(session, "draft isolation", 42));
        auto message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
        auto failed = textPart(MaiIdGenerator::newPartId(), "FAILED_PRIVATE_DRAFT");
        failed.modelDraft = true;
        message.parts.push_back(failed);
        MaiMessagePart reasoning{MaiIdGenerator::newPartId(), MaiReasoningPart{"FAILED_REASONING"},
                                 42};
        reasoning.modelDraft = true;
        message.parts.push_back(reasoning);
        message.parts.push_back(textPart(MaiIdGenerator::newPartId(), "COMMITTED_ANSWER"));
        const auto before = maiContextSourceFingerprint(session, {message}, 1);
        message.parts[0].modelDraft = false;
        CHECK(before != maiContextSourceFingerprint(session, {message}, 1));
        message.parts[0].modelDraft = true;
        store->putMessage(session, message);
        CHECK(!store->lastWriteError());
    }
    auto reopened = makeMaiSqliteStore(path);
    CHECK(reopened);
    if (!reopened) return;
    auto store = std::move(reopened.value());
    const auto history = store->listMessages(session);
    CHECK(history.size() == 1);
    if (history.empty() || history[0].parts.size() != 1) {
        CHECK(false);
        return;
    }
    CHECK(!history[0].parts[0].modelDraft);
    CHECK(history[0].text().find("FAILED_PRIVATE_DRAFT") == std::string::npos);
    const auto context = MaiContextBuilder{}.build(history, 0, 0, {}, true);
    CHECK(context.size() == 1);
    if (!context.empty()) {
        CHECK(context[0].content == "COMMITTED_ANSWER");
        CHECK(context[0].reasoning.empty());
    }
}

void test_specialist_reply_survives_reopen() {
    std::printf("-> test_specialist_reply_survives_reopen\n");
    TempDir temp;
    const std::string path = temp.file("specialist-reply.db");
    const std::string sessionId = MaiIdGenerator::newSessionId();
    const std::string taskId = MaiIdGenerator::generate("spt_");
    const std::string messageId = MaiIdGenerator::newMessageId();
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened.isOk()) return;
        auto store = std::move(opened.value());
        store->putSession(makeSession(sessionId, "owner", 1));
        MaiSpecialistTask task;
        task.id = taskId;
        task.ownerSessionId = sessionId;
        task.specialistName = "text_specialist";
        task.intent = "summarize";
        task.created = 1000;
        CHECK(!store->insertSpecialistTask(task));
        CHECK(!store->finishSpecialistTask(taskId, sessionId, MaiSpecialistTaskStatus::Succeeded,
                                           "text-only reply", "", 2000));
        const auto reserved =
            store->reserveSpecialistNotification(taskId, sessionId, messageId, 3000);
        CHECK(reserved);
    }
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened.isOk()) return;
        auto store = std::move(opened.value());
        const auto pending = store->listUnnotifiedSpecialistTasks(10);
        CHECK(pending.size() == 1);
        if (pending.size() == 1) {
            CHECK(pending[0].notificationMessageId == messageId);
            CHECK(pending[0].finalText == "text-only reply");
            CHECK(pending[0].outputPath.empty());
        }
        const auto reserved = store->reserveSpecialistNotification(
            taskId, sessionId, MaiIdGenerator::newMessageId(), 4000);
        CHECK(reserved);
        if (reserved) CHECK(reserved.value() == messageId);
        CHECK(!store->markSpecialistNotified(taskId, sessionId, messageId, 5000));
    }
    auto opened = makeMaiSqliteStore(path);
    CHECK(opened.isOk());
    if (opened.isOk()) CHECK(opened.value()->listUnnotifiedSpecialistTasks(10).empty());
}

void test_migrates_unfinished_tool_index() {
    std::printf("-> test_migrates_unfinished_tool_index\n");
    TempDir temp;
    const std::string path = temp.file("migration.db");
    const std::string sessionId = MaiIdGenerator::newSessionId();
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened.isOk()) return;
        auto store = std::move(opened.value());
        store->putSession(makeSession(sessionId, "before migration", 1));
    }

    CHECK(freezeOwnedLegacyFixture(path));
    sqlite3* database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    if (!database) return;
    CHECK(sqlite3_exec(database,
                       "DROP INDEX parts_unfinished_tool;"
                       "DROP TABLE specialist_tasks;"
                       "PRAGMA user_version=2;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);

    auto reopened = makeMaiSqliteStore(path);
    CHECK(reopened.isOk());
    if (!reopened.isOk()) return;
    MaiSession loaded;
    CHECK(reopened.value()->getSession(sessionId, loaded));
    reopened.value().reset();

    database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    if (!database) return;
    int foundIndex = 0;
    const auto countIndex = [](void* result, int, char**, char**) -> int {
        ++*static_cast<int*>(result);
        return 0;
    };
    CHECK(sqlite3_exec(database,
                       "SELECT name FROM sqlite_master WHERE type='index' "
                       "AND name='parts_unfinished_tool'",
                       countIndex, &foundIndex, nullptr) == SQLITE_OK);
    CHECK(foundIndex == 1);
    sqlite3_close(database);
}

void test_creates_parent_directory() {
    std::printf("-> test_creates_parent_directory\n");
    TempDir temp;
    // 父目录不存在。少了自动创建这一步，第一次跑的人只会看到"unable to open database file"，
    // 猜不到是目录的问题。
    const std::string path = (temp.root / "deep" / "nested" / "agent.db").u8string();
    auto opened = makeMaiSqliteStore(path);
    CHECK(opened.isOk());
    if (!opened.isOk()) std::printf("   %s\n", opened.error().message().c_str());
}

void test_bad_path_reports_error() {
    std::printf("-> test_bad_path_reports_error\n");
    CHECK(!makeMaiSqliteStore("").isOk());

    // 指到一个不是数据库的文件上——这是最常见的手误
    TempDir temp;
    const std::string path = temp.file("not-a-database.txt");
    {
        std::ofstream out(temp.root / "not-a-database.txt", std::ios::binary);
        out << "not a database, just text long enough to get past SQLite's header check "
               "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    }
    auto opened = makeMaiSqliteStore(path);
    // 关键是"明确失败"，不是返回一个用起来处处出错的半死对象
    CHECK(!opened.isOk());
    if (!opened.isOk()) CHECK(opened.error().code() == MaiErrorCode::Internal);
}

void test_message_order_follows_id_order() {
    std::printf("-> test_message_order_follows_id_order\n");
    // SQLite 那边靠 ORDER BY id 还原插入顺序，前提是 MaiIdGenerator 产出的 id 单调递增。
    // 这条用例盯着那个许诺——换 id 方案时它会先红。
    auto opened = makeMaiSqliteStore(":memory:");
    CHECK(opened.isOk());
    if (!opened.isOk()) return;
    auto store = std::move(opened.value());

    const std::string sessionId = MaiIdGenerator::newSessionId();
    store->putSession(makeSession(sessionId, "ordered", 1));

    std::vector<std::string> expected;
    for (int i = 0; i < 30; ++i) {
        MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
        expected.push_back(message.id);
        store->putMessage(sessionId, message);
    }

    const auto loaded = store->listMessages(sessionId);
    CHECK(loaded.size() == expected.size());
    if (loaded.size() != expected.size()) return;
    for (std::size_t i = 0; i < expected.size(); ++i) CHECK(loaded[i].id == expected[i]);
}

void test_non_ascii_round_trip() {
    std::printf("-> test_non_ascii_round_trip\n");
    TempDir temp;
    // 路径和内容都用非 ASCII。SQLite 的文件名参数是 UTF-8，
    // 而 MSVC 的 fs::path 会把 narrow 字符串按 ANSI 代码页解释——
    // 这两件事撞在一起，中文路径当初是让进程直接挂掉的。
    //
    // 被测数据，不是文案：这条用例测的就是非 ASCII，字节一个都不能改。
    //   \u4e2d\u6587  中文
    const std::string directory = "\u4e2d\u6587";
    const std::string path =
        (temp.root / std::filesystem::u8path(directory) / "db.sqlite").u8string();
    auto opened = makeMaiSqliteStore(path);
    CHECK(opened.isOk());
    if (!opened.isOk()) {
        std::printf("   %s\n", opened.error().message().c_str());
        return;
    }
    auto store = std::move(opened.value());

    //   \u4f60\u597d  你好
    //   \U0001F642  emoji
    const std::string body = "\u4f60\u597d \U0001F642";
    const std::string sessionId = MaiIdGenerator::newSessionId();
    MaiSession session = makeSession(sessionId, body, 1);
    session.directory = directory;
    store->putSession(session);

    MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    message.parts.push_back(textPart(MaiIdGenerator::newPartId(), body));
    store->putMessage(sessionId, message);

    MaiSession loaded;
    CHECK(store->getSession(sessionId, loaded));
    CHECK(loaded.title == body);
    CHECK(loaded.directory == directory);

    const auto messages = store->listMessages(sessionId);
    CHECK(messages.size() == 1);
    if (messages.size() == 1 && messages[0].parts.size() == 1) {
        const auto* text = std::get_if<MaiTextPart>(&messages[0].parts[0].body);
        CHECK(text && text->text == body);
    }
}

// 正文在权威日志中无损保存非法 UTF-8；对外 JSON 协议单独负责展示编码。
void test_journal_preserves_invalid_utf8_bytes() {
    std::printf("-> test_journal_preserves_invalid_utf8_bytes\n");
    TempDir temp;
    const std::string path = temp.file("utf8.db");
    const std::string invalid("\xD5\xD2", 2);
    std::string sessionId;
    std::string messageId;

    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened.isOk()) return;
        auto store = std::move(opened.value());

        sessionId = MaiIdGenerator::newSessionId();
        MaiSession session = makeSession(sessionId, invalid, 1);
        store->putSession(session);

        MaiMessage message = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::Assistant);
        messageId = message.id;
        message.parts.push_back(textPart(MaiIdGenerator::newPartId(), invalid));
        MaiMessagePart toolPart;
        toolPart.id = MaiIdGenerator::newPartId();
        MaiToolPart tool;
        tool.tool = "shell";
        tool.callId = "call_invalid";
        tool.input = invalid;
        tool.output = invalid;
        tool.error = invalid;
        tool.state = MaiToolState::Error;
        toolPart.body = std::move(tool);
        message.parts.push_back(std::move(toolPart));
        store->putMessage(sessionId, message);
    }

    auto reopened = makeMaiSqliteStore(path);
    CHECK(reopened.isOk());
    if (!reopened.isOk()) return;
    auto store = std::move(reopened.value());

    MaiSession session;
    CHECK(store->getSession(sessionId, session));
    CHECK(session.title == invalid);

    const auto messages = store->listMessages(sessionId);
    CHECK(messages.size() == 1);
    if (messages.size() != 1 || messages[0].id != messageId || messages[0].parts.size() != 2)
        return;
    const auto* text = std::get_if<MaiTextPart>(&messages[0].parts[0].body);
    CHECK(text != nullptr);
    if (text == nullptr) return;
    CHECK(text->text == invalid);

    const auto* tool = std::get_if<MaiToolPart>(&messages[0].parts[1].body);
    CHECK(tool != nullptr);
    if (tool == nullptr) return;
    CHECK(tool->input == invalid);
    CHECK(tool->output == invalid);
    CHECK(tool->error == invalid);
}

void test_v8_checkpoint_migrates_without_changing_original_source() {
    std::printf("-> v8 whole-message checkpoint survives the additive v9 migration\n");
    TempDir temp;
    const auto path = temp.file("context-v8.sqlite");
    auto opened = makeMaiSqliteStore(path);
    CHECK(opened);
    if (!opened) return;
    auto store = std::move(opened.value());
    const auto id = MaiIdGenerator::newSessionId();
    store->putSession(makeSession(id, "v8 checkpoint", 1));
    auto source = makeMessage(MaiIdGenerator::newMessageId(), MaiRole::User);
    source.parts.push_back(textPart(MaiIdGenerator::newPartId(), "Original v8 source."));
    store->putMessage(id, source);
    MaiContextCheckpoint checkpoint;
    checkpoint.sessionId = id;
    checkpoint.revision = 1;
    checkpoint.sourceMessageCount = 1;
    checkpoint.firstMessageId = source.id;
    checkpoint.throughMessageId = source.id;
    checkpoint.sourceFingerprint = maiContextSourceFingerprint(id, store->listMessages(id), 1);
    checkpoint.summary = "Existing v8 summary.";
    checkpoint.references = "[]";
    CHECK(!store->advanceContextCheckpoint(id, 0, checkpoint));
    store.reset();
    CHECK(freezeOwnedLegacyFixture(path));
    sqlite3* database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    if (!database) return;
    // 用实际 v8 列集合模拟升级前的库，不使用当前新列的默认值来假装完成迁移。
    CHECK(sqlite3_exec(database,
                       "ALTER TABLE context_checkpoints DROP COLUMN partial_message_id;"
                       "ALTER TABLE context_checkpoints DROP COLUMN partial_part_count;"
                       "ALTER TABLE context_checkpoints DROP COLUMN through_part_id;"
                       "ALTER TABLE context_checkpoints DROP COLUMN partial_source_fingerprint;"
                       "ALTER TABLE context_checkpoints DROP COLUMN preserved_user_message_id;"
                       "PRAGMA user_version=8;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    opened = makeMaiSqliteStore(path);
    CHECK(opened);
    if (!opened) return;
    store = std::move(opened.value());
    MaiContextCheckpoint migrated;
    CHECK(store->getContextCheckpoint(id, migrated));
    CHECK(migrated.revision == checkpoint.revision);
    CHECK(migrated.summary == checkpoint.summary);
    CHECK(migrated.sourceFingerprint == checkpoint.sourceFingerprint);
    CHECK(migrated.partialMessageId.empty() && migrated.partialPartCount == 0);
    CHECK(maiContextCheckpointMatches(migrated, id, store->listMessages(id)));
    MaiMessage raw;
    CHECK(store->getMessage(id, source.id, raw) && raw.text() == source.text());
}

// v9 旧库升级只追加 effort，保留原模型、历史和检查点；重启后各会话选择独立。
void test_session_effort_survives_reopen_and_v9_migration() {
    TempDir temp;
    const auto path = temp.file("session-effort.db");
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened) return;
        auto first = makeSession("ses_effort_a", "A", 10);
        first.reasoningEffort = "low";
        auto second = makeSession("ses_effort_b", "B", 20);
        second.model = "deepseek-v4-pro";
        second.reasoningEffort = "max";
        opened.value()->putSession(first);
        opened.value()->putSession(second);
    }
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened) return;
        MaiSession first, second;
        CHECK(opened.value()->getSession("ses_effort_a", first));
        CHECK(opened.value()->getSession("ses_effort_b", second));
        CHECK(first.model == "glm-5.3" && first.reasoningEffort == "low");
        CHECK(second.model == "deepseek-v4-pro" && second.reasoningEffort == "max");
    }
    CHECK(freezeOwnedLegacyFixture(path));
    sqlite3* database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    CHECK(sqlite3_exec(database,
                       "ALTER TABLE sessions DROP COLUMN reasoning_effort;"
                       "PRAGMA user_version=9;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    auto migrated = makeMaiSqliteStore(path);
    CHECK(migrated.isOk());
    if (!migrated) return;
    MaiSession first, second;
    CHECK(migrated.value()->getSession("ses_effort_a", first));
    CHECK(migrated.value()->getSession("ses_effort_b", second));
    CHECK(first.model == "glm-5.3" && first.reasoningEffort.empty());
    CHECK(second.model == "deepseek-v4-pro" && second.reasoningEffort.empty());
}

}  // namespace

void test_turn_outcomes_survive_storage_and_recover_without_replay() {
    TempDir temp;
    const auto path = temp.file("turn-outcomes.db");
    for (int kind = 0; kind != 2; ++kind) {
        auto opened = kind == 0 ? MaiResult<std::unique_ptr<MaiSessionStore>>(makeMaiMemoryStore())
                                : makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened) continue;
        auto store = std::move(opened.value());
        store->putSession(makeSession("ses_turn", "owned", 1));
        MaiMessage initial;
        initial.id = "msg_turn_initial";
        initial.role = MaiRole::Assistant;
        initial.created = 1;
        initial.turnId = initial.id;
        initial.turnOutcome = MaiTurnOutcome{initial.id, MaiTurnStatus::Running, {}, 0, {}};
        initial.parts.push_back({"prt_context_body", MaiTextPart{"owned body stays unchanged"}, 1});
        store->putMessage("ses_turn", initial);
        MaiContextStatus context;
        context.phase = MaiContextPhase::Summarizing;
        context.before = {7900, false};
        context.windowTokens = 8192;
        context.inputBudgetTokens = 7782;
        CHECK(!store->updateTurnContext("ses_turn", initial.id, context));
        MaiMessage read;
        CHECK(store->getMessage("ses_turn", initial.id, read));
        CHECK(read.turnOutcome.has_value());
        CHECK(read.turnId == initial.id);
        CHECK(read.text() == "owned body stays unchanged");
        CHECK(read.turnOutcome && read.turnOutcome->context);
        const auto metadata = store->readTurnMetadata("ses_turn", initial.id);
        CHECK(metadata.isOk());
        if (metadata) {
            CHECK(metadata.value().parts.empty());
            CHECK(metadata.value().turnOutcome && metadata.value().turnOutcome->context);
        }
        const auto page = store->listMessagesPage("ses_turn", {}, 5);
        CHECK(page.size() == 1);
        if (!page.empty()) CHECK(page[0].turnOutcome.has_value());
        // 文本请求中断也须有终态，不依赖存在 Pending/Running 工具；不产生模型重放。
        store->recoverInterruptedTools("owned process interruption", 10);
        CHECK(store->getMessage("ses_turn", initial.id, read));
        CHECK(read.turnOutcome.has_value());
        if (read.turnOutcome) {
            CHECK(read.turnOutcome->status == MaiTurnStatus::Interrupted);
            CHECK(read.turnOutcome->completed == 10);
            CHECK(read.turnOutcome->error.code() == MaiErrorCode::Canceled);
            CHECK(read.turnOutcome->context.has_value());
            if (read.turnOutcome->context) {
                CHECK(read.turnOutcome->context->phase == MaiContextPhase::Interrupted);
                CHECK(read.turnOutcome->context->windowTokens == 8192);
            }
        }
        initial.completed = 12;
        initial.turnOutcome = MaiTurnOutcome{initial.id,
                                             MaiTurnStatus::Failed,
                                             "msg_turn_tail",
                                             12,
                                             {MaiErrorCode::Network, "owned failed response"}};
        context.phase = MaiContextPhase::Ready;
        context.after = {1000, false};
        context.originalUserMessages = 4;
        context.retainedUserMessages = 3;
        initial.turnOutcome->context = context;
        store->putMessage("ses_turn", initial);
        MaiMessage tail;
        tail.id = "msg_turn_tail";
        tail.role = MaiRole::Assistant;
        tail.created = 3;
        tail.completed = 12;
        tail.turnId = initial.id;
        store->putMessage("ses_turn", tail);
        if (kind == 1) {
            store.reset();
            auto reopened = makeMaiSqliteStore(path);
            CHECK(reopened.isOk());
            if (!reopened) continue;
            store = std::move(reopened.value());
        }
        CHECK(store->getMessage("ses_turn", initial.id, read));
        CHECK(read.turnOutcome.has_value());
        if (read.turnOutcome) {
            CHECK(read.turnOutcome->status == MaiTurnStatus::Failed);
            CHECK(read.turnOutcome->resultMessageId == tail.id);
            CHECK(read.turnOutcome->error.code() == MaiErrorCode::Network);
            CHECK(read.turnOutcome->error.message() == "owned failed response");
            CHECK(read.turnOutcome->context.has_value());
            if (read.turnOutcome->context) {
                CHECK(read.turnOutcome->context->phase == MaiContextPhase::Ready);
                CHECK(read.turnOutcome->context->after.tokens == 1000);
                CHECK(read.turnOutcome->context->retainedUserMessages == 3);
            }
        }
        CHECK(store->getMessage("ses_turn", tail.id, read));
        CHECK(read.turnId == initial.id);
        CHECK(!read.turnOutcome);
        // 恢复导入顺序不等于消息时序；最新未知 assistant 不能因随后写入旧消息而被跳过。
        MaiMessage unknown;
        unknown.id = "msg_z_unknown";
        unknown.role = MaiRole::Assistant;
        store->putMessage("ses_turn", unknown);
        auto older = initial;
        older.id = "msg_a_older";
        older.parts.clear();
        older.turnId = older.id;
        older.turnOutcome->turnId = older.id;
        store->putMessage("ses_turn", older);
        const auto latestMetadata = store->readTurnMetadata("ses_turn", {});
        CHECK(latestMetadata.isOk());
        if (latestMetadata) CHECK(latestMetadata.value().id == unknown.id);
        CHECK(!store->lastWriteError());
    }
}

void test_v13_turn_migration_keeps_legacy_outcomes_unknown() {
    TempDir temp;
    const auto path = temp.file("v13-turns.db");
    {
        auto opened = makeMaiSqliteStore(path);
        CHECK(opened.isOk());
        if (!opened) return;
        opened.value()->putSession(makeSession("ses_legacy", "owned", 1));
        MaiMessage message;
        message.id = "msg_legacy";
        message.role = MaiRole::Assistant;
        message.completed = 7;
        message.parts.push_back({"prt_legacy", MaiTextPart{"owned original"}, 1});
        opened.value()->putMessage("ses_legacy", message);
    }
    CHECK(freezeOwnedLegacyFixture(path));
    sqlite3* database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    if (!database) return;
    // 构造真实缺列的 v13；不能拿已有新列、只降低版本号来代替迁移验收。
    CHECK(sqlite3_exec(database,
                       "ALTER TABLE messages DROP COLUMN turn_state;PRAGMA user_version=13;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    {
        auto migrated = makeMaiSqliteStore(path);
        CHECK(migrated.isOk());
        if (!migrated) return;
        MaiMessage message;
        CHECK(migrated.value()->getMessage("ses_legacy", "msg_legacy", message));
        CHECK(message.text() == "owned original");
        CHECK(message.completed == 7);
        CHECK(message.turnId.empty());
        CHECK(!message.turnOutcome);
    }
    // 列已存在但版本号较旧，使用另一份未迁移旧源验证，不将正式索引降级。
    TempDir existingColumnFixture;
    const auto existingPath = existingColumnFixture.file("v13-existing-column.db");
    CHECK(sqlite3_open(existingPath.c_str(), &database) == SQLITE_OK);
    CHECK(sqlite3_exec(database, kMaiLegacySessionSchemaV15, nullptr, nullptr, nullptr) ==
          SQLITE_OK);
    CHECK(sqlite3_exec(database,
                       "INSERT INTO sessions(id) VALUES('ses_legacy');INSERT INTO "
                       "messages(id,session_id,role,completed) "
                       "VALUES('msg_legacy','ses_legacy',1,7);PRAGMA user_version=13;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    CHECK(makeMaiSqliteStore(existingPath).isOk());
}

void test_turn_metadata_does_not_hide_a_failed_terminal_write() {
    TempDir temp;
    const auto path = temp.file("turn-write-failure.db");
    auto opened = makeMaiSqliteStore(path);
    CHECK(opened.isOk());
    if (!opened) return;
    auto* store = opened.value().get();
    MaiAgent agent(std::move(opened.value()), nullptr);
    const auto session = agent.submit(MaiCreateSession{"", "owned", ""});
    CHECK(session.isOk());
    if (!session) return;
    MaiMessage initial;
    initial.id = "msg_owned_failed_write";
    initial.role = MaiRole::Assistant;
    initial.turnId = initial.id;
    initial.turnOutcome = MaiTurnOutcome{initial.id};
    store->putMessage(session.value(), initial);
    sqlite3* database = nullptr;
    CHECK(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    CHECK(sqlite3_exec(database,
                       "CREATE TRIGGER reject_owned_write BEFORE INSERT ON messages "
                       "BEGIN SELECT RAISE(FAIL,'owned write failure'); END;",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(database);
    initial.completed = 9;
    initial.turnOutcome->completed = 9;
    initial.turnOutcome->status = MaiTurnStatus::Completed;
    store->putMessage(session.value(), initial);
    CHECK(store->lastWriteError().hasError());
    CHECK(store->readTurnMetadata(session.value(), {}).isOk());
    const auto result = agent.getTurnOutcome(session.value());
    CHECK(!result);
    CHECK(result.error().code() == MaiErrorCode::Internal);
}

void test_fixed_tool_model_output() {
    TempDir temp;
    const auto path = temp.file("fixed-model-output.db");
    for (int backend = 0; backend != 2; ++backend) {
        auto opened = backend == 0
                          ? MaiResult<std::unique_ptr<MaiSessionStore>>(makeMaiMemoryStore())
                          : makeMaiSqliteStore(path);
        CHECK(opened);
        if (!opened) continue;
        auto store = std::move(opened.value());
        const std::string session = "ses_fixed";
        store->putSession(makeSession(session, "owned", 1));
        store->putSession(makeSession("ses_other", "owned", 1));
        MaiMessage message;
        message.id = "msg_fixed";
        message.role = MaiRole::Assistant;
        MaiToolPart tool;
        tool.tool = "owned";
        tool.callId = "call_fixed";
        tool.output = "Original returned bytes";
        tool.state = MaiToolState::Completed;
        tool.modelOutputVersion = 1;
        message.parts.push_back({"prt_fixed", tool, 1});
        MaiToolPart legacy = tool;
        legacy.modelOutputVersion = 0;
        message.parts.push_back({"prt_legacy", legacy, 1});
        store->putMessage(session, message);
        MaiToolModelOutputKey key{session, message.id, "prt_fixed", "owned-model",
                                  "owned-source-v1"};
        std::string fixed = "Fixed wrapper including ";
        fixed.push_back(0);
        fixed += " embedded byte";
        CHECK(store->getToolModelOutput(key).error().code() == MaiErrorCode::NotFound);
        auto saved = store->saveToolModelOutput(key, fixed);
        CHECK(saved && saved.value() == fixed);
        auto duplicate = store->saveToolModelOutput(key, "Later smaller wrapper");
        CHECK(duplicate && duplicate.value() == fixed);
        auto read = store->getToolModelOutput(key);
        CHECK(read && read.value() == fixed);
        auto wrong = key;
        wrong.sessionId = "ses_other";
        CHECK(!store->saveToolModelOutput(wrong, "Cross-session"));
        CHECK(store->getToolModelOutput(wrong).error().code() == MaiErrorCode::NotFound);
        wrong = key;
        wrong.model = "other-model";
        CHECK(store->getToolModelOutput(wrong).error().code() == MaiErrorCode::NotFound);
        wrong = key;
        wrong.sourceFingerprint = "changed-source";
        CHECK(store->getToolModelOutput(wrong).error().code() == MaiErrorCode::NotFound);
        auto contested = key;
        contested.sourceFingerprint = "concurrent-source";
        std::vector<std::string> winners(8);
        std::vector<std::thread> writers;
        for (std::size_t index = 0; index < winners.size(); ++index)
            writers.emplace_back([&, index] {
                const auto result =
                    store->saveToolModelOutput(contested, "candidate-" + std::to_string(index));
                if (result) winners[index] = result.value();
            });
        for (auto& writer : writers) writer.join();
        CHECK(!winners.front().empty());
        for (const auto& winner : winners) CHECK(winner == winners.front());
        // 原始快照会按 64 MiB 会话配额淘汰；已发送正文属于独立的不可变记录。
        MaiToolOutputRecord capture;
        capture.sessionId = session;
        capture.messageId = message.id;
        capture.partId = "prt_fixed";
        capture.callId = tool.callId;
        capture.text.assign(kMaiToolOutputMaxBytes, 'x');
        for (int index = 0; index != 5; ++index) {
            capture.id = "out_fixed_eviction_" + std::to_string(index);
            capture.created = 100 + index;
            CHECK(!store->putToolOutput(capture));
        }
        MaiToolOutputQuery query;
        query.outputId = "out_fixed_eviction_0";
        CHECK(store->readToolOutput(session, query).error().code() == MaiErrorCode::NotFound);
        read = store->getToolModelOutput(key);
        CHECK(read && read.value() == fixed);
        // Ordinary part updates append a sibling without rewriting the fixed sidecar.
        message.parts.push_back({"prt_later", MaiTextPart{"Later observation"}, 2});
        store->putMessage(session, message);
        if (backend != 0) {
            store.reset();
            auto reopened = makeMaiSqliteStore(path);
            CHECK(reopened);
            if (!reopened) continue;
            store = std::move(reopened.value());
        }
        read = store->getToolModelOutput(key);
        CHECK(read && read.value() == fixed);
        MaiMessage restored;
        CHECK(store->getMessage(session, message.id, restored));
        CHECK(restored.parts.size() == 3);
        if (restored.parts.size() == 3) {
            // SQLite 按稳定片段 ID 重放，内存后端保留插入顺序；归属必须按 ID 核对。
            bool foundFixed = false, foundLegacy = false;
            for (const auto& part : restored.parts) {
                if (part.id != "prt_fixed" && part.id != "prt_legacy") continue;
                const auto* restoredTool = std::get_if<MaiToolPart>(&part.body);
                CHECK(restoredTool);
                if (!restoredTool) continue;
                if (part.id == "prt_fixed") {
                    foundFixed = true;
                    CHECK(restoredTool->modelOutputVersion == 1);
                    CHECK(restoredTool->output == tool.output);
                    CHECK(!restoredTool->execution);
                } else {
                    foundLegacy = true;
                    CHECK(restoredTool->modelOutputVersion == 0);
                }
            }
            CHECK(foundFixed && foundLegacy);
        }
        CHECK(store->clearMessages(session));
        CHECK(store->getToolModelOutput(key).error().code() == MaiErrorCode::NotFound);
        store->putMessage(session, message);
        saved = store->saveToolModelOutput(key, "New after clear");
        CHECK(saved && saved.value() == "New after clear");
        message.parts.erase(message.parts.begin());
        store->putMessage(session, message);
        CHECK(store->getToolModelOutput(key).error().code() == MaiErrorCode::NotFound);
        message.parts.insert(message.parts.begin(), {"prt_fixed", tool, 1});
        store->putMessage(session, message);
        saved = store->saveToolModelOutput(key, "New after part removal");
        CHECK(saved && saved.value() == "New after part removal");
        CHECK(store->removeSession(session));
        CHECK(store->getToolModelOutput(key).error().code() == MaiErrorCode::NotFound);
    }
}

// 每次消费都重新取得同一后端的 stamp；第二个标准 store 写 JSONL+投影，
// 即使 ID/条数/时间不变，也不能命中预读前的正文。未知后端不伪造稳定值。
static void test_read_stamp_guards_standard_external_revisions() {
    auto memory = makeMaiMemoryStore();
    const auto unsupported = memory->readStamp({"owned"});
    CHECK(unsupported && !unsupported.value());
    const auto ephemeral = makeMaiSqliteStore(":memory:");
    CHECK(ephemeral);
    if (ephemeral) {
        const auto value = ephemeral.value()->readStamp({"owned"});
        CHECK(value && !value.value());
    }
    TempDir directory;
    const auto path = directory.file("read-stamp.db");
    {
        auto seed = makeMaiSqliteStore(path);
        CHECK(seed);
        if (!seed) return;
        MaiSession session;
        session.id = "stamp-session";
        session.directory = directory.root.u8string();
        seed.value()->putSession(session);
        MaiMessage message;
        message.id = "stamp-message";
        message.role = MaiRole::Assistant;
        message.created = message.completed = 1;
        message.parts.push_back({"stamp-part", MaiTextPart{"before"}, 1});
        seed.value()->putMessage(session.id, message);
        CHECK(!seed.value()->lastWriteError());
    }
    auto opened = makeMaiSqliteStore(path);
    auto second = makeMaiSqliteStore(path);
    CHECK(opened && second);
    if (!opened || !second) return;
    auto& store = *opened.value();
    auto first = store.readStamp({"stamp-session"});
    CHECK(first && first.value());
    if (!first || !first.value()) return;
    const auto again = store.readStamp({"stamp-session", "stamp-session"});
    CHECK(again && again.value() && *again.value() == *first.value());
    const auto other = second.value()->readStamp({"stamp-session"});
    CHECK(other && other.value() && *other.value() != *first.value());
    MaiMessage changed;
    CHECK(second.value()->getMessage("stamp-session", "stamp-message", changed));
    std::get<MaiTextPart>(changed.parts.front().body).text = "external-revision";
    second.value()->putMessage("stamp-session", changed);
    CHECK(!second.value()->lastWriteError());
    const auto external = store.readStamp({"stamp-session"});
    CHECK(external && external.value() && *external.value() != *first.value());
    MaiMessage current;
    CHECK(store.getMessage("stamp-session", "stamp-message", current));
    CHECK(std::get<MaiTextPart>(current.parts.front().body).text == "external-revision");
    const auto stable = store.readStamp({"stamp-session"});
    CHECK(stable && stable.value() && *stable.value() == *external.value());
    std::get<MaiTextPart>(changed.parts.front().body).text = "own-revision";
    store.putMessage("stamp-session", changed);
    const auto own = store.readStamp({"stamp-session"});
    CHECK(own && own.value() && *own.value() != *stable.value());
    store.clearMessages("stamp-session");
    const auto cleared = store.readStamp({"stamp-session"});
    CHECK(cleared && cleared.value() && *cleared.value() != *own.value());
    CHECK(store.listMessages("stamp-session").empty());
    const auto unknown = store.readStamp({"missing-session"});
    CHECK(!unknown);
    CHECK(store.lastReadError());
}

int main(int argc, char** argv) {
    test_fixed_tool_model_output();
    if (argc == 2 && std::string(argv[1]) == "--fixed-model-output") return failures ? 1 : 0;
    test_live_draft_survives_newer_durable_inputs();
    test_new_model_draft_is_ephemeral_and_completed_history_survives();
    test_turn_outcomes_survive_storage_and_recover_without_replay();
    test_v13_turn_migration_keeps_legacy_outcomes_unknown();
    test_turn_metadata_does_not_hide_a_failed_terminal_write();
    if (argc == 2 && std::string(argv[1]) == "--turn-outcomes") return failures ? 1 : 0;
    test_continuation_fingerprint_preserves_legacy_hashes();
    std::printf("-> contract: memory store\n");
    {
        auto store = makeMaiMemoryStore();
        runContract(*store, "memory");
    }

    std::printf("-> contract: sqlite (:memory:, full SQL path, no disk)\n");
    {
        auto opened = makeMaiSqliteStore(":memory:");
        CHECK(opened.isOk());
        if (opened.isOk()) {
            auto store = std::move(opened.value());
            runContract(*store, "sqlite");
        }
    }

    std::printf("-> contract: sqlite (real file)\n");
    {
        TempDir temp;
        auto opened = makeMaiSqliteStore(temp.file("contract.db"));
        CHECK(opened.isOk());
        if (opened.isOk()) {
            auto store = std::move(opened.value());
            runContract(*store, "sqlite-file");
        }
    }

    test_v8_checkpoint_migrates_without_changing_original_source();
    test_session_effort_survives_reopen_and_v9_migration();
    test_continuation_survives_reopen();
    test_continuation_v12_migration_preserves_history();
    test_survives_reopen();
    test_specialist_reply_survives_reopen();
    test_migrates_unfinished_tool_index();
    test_creates_parent_directory();
    test_bad_path_reports_error();
    test_message_order_follows_id_order();
    test_non_ascii_round_trip();
    test_journal_preserves_invalid_utf8_bytes();
    test_read_stamp_guards_standard_external_revisions();

    if (failures) {
        std::printf("\n%d checks failed\n", failures);
        return 1;
    }
    std::printf("\nstore tests passed\n");
    return 0;
}
