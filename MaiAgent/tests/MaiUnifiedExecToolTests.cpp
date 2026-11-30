// 文件作用：按 Codex 0.172 的公开参数和输出契约验证命令工具，不调用真实模型或用户数据。
#include <cstdio>
#include <chrono>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

#include <json.hpp>

#include "MaiFilePath.h"
#include "MaiFileSystem.h"
#include "MaiExecCommandTool.h"
#include "MaiIdGenerator.h"
#include "MaiProcess.h"
#include "MaiShellSessionManager.h"
#include "MaiShellEnvironment.h"
#include "MaiTool.h"

namespace {
using json = nlohmann::json;
int failures = 0;
std::string executable;
#define CHECK(value)                                        \
    do {                                                    \
        if (!(value)) {                                     \
            std::printf("FAIL %d: %s\n", __LINE__, #value); \
            ++failures;                                     \
        }                                                   \
    } while (0)

struct Workspace {
    MaiFilePath path = MaiFileSystem::temporaryDirectory().append(
        MaiFilePath::fromUtf8("mai-unified-exec-" + MaiIdGenerator::generate("test")));
    Workspace() {
        CHECK(!MaiFileSystem::createDirectories(path));
    }
    ~Workspace() {
        MaiFileSystem::removeRecursively(path);
    }
    MaiToolContext context() const {
        MaiToolContext value;
        value.root = path.toUtf8();
        value.sessionId = "owned-exec-session";
        return value;
    }
};

json object(const MaiToolResult& result) {
    CHECK(!result.hasError());
    auto value = json::parse(result.output(), nullptr, false);
    CHECK(value.is_object());
    return value.is_object() ? value : json::object();
}

void test_catalog_and_schema() {
    MaiToolRegistry registry;
    registerMaiBuiltinTools(registry);
    CHECK(!registry.find("shell"));
    CHECK(!registry.find("shell_input"));
    auto* exec = registry.find("exec_command");
    auto* input = registry.find("write_stdin");
    CHECK((exec != nullptr) == maiIsProcessExecutionSupported());
    CHECK((input != nullptr) == maiIsProcessExecutionSupported());
    if (!exec || !input) return;
    const auto spec = json::parse(exec->parametersSchema());
    CHECK(spec["required"] == json::array({"cmd"}));
    CHECK(!spec["properties"].contains("command"));
    CHECK(!spec["properties"].contains("timeout_ms"));
    CHECK(spec["properties"]["tty"]["type"] == "boolean");
    const auto stdinSpec = json::parse(input->parametersSchema());
    CHECK(stdinSpec["required"] == json::array({"session_id"}));
    CHECK(stdinSpec["properties"]["session_id"]["type"] == "integer");
    CHECK(!stdinSpec["properties"].contains("terminate"));
}

void test_completed_shape_and_no_footer() {
    if (!maiIsProcessExecutionSupported()) return;
    Workspace workspace;
    MaiToolRegistry registry;
    registerMaiBuiltinTools(registry);
    auto* exec = registry.find("exec_command");
    auto* input = registry.find("write_stdin");
    if (!exec || !input) return;
    const json args{{"cmd", "echo owned-unified-exec"}, {"login", false}};
    const auto result = exec->execute(args.dump(), workspace.context());
    const auto value = object(result);
    CHECK(value.contains("chunk_id") && value["chunk_id"].is_string());
    CHECK(value.contains("wall_time_seconds") && value["wall_time_seconds"].is_number());
    CHECK(value.value("exit_code", -999) == 0);
    CHECK(!value.contains("session_id"));
    CHECK(value.value("output", "").find("owned-unified-exec") != std::string::npos);
    CHECK(value.size() == 4);
    CHECK(result.output().find("shell_result") == std::string::npos);
    CHECK(result.execution() && result.execution()->exitCode == 0);
    CHECK(exec->execute(R"({"command":"echo legacy"})", workspace.context()).hasError());
    CHECK(exec->execute(R"({"cmd":"echo legacy","timeout_ms":120000})", workspace.context())
              .hasError());
    for (const auto& id : {json("1"), json(0), json(-1), json(1.5), json(2147483648ULL)}) {
        CHECK(input->execute(json{{"session_id", id}}.dump(), workspace.context()).hasError());
    }
    registry.closeSession(workspace.context().sessionId);
}

void test_preview_budget_and_typed_validation() {
    if (!maiIsProcessExecutionSupported()) return;
    Workspace workspace;
    MaiToolRegistry registry;
    registerMaiBuiltinTools(registry);
    auto* exec = registry.find("exec_command");
    if (!exec) return;
    const auto command = "echo HEAD-" + std::string(4096, 'x') + "-TAIL";
    for (const int budget : {0, 1, 4, 128}) {
        const auto result = exec->execute(
            json{{"cmd", command}, {"login", false}, {"max_output_tokens", budget}}.dump(),
            workspace.context());
        const auto value = object(result);
        CHECK(value.value("output", "").size() <= static_cast<std::size_t>(budget) * 4);
        CHECK(value.value("original_token_count", 0) >= 1024);
        CHECK(value.value("output_unavailable", false));
        CHECK(!value.contains("output_id"));
        CHECK(result.execution() && result.execution()->outputId.empty());
        CHECK(result.output().find("pipeline_status_note") == std::string::npos);
    }
    for (const auto& value : {json(-1), json(true), json(2.5), json("100")}) {
        CHECK(exec->execute(json{{"cmd", "echo invalid"}, {"yield_time_ms", value}}.dump(),
                            workspace.context())
                  .hasError());
    }
    const auto oversized =
        exec->execute(json{{"cmd", "echo bounded"},
                           {"login", false},
                           {"yield_time_ms", std::numeric_limits<std::uint64_t>::max()},
                           {"max_output_tokens", std::numeric_limits<std::uint64_t>::max()}}
                          .dump(),
                      workspace.context());
    if (oversized.hasError())
        std::printf("oversized owned request: %s\n", oversized.error().message().c_str());
    CHECK(object(oversized).value("exit_code", -1) == 0);
    registry.closeSession(workspace.context().sessionId);
}

void test_default_empty_poll_waits_for_background_bound(bool talkative) {
    if (!maiIsProcessExecutionSupported()) return;
    Workspace workspace;
    auto manager = std::make_shared<MaiShellSessionManager>();
    MaiShellSessionOptions options;
    options.workdir = workspace.path.toUtf8();
    options.login = false;
#if defined(_WIN32)
    options.shell = "powershell";
    options.command = "& '" + executable + "' " +
                      (talkative ? "--owned-talkative-child" : "--owned-silent-child");
#else
    options.command =
        "'" + executable + "' " + (talkative ? "--owned-talkative-child" : "--owned-silent-child");
#endif
    const auto id = manager->start(workspace.context().sessionId, options);
    CHECK(id);
    if (!id) return;
    auto input = makeMaiWriteStdinTool(manager);
    const auto began = std::chrono::steady_clock::now();
    const auto result =
        input->execute(json{{"session_id", std::stoi(id.value())}}.dump(), workspace.context());
    const auto seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    CHECK(seconds >= 4.8 && seconds < 8.0);
    CHECK(object(result).value("session_id", 0) == std::stoi(id.value()));
    manager->stopOwner(workspace.context().sessionId);
}

void test_windows_powershell_pipeline_variables_and_nested_interpreters() {
#if defined(_WIN32)
    Workspace workspace;
    const auto resolved = maiResolveShellEnvironment();
    CHECK(resolved && resolved.value().type == MaiShellType::PowerShell);
    if (!resolved || resolved.value().type != MaiShellType::PowerShell) return;
    MaiToolRegistry registry;
    registerMaiBuiltinTools(registry);
    auto* exec = registry.find("exec_command");
    CHECK(exec);
    if (!exec) return;
    // 与现场使用同样的 $_ 管道/计算属性；合成数据不读取用户磁盘或文件。
    const std::string script =
        R"PS([pscustomobject]@{DriveType=3;Size=2147483648;FreeSpace=1073741824} | Where-Object {$_.DriveType -eq 3} | Select-Object @{n='TotalGB';e={[math]::Round($_.Size/1GB,1)}},@{n='FreeGB';e={[math]::Round($_.FreeSpace/1GB,1)}},@{n='UsedPct';e={[math]::Round(($_.Size-$_.FreeSpace)/$_.Size*100,1)}} | ConvertTo-Json -Compress)PS";
    const auto run = [&](const std::string& command, const std::string& shell) {
        json args{{"cmd", command}, {"login", false}, {"max_output_tokens", 2048}};
        if (!shell.empty()) args["shell"] = shell;
        return object(exec->execute(args.dump(), workspace.context()));
    };
    const auto checkValues = [&](const json& result) {
        CHECK(result.value("exit_code", -999) == 0);
        const auto value = json::parse(result.value("output", ""), nullptr, false);
        CHECK(value.is_object());
        if (!value.is_object()) return;
        CHECK(value.value("TotalGB", 0.0) == 2.0);
        CHECK(value.value("FreeGB", 0.0) == 1.0);
        CHECK(value.value("UsedPct", 0.0) == 50.0);
    };
    checkValues(run(script, ""));
    const std::string nested = "powershell -NoProfile -Command \"" + script + "\"";
    const auto broken = run(nested, "");
    CHECK(broken.value("exit_code", 0) != 0);
    CHECK(broken.value("output", "").find(".Size/1GB") != std::string::npos);
    std::printf("Owned nested PowerShell result: %s\n", broken.dump().c_str());
    // 显式 cmd 不解释 $；同一嵌套正文正常输出，定位丢失发生在外层 PowerShell 展开。
    checkValues(run(nested, "cmd"));
    // 如确需子 PowerShell，外层单引号按原生规则保留正文，并转义其中的单引号。
    std::string literal = "'";
    for (const char ch : script) literal += ch == '\'' ? "''" : std::string(1, ch);
    literal += "'";
    checkValues(run("powershell -NoProfile -Command " + literal, "powershell"));
    registry.closeSession(workspace.context().sessionId);
#endif
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && (std::string(argv[1]) == "--owned-silent-child" ||
                      std::string(argv[1]) == "--owned-talkative-child")) {
        if (std::string(argv[1]) == "--owned-talkative-child") {
            std::cout << "owned-first-chunk\n" << std::flush;
        }
        std::this_thread::sleep_for(std::chrono::seconds(12));
        return 0;
    }
    executable = MaiFileSystem::resolve(MaiFilePath::fromUtf8(argv[0])).toUtf8();
    if (argc == 2 && std::string(argv[1]) == "--powershell-variable-boundary-only") {
        test_windows_powershell_pipeline_variables_and_nested_interpreters();
        std::printf("PowerShell variable boundary failures: %d\n", failures);
        return failures == 0 ? 0 : 1;
    }
    test_catalog_and_schema();
    test_completed_shape_and_no_footer();
    test_preview_budget_and_typed_validation();
    test_windows_powershell_pipeline_variables_and_nested_interpreters();
    test_default_empty_poll_waits_for_background_bound(false);
    test_default_empty_poll_waits_for_background_bound(true);
    std::printf("Unified exec protocol failures: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
