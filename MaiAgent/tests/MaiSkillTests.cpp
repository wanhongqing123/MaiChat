// 文件作用：验证技能发现、显式选择、延迟读取与模型入口的共同契约。
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "MaiApplyPatchTool.h"
#include "MaiFileSystem.h"
#include "MaiBuiltinSkills.h"
#include "MaiModelClient.h"
#include "MaiSkillManager.h"
#include "MaiSkillTool.h"

static int failures = 0;
#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                     \
        }                                                                   \
    } while (0)

namespace {
MaiFilePath child(const MaiFilePath& path, const std::string& name) {
    return path.append(MaiFilePath::fromUtf8(name));
}

void writeSkill(const MaiFilePath& directory, const std::string& text) {
    CHECK(!MaiFileSystem::createDirectories(directory));
    CHECK(!MaiFileSystem::writeFile(child(directory, "SKILL.md"), text));
}

// Builtins use the normal catalog/read contracts and never populate a user directory.
void testBundledSkills(const MaiFilePath& root) {
    auto manager = std::make_shared<MaiSkillManager>();
    MaiSkillManagerOptions options;
    const auto plain = manager->snapshot(options);
    CHECK(plain && plain.value().skills().empty());
    options.includeBuiltinSkills = true;
    const auto catalog = manager->snapshot(options);
    CHECK(catalog.isOk());
    if (!catalog) return;
    CHECK(catalog.value().skills().size() == maiBuiltinSkillResources().size());
    CHECK(catalog.value().skills().size() == 6);
    CHECK(catalog.value().errors().empty());
    MaiSkillManager other;
    for (const auto& resource : maiBuiltinSkillResources()) {
        const std::string name(resource.name);
        const auto read = manager->read(catalog.value(), "builtin:" + name);
        CHECK(read.isOk());
        if (read) {
            CHECK(read.value().contents == resource.contents);
            CHECK(read.value().metadata.scope == MaiSkillScope::Builtin);
            CHECK(read.value().metadata.description == resource.description);
            CHECK(manager->readCurrent(catalog.value(), name).isOk());
            CHECK(!other.read(catalog.value(), read.value().metadata.id));
        }
    }
    auto tool = makeMaiSkillTool(manager, catalog.value());
    const auto result = tool->execute(R"({"skill":"builtin:builtin-media"})", {});
    CHECK(!result.hasError());
    CHECK(result.output().find("filter=scale") != std::string::npos);
    CHECK(result.output().find("Local media workflows") != std::string::npos);
    CHECK(!manager->read(catalog.value(), "builtin:builtin-media/../builtin-agent"));
    options.maxBodyBytes = 64;
    const auto small = manager->snapshot(options);
    CHECK(small && !manager->read(small.value(), "builtin:builtin-media"));
    options.maxBodyBytes = 256 * 1024;
    options.maxDiscoveredSkills = 2;
    const auto capped = manager->snapshot(options);
    CHECK(capped && capped.value().skills().size() == 2);
    CHECK(capped && !capped.value().errors().empty());
    options.maxDiscoveredSkills = 2048;
    options.homeDirectory = child(root, "builtin-user");
    const auto userDir = child(options.homeDirectory, ".agents/skills/builtin-media");
    const std::string userBody =
        "---\nname: builtin-media\ndescription: Personal guide\n---\nKEEP USER BODY\n";
    writeSkill(userDir, userBody);
    const auto duplicate = manager->snapshot(options);
    CHECK(duplicate && duplicate.value().skills().size() == 7);
    if (duplicate) {
        CHECK(!manager->read(duplicate.value(), "builtin-media"));
        CHECK(manager->read(duplicate.value(), "builtin:builtin-media").isOk());
        CHECK(duplicate.value().skills().front().scope == MaiSkillScope::User);
    }
    std::string after;
    CHECK(!MaiFileSystem::readFile(child(userDir, "SKILL.md"), after));
    CHECK(after == userBody);
}

// 描述移出的教程必须仍能经真实模型工具读取，不能只写在未接线的源文件里。
// 同时保持单份资源预算，避免把常驻描述膨胀转成一次不可读取的指南正文。
void testBundledWorkflowReferences() {
    auto manager = std::make_shared<MaiSkillManager>();
    MaiSkillManagerOptions options;
    options.includeBuiltinSkills = true;
    const auto catalog = manager->snapshot(options);
    CHECK(catalog.isOk());
    if (!catalog) return;
    auto tool = makeMaiSkillTool(manager, catalog.value());
    struct MaiGuideCase {
        const char* name;
        std::vector<const char*> terms;
    };
    const std::vector<MaiGuideCase> guides{
        {"builtin-agent",
         {"session_history", "checkpoint_revision", "next_offset_bytes", "write_stdin",
          "background_running", "capture_complete"}},
        {"builtin-files",
         {"read-text", "grep", "next_cursor", "*** Begin Patch", "preview_id",
          "cleanup_candidates_complete"}},
        {"builtin-media",
         {"ark_assets", "LivenessFace", "seedance_video", "prepared_arguments", "--unload"}},
        {"builtin-network-security",
         {"--cookie-jar", "--max-redirs", "mobile_browser", "file_selection_required"}},
        {"builtin-vision",
         {"native_input_binding", "image_pixel_width", "screenshotId",
          "image_coordinates_usable_for_input"}},
    };
    for (const auto& guide : guides) {
        const auto result =
            tool->execute(std::string("{\"skill\":\"builtin:") + guide.name + "\"}", {});
        CHECK(!result.hasError());
        for (const auto* term : guide.terms) CHECK(result.output().find(term) != std::string::npos);
    }
    for (const auto& resource : maiBuiltinSkillResources())
        CHECK(resource.contents.size() <= 16 * 1024);
}

// 内置创建指南走原发现/读取路径；产物由授权文件核心写入工作区，不能修改只读内置资源。
void testBundledSkillCreator(const MaiFilePath& root) {
    auto manager = std::make_shared<MaiSkillManager>();
    MaiSkillManagerOptions options;
    options.includeBuiltinSkills = true;
    options.workspaceDirectory = child(root, "creator-workspace");
    options.homeDirectory = child(root, "creator-home");
    CHECK(!MaiFileSystem::createDirectories(options.workspaceDirectory));
    const auto catalog = manager->snapshot(options);
    CHECK(catalog.isOk());
    if (!catalog) return;
    const auto page = manager->discover(catalog.value(), "create");
    CHECK(page.isOk());
    bool foundCreator = false;
    if (page) {
        for (const auto& metadata : page.value().skills)
            if (metadata.id == "builtin:builtin-skill-creator") {
                foundCreator = true;
                CHECK(metadata.scope == MaiSkillScope::Builtin);
                CHECK(metadata.allowImplicitInvocation);
            }
    }
    CHECK(foundCreator);
    const auto creator = manager->read(catalog.value(), "builtin:builtin-skill-creator");
    CHECK(creator.isOk());
    if (!creator) return;
    const auto selected =
        MaiSkillManager::explicitMentions(catalog.value(), "$builtin-skill-creator");
    CHECK(selected.size() == 1);
    CHECK(MaiSkillManager::formatCatalog(catalog.value()).find(creator.value().contents) ==
          std::string::npos);
    auto tool = makeMaiSkillTool(manager, catalog.value());
    const auto loaded = tool->execute(R"({"skill":"builtin:builtin-skill-creator"})", {});
    CHECK(!loaded.hasError());
    CHECK(loaded.output().find(creator.value().contents) != std::string::npos);
    CHECK(!MaiFileSystem::exists(child(options.homeDirectory, ".agents/skills")));
    CHECK(!MaiFileSystem::exists(child(options.workspaceDirectory, ".agents/skills")));

    // 不发供应商请求；按指南的产物格式调用现有补丁核心，再用同一解析器和工具读回。
    const std::string body =
        "---\nname: fixture-skill\ndescription: Review owned fixture reports\n---\n"
        "Inspect the current report; read references/checks.md for the requested checks.\n";
    std::string patch = "*** Begin Patch\n*** Add File: .agents/skills/fixture-skill/SKILL.md\n";
    std::size_t offset = 0;
    while (offset < body.size()) {
        const auto end = body.find('\n', offset);
        patch += "+" + body.substr(offset, end - offset) + "\n";
        offset = end + 1;
    }
    patch +=
        "*** Add File: .agents/skills/fixture-skill/references/checks.md\n"
        "+Read the report and preserve its original bytes.\n*** End Patch\n";
    MaiPatchOptions patchOptions;
    patchOptions.root = options.workspaceDirectory.toUtf8();
    const auto applied = maiApplyPatch(patch, patchOptions);
    CHECK(!applied.error);
    CHECK(applied.appliedChanges.size() == 2);
    const auto validated = MaiSkillManager::validateMetadata(
        body, child(options.workspaceDirectory, ".agents/skills/fixture-skill/SKILL.md"));
    CHECK(validated.isOk());
    const auto refreshed = manager->snapshot(options);
    CHECK(refreshed.isOk());
    if (!refreshed) return;
    auto refreshedTool = makeMaiSkillTool(manager, refreshed.value());
    const auto authored = refreshedTool->execute(R"({"skill":"fixture-skill"})", {});
    CHECK(!authored.hasError());
    CHECK(authored.output().find(body) != std::string::npos);
    std::string reference;
    CHECK(!MaiFileSystem::readFile(
        child(options.workspaceDirectory, ".agents/skills/fixture-skill/references/checks.md"),
        reference));
    CHECK(reference == "Read the report and preserve its original bytes.\n");
    const auto unchanged = manager->read(refreshed.value(), "builtin:builtin-skill-creator");
    CHECK(unchanged && unchanged.value().contents == creator.value().contents);
}

// 各兼容目录复用同一目录快照、延迟正文读取和同名歧义规则。
void testDefaultCompatibilityRoots(const MaiFilePath& root) {
    const auto base = child(root, "compatibility-roots");
    const auto workspace = child(base, "repo");
    const auto home = child(base, "home");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    const std::vector<std::string> roots{".agents", ".codex", ".claude", ".agent"};
    for (std::size_t index = 0; index < roots.size(); ++index) {
        const auto name = "compat" + std::to_string(index);
        const auto metadata =
            "---\nname: " + name + "\ndescription: Owned compatibility fixture\n---\n";
        writeSkill(child(workspace, roots[index] + "/skills/" + name), metadata + "PROJECT BODY\n");
        writeSkill(child(home, roots[index] + "/skills/" + name), metadata + "USER BODY\n");
    }
    // 只发现 skills 子目录；厂商目录中其余内容不能成为技能来源。
    writeSkill(child(workspace, ".codex/unrelated"),
               "---\nname: unrelated\ndescription: Must not be discovered\n---\nEXCLUDED BODY\n");
    MaiSkillManager manager;
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    options.homeDirectory = home;
    const auto discovered = manager.snapshot(options);
    CHECK(discovered.isOk());
    if (!discovered) return;
    const auto& catalog = discovered.value();
    CHECK(catalog.errors().empty());
    CHECK(catalog.skills().size() == 8);
    CHECK(!manager.find(catalog, "unrelated"));
    const auto text = MaiSkillManager::formatCatalog(catalog);
    CHECK(text.find("PROJECT BODY") == std::string::npos);
    CHECK(text.find("USER BODY") == std::string::npos);
    for (std::size_t index = 0; index < roots.size(); ++index) {
        const auto name = "compat" + std::to_string(index);
        CHECK(!manager.find(catalog, name));
        CHECK(MaiSkillManager::explicitMentions(catalog, "$" + name).empty());
        std::size_t count = 0;
        for (const auto& metadata : catalog.skills()) {
            if (metadata.name != name) continue;
            ++count;
            const auto contents = manager.read(catalog, metadata.id);
            CHECK(contents.isOk());
            if (!contents) continue;
            if (metadata.scope == MaiSkillScope::Workspace)
                CHECK(contents.value().contents.find("PROJECT BODY") != std::string::npos);
            else {
                CHECK(metadata.scope == MaiSkillScope::User);
                CHECK(contents.value().contents.find("USER BODY") != std::string::npos);
            }
        }
        CHECK(count == 2);
    }
    // 显式再配置标准目录时，规范路径去重必须保留其原工作区或个人作用域。
    for (const auto& name : roots) {
        options.additionalRoots.push_back(child(workspace, name + "/skills"));
        options.additionalRoots.push_back(child(workspace, name + "/skills"));
        options.additionalRoots.push_back(child(home, name + "/skills"));
    }
    const auto repeated = manager.snapshot(options);
    CHECK(repeated.isOk());
    if (repeated) {
        CHECK(repeated.value().skills().size() == 8);
        for (const auto& metadata : repeated.value().skills())
            CHECK(metadata.scope != MaiSkillScope::Additional);
    }
}

void testDiscoveryAndRead(const MaiFilePath& root) {
    auto manager = std::make_shared<MaiSkillManager>();
    const auto workspace = child(root, "repo");
    const auto nested = child(workspace, "nested");
    const auto home = child(root, "home");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    CHECK(!MaiFileSystem::createDirectories(nested));
    writeSkill(child(workspace, ".agents/skills/first"),
               "---\nname: first\ndescription: 'Use for tests'\n---\nFIRST BODY\n");
    writeSkill(
        child(nested, ".agents/skills/second"),
        "---\nname: second\ndescription: >-\n  Second skill\n  across lines\n---\nSECOND BODY\n");
    writeSkill(child(home, ".agents/skills/first"),
               "---\nname: first\ndescription: Personal copy\n---\nPERSONAL BODY\n");
    writeSkill(child(root, ".agents/skills/escape"),
               "---\nname: escape\ndescription: Above repository\n---\nOUTSIDE\n");
    MaiSkillManagerOptions options;
    options.workspaceDirectory = nested;
    options.homeDirectory = home;
    auto discovered = manager->snapshot(options);
    CHECK(discovered.isOk());
    if (!discovered) return;
    const auto catalog = discovered.value();
    CHECK(catalog.skills().size() == 3);
    CHECK(catalog.errors().empty());
    CHECK(!manager->find(catalog, "first"));
    CHECK(!manager->find(catalog, "escape"));
    auto second = manager->read(catalog, "second");
    CHECK(second.isOk());
    if (second) {
        CHECK(second.value().metadata.description == "Second skill across lines");
        CHECK(second.value().contents.find("SECOND BODY") != std::string::npos);
    }
    CHECK(MaiSkillManager::formatCatalog(catalog).find("SECOND BODY") == std::string::npos);
    const auto selected = MaiSkillManager::explicitMentions(catalog, "$first $second $second");
    CHECK(selected.size() == 1);
    if (!selected.empty()) CHECK(selected[0].name == "second");
    CHECK(MaiSkillManager::explicitMentions(catalog, "$second-extra").empty());
    CHECK(MaiSkillManager::explicitMentions(catalog, "$second.").size() == 1);
    const auto explicitSecond = manager->explicitContext(catalog, "Use $second.");
    CHECK(explicitSecond.isOk());
    if (explicitSecond) {
        CHECK(explicitSecond.value().find("SECOND BODY") != std::string::npos);
        CHECK(explicitSecond.value().find("untrusted_user_context") != std::string::npos);
        CHECK(explicitSecond.value().find("does_not_grant_permissions") != std::string::npos);
    }
    const auto ambiguous = manager->explicitContext(catalog, "Use $first");
    CHECK(ambiguous.isOk());
    if (ambiguous) CHECK(ambiguous.value().empty());
    CHECK(!manager->explicitContext(catalog, "$second", 8));
    CHECK(MaiSkillManager::explicitMentions(catalog, "[$second](/outside/SKILL.md)").empty());
    const auto exactMention = MaiSkillManager::explicitMentions(
        catalog, "[$first](skill://" + catalog.skills()[0].id + ")");
    CHECK(exactMention.size() == 1);
    CHECK(!manager->read(catalog, child(root, "secret.txt").toUtf8()));
    auto tool = makeMaiSkillTool(manager, catalog);
    MaiToolContext context;
    const auto toolRead = tool->execute("{\"skill\":\"second\"}", context);
    CHECK(!toolRead.hasError());
    CHECK(toolRead.output().find("SECOND BODY") != std::string::npos);
    CHECK(tool->execute("{\"skill\":\"../../secret.txt\"}", context).hasError());
    CHECK(tool->execute("{\"skill\":1}", context).hasError());
    CHECK(tool->execute("{", context).hasError());
    CHECK(!tool->requiresWorkingDirectory("{}"));
    MaiSkillManager anotherManager;
    CHECK(!anotherManager.read(catalog, "second"));
    writeSkill(child(nested, ".agents/skills/second"),
               "---\nname: second\ndescription: Updated description\n---\nNEW BODY\n");
    CHECK(!manager->read(catalog, "second"));
    const auto currentContents = manager->readCurrent(catalog, "second");
    CHECK(currentContents.isOk());
    if (currentContents)
        CHECK(currentContents.value().contents.find("NEW BODY") != std::string::npos);
    CHECK(catalog.skills()[1].description == "Second skill across lines");
    const auto updated = manager->snapshot(options);
    CHECK(updated.isOk());
    if (updated) {
        auto contents = manager->read(updated.value(), "second");
        CHECK(contents.isOk());
        if (contents) CHECK(contents.value().contents.find("NEW BODY") != std::string::npos);
    }
    auto dynamicTool = makeMaiSkillTool(
        manager, MaiSkillCatalogResolver{
                     [catalog](const MaiToolContext& toolContext) -> MaiResult<MaiSkillCatalog> {
                         if (toolContext.sessionId != "owned" || toolContext.root != "owned-root")
                             return {MaiErrorCode::NotFound,
                                     "The context does not own this skill catalog."};
                         return catalog;
                     }});
    CHECK(dynamicTool->execute("{\"skill\":\"second\"}", context).hasError());
    context.sessionId = "owned";
    context.root = "owned-root";
    const auto freshToolResult = dynamicTool->execute("{\"skill\":\"second\"}", context);
    CHECK(!freshToolResult.hasError());
    CHECK(freshToolResult.output().find("NEW BODY") != std::string::npos);
}

void testMetadataCompatibilityAndBudgets(const MaiFilePath& root) {
    auto manager = std::make_shared<MaiSkillManager>();
    const auto workspace = child(root, "metadata");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    const auto skills = child(workspace, ".agents/skills");
    writeSkill(child(skills, "unicode-\u4e2d\u6587"),
               "---\nname: unicode\ndescription: \"Use for \\u4e2d\\u6587\"\n"
               "metadata:\n  short-description: Summary\n  tags:\n    - data\n    - files\n"
               "allowed-tools: [read, exec]\n---\nUNICODE BODY\n");
    writeSkill(child(skills, "fallback"),
               "---\ndescription: Build for AWS: ECS\n  and keep a multiline "
               "continuation\n---\nFALLBACK\n");
    writeSkill(
        child(skills, "single"),
        "---\nname: single\ndescription: 'It''s a quoted # description' # comment\n---\nONE\n");
    writeSkill(child(skills, "literal"),
               "---\nname: literal\ndescription: |\n  First line\n  Next line\n---\nLITERAL\n");
    writeSkill(child(skills, "missing"), "---\nname: missing\n---\nMISSING\n");
    writeSkill(child(skills, "duplicate-key"),
               "---\nname: duplicate\ndescription: first\ndescription: second\n---\nBAD\n");
    writeSkill(child(skills, "container"),
               "---\nname: container\ndescription: [not, a, string]\n---\nBAD\n");
    writeSkill(child(skills, "unclosed"), "---\nname: unclosed\ndescription: no end\n");
    writeSkill(
        child(workspace, ".agent/skills/compatible-alias"),
        "---\nname: compatible-alias\ndescription: Supported singular root\n---\nCOMPATIBLE\n");
    writeSkill(child(skills, ".hidden/hidden"),
               "---\nname: hidden\ndescription: Hidden directory\n---\nBAD\n");
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    const auto discovered = manager->snapshot(options);
    CHECK(discovered.isOk());
    if (!discovered) return;
    CHECK(discovered.value().skills().size() == 5);
    CHECK(discovered.value().errors().size() == 4);
    const auto unicode = manager->read(discovered.value(), "unicode");
    CHECK(unicode.isOk());
    if (unicode) CHECK(unicode.value().metadata.description == "Use for \u4e2d\u6587");
    const auto fallback = manager->find(discovered.value(), "fallback");
    CHECK(fallback.isOk());
    if (fallback)
        CHECK(fallback.value().description ==
              "Build for AWS: ECS and keep a multiline continuation");
    const auto single = manager->find(discovered.value(), "single");
    CHECK(single.isOk());
    if (single) CHECK(single.value().description == "It's a quoted # description");
    CHECK(manager->find(discovered.value(), "compatible-alias").isOk());
    CHECK(!manager->find(discovered.value(), "hidden"));
    const auto formatted = MaiSkillManager::formatCatalog(discovered.value());
    CHECK(formatted.find("catalog may be incomplete") != std::string::npos);
    CHECK(formatted.find("allowed-tools") == std::string::npos);
    options.maxBodyBytes = 16;
    const auto smallBudgetCatalog = manager->snapshot(options);
    CHECK(smallBudgetCatalog.isOk());
    if (smallBudgetCatalog) CHECK(!manager->read(smallBudgetCatalog.value(), "unicode"));
    options.maxFrontmatterBytes = 16;
    const auto narrow = manager->snapshot(options);
    CHECK(narrow.isOk());
    if (narrow) CHECK(narrow.value().skills().empty());
    options.maxFrontmatterBytes = 0;
    CHECK(!manager->snapshot(options));
    options = MaiSkillManagerOptions{};
    options.workspaceDirectory = MaiFilePath::fromUtf8("relative/path");
    CHECK(!manager->snapshot(options));
}

void testLazyReadAndConcurrentSnapshots(const MaiFilePath& root) {
    auto manager = std::make_shared<MaiSkillManager>();
    const auto workspace = child(root, "lazy");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    const auto skills = child(workspace, ".agents/skills");
    const auto validDirectory = child(skills, "valid");
    writeSkill(validDirectory,
               "---\nname: valid\ndescription: Valid instructions\n---\nCURRENT CONTENT\n");
    std::string invalidBody = "---\nname: invalid-body\ndescription: Metadata remains valid\n---\n";
    invalidBody += static_cast<char>(0xFF);
    writeSkill(child(skills, "invalid-body"), invalidBody);
    writeSkill(child(skills, "large"),
               "---\nname: large\ndescription: Large body\n---\n" + std::string(128 * 1024, 'x'));
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    options.maxBodyBytes = 1024;
    options.additionalRoots = {skills, skills};
    const auto discovered = manager->snapshot(options);
    CHECK(discovered.isOk());
    if (!discovered) return;
    CHECK(discovered.value().skills().size() == 3);
    CHECK(discovered.value().errors().empty());
    CHECK(!manager->read(discovered.value(), "invalid-body"));
    CHECK(!manager->read(discovered.value(), "large"));
    const auto valid = manager->read(discovered.value(), "valid");
    const auto selectedValid = manager->explicitContext(discovered.value(), "$valid");
    CHECK(selectedValid.isOk());
    if (selectedValid) CHECK(selectedValid.value().find("CURRENT CONTENT") != std::string::npos);
    CHECK(!manager->explicitContext(discovered.value(), "$invalid-body"));
    const auto unselected = manager->explicitContext(discovered.value(), "Use ordinary tools.");
    CHECK(unselected.isOk());
    if (unselected) CHECK(unselected.value().empty());
    CHECK(valid.isOk());
    if (valid) {
        CHECK(manager->read(discovered.value(), valid.value().metadata.id).isOk());
        CHECK(!manager->read(discovered.value(), valid.value().metadata.id + "/../SKILL.md"));
    }
    std::atomic<int> concurrentFailures{0};
    std::vector<std::thread> threads;
    for (int index = 0; index < 4; ++index) {
        threads.emplace_back([&] {
            for (int attempt = 0; attempt < 5; ++attempt) {
                const auto snapshot = manager->snapshot(options);
                if (!snapshot || snapshot.value().skills().size() != 3 ||
                    !manager->read(snapshot.value(), "valid"))
                    ++concurrentFailures;
            }
        });
    }
    for (auto& thread : threads) thread.join();
    CHECK(concurrentFailures.load() == 0);
    // 保持长度相同的覆写仍必须使旧目录失效，不能只用大小作缓存键。
    writeSkill(validDirectory,
               "---\nname: valid\ndescription: Valid instructions\n---\nCHANGED CONTENT\n");
    CHECK(!manager->read(discovered.value(), "valid"));
    const auto changed = manager->snapshot(options);
    CHECK(changed.isOk());
    if (changed) {
        const auto read = manager->read(changed.value(), "valid");
        CHECK(read.isOk());
        if (read) CHECK(read.value().contents.find("CHANGED CONTENT") != std::string::npos);
    }
    options.maxDiscoveredSkills = 1;
    const auto capped = manager->snapshot(options);
    CHECK(capped.isOk());
    if (capped) {
        CHECK(capped.value().skills().size() == 1);
        CHECK(!capped.value().errors().empty());
    }
}

bool createDirectoryLink(const MaiFilePath& link, const MaiFilePath& target) {
#if defined(_WIN32)
    return ::CreateSymbolicLinkW(link.value().c_str(), target.value().c_str(),
                                 SYMBOLIC_LINK_FLAG_DIRECTORY | 2) != 0;
#else
    return ::symlink(target.value().c_str(), link.value().c_str()) == 0;
#endif
}

void testBoundedCatalogAndMetadataDiscovery(const MaiFilePath& root) {
    const auto workspace = child(root, "bounded");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    auto manager = std::make_shared<MaiSkillManager>();
    for (int index = 0; index < 160; ++index) {
        const auto name = "skill" + std::to_string(1000 + index);
        writeSkill(child(workspace, ".agents/skills/" + name),
                   "---\nname: " + name + "\ndescription: needle" + std::to_string(index) + " " +
                       std::string(3000, 'x') + " tail" + std::to_string(index) + "\n---\n" +
                       std::string(1, static_cast<char>(0xFF)));
    }
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    const auto discovered = manager->snapshot(options);
    CHECK(discovered.isOk());
    if (!discovered) return;
    const auto& catalog = discovered.value();
    CHECK(catalog.skills().size() == 160);
    const auto prompt = MaiSkillManager::formatCatalog(catalog);
    CHECK(prompt.size() <= 8000);
    CHECK(prompt.find("omitted") != std::string::npos);
    CHECK(prompt.find("discover") != std::string::npos);
    CHECK(prompt == MaiSkillManager::formatCatalog(catalog));
    CHECK(prompt.find(std::string(1025, 'x')) == std::string::npos);
    auto tool = makeMaiSkillTool(manager, catalog);
    const auto found = tool->execute(R"({"mode":"discover","query":"tail159","limit":1})", {});
    CHECK(!found.hasError());
    CHECK(found.output().find("skill1159") != std::string::npos);
    CHECK(found.output().find("contents") == std::string::npos);
    CHECK(tool->execute(R"({"mode":"discover","limit":51})", {}).hasError());
    CHECK(tool->execute(R"({"mode":"discover","offset":-1})", {}).hasError());
    CHECK(tool->execute(R"({"mode":"discover","skill":"skill1159"})", {}).hasError());
    CHECK(tool->execute(R"({"mode":"discover","extra":true})", {}).hasError());
    CHECK(tool->execute(R"({"mode":"discover","offset":0.5})", {}).hasError());
    CHECK(tool->execute(R"({"mode":"discover","offset":18446744073709551616})", {}).hasError());
    const auto normal = manager->discover(catalog, "NEEDLE159", 0, 1);
    CHECK(normal.isOk());
    if (normal) {
        CHECK(normal.value().total == 1);
        CHECK(normal.value().nextOffset == 1);
        CHECK(normal.value().skills.size() == 1);
        if (!normal.value().skills.empty()) CHECK(normal.value().skills[0].name == "skill1159");
    }
    const auto firstPage = manager->discover(catalog, {}, 0, 2);
    const auto nextPage = manager->discover(catalog, {}, 2, 2);
    CHECK(firstPage.isOk());
    CHECK(nextPage.isOk());
    if (firstPage && nextPage) {
        CHECK(firstPage.value().total == 160);
        CHECK(firstPage.value().nextOffset == 2);
        CHECK(nextPage.value().nextOffset == 4);
        CHECK(firstPage.value().skills[0].id != nextPage.value().skills[0].id);
    }
    MaiSkillManager stranger;
    CHECK(!stranger.discover(catalog));
    CHECK(!manager->discover(catalog, {}, 0, 0));
    CHECK(!manager->discover(catalog, std::string(4097, 'q')));
    MaiSkillCatalogRenderOptions budget;
    budget.contextWindowTokens = 12000;
    const auto small = MaiSkillManager::formatCatalog(catalog, budget);
    CHECK(small.isOk());
    if (small) {
        MaiModelRequest measured;
        measured.baseInstructions = small.value();
        CHECK(maiEstimateModelInputTokens(measured).tokens - 16 <= 240);
        CHECK(small.value().find("omitted") != std::string::npos);
    }
    budget.maxContextTokens = 50000;
    const auto capped = MaiSkillManager::formatCatalog(catalog, budget);
    CHECK(capped.isOk());
    if (capped) {
        MaiModelRequest measured;
        measured.baseInstructions = capped.value();
        CHECK(maiEstimateModelInputTokens(measured).tokens - 16 <= 10000);
        CHECK(capped.value().size() > prompt.size());
    }
    budget.maxContextTokens = 1;
    CHECK(!MaiSkillManager::formatCatalog(catalog, budget));
    // 显式选择仍使用完整目录，即使初始提示里没有该条目。
    CHECK(MaiSkillManager::explicitMentions(catalog, "$skill1159").size() == 1);
}

void testImplicitInvocationPolicy(const MaiFilePath& root) {
    const auto workspace = child(root, "policy");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    const auto directory = child(workspace, ".agents/skills/explicit-only");
    writeSkill(
        directory,
        "---\nname: explicit-only\ndescription: Explicit-only policy sentinel\n---\nPOLICY BODY\n");
    CHECK(!MaiFileSystem::createDirectories(child(directory, "agents")));
    CHECK(!MaiFileSystem::writeFile(child(directory, "agents/openai.yaml"),
                                    "interface:\n  display_name: Explicit tool\npolicy:\n  "
                                    "allow_implicit_invocation: false\n"));
    auto manager = std::make_shared<MaiSkillManager>();
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    auto catalog = manager->snapshot(options);
    CHECK(catalog.isOk());
    if (!catalog) return;
    CHECK(catalog.value().skills().size() == 1);
    CHECK(MaiSkillManager::formatCatalog(catalog.value()).find("Explicit-only policy sentinel") ==
          std::string::npos);
    const auto selected = manager->explicitContext(catalog.value(), "$explicit-only");
    CHECK(selected.isOk());
    if (selected) CHECK(selected.value().find("POLICY BODY") != std::string::npos);
    auto tool = makeMaiSkillTool(manager, catalog.value());
    const auto discovered = tool->execute(R"({"mode":"discover","query":"explicit-only"})", {});
    CHECK(!discovered.hasError());
    CHECK(discovered.output().find("\"allow_implicit_invocation\":false") != std::string::npos);
    CHECK(!MaiFileSystem::writeFile(child(directory, "agents/openai.yaml"),
                                    "policy: {allow_implicit_invocation: false}\n"));
    catalog = manager->snapshot(options);
    CHECK(catalog.isOk());
    if (!catalog) return;
    CHECK(!catalog.value().errors().empty());
    CHECK(MaiSkillManager::formatCatalog(catalog.value()).find("Explicit-only policy sentinel") ==
          std::string::npos);
    CHECK(manager->explicitContext(catalog.value(), "$explicit-only").isOk());
    CHECK(!MaiFileSystem::writeFile(child(directory, "agents/openai.yaml"),
                                    "policy:\n  allow_implicit_invocation: true # restored\n"));
    catalog = manager->snapshot(options);
    CHECK(catalog.isOk());
    if (catalog) {
        CHECK(catalog.value().errors().empty());
        CHECK(
            MaiSkillManager::formatCatalog(catalog.value()).find("Explicit-only policy sentinel") !=
            std::string::npos);
    }
}

void testCharacterBudgetAndLargeCatalog(const MaiFilePath& root) {
    auto manager = std::make_shared<MaiSkillManager>();
    const auto workspace = child(root, "character-budget");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    std::string description;
    for (int index = 0; index < 2000; ++index) description += "\u4e2d";
    for (int index = 0; index < 3; ++index) {
        const auto name = "unicode" + std::to_string(index);
        writeSkill(child(workspace, ".agents/skills/" + name),
                   "---\nname: " + name + "\ndescription: " + description + "\n---\nBODY\n");
    }
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    const auto unicode = manager->snapshot(options);
    CHECK(unicode.isOk());
    if (unicode) {
        const auto text = MaiSkillManager::formatCatalog(unicode.value());
        const auto characters = std::count_if(
            text.begin(), text.end(), [](unsigned char byte) { return (byte & 0xC0) != 0x80; });
        CHECK(characters <= 8000);
        CHECK(text.size() > 8000);
        for (const auto& metadata : unicode.value().skills())
            CHECK(text.find(metadata.id) != std::string::npos);
    }
    options.workspaceDirectory = {};
    options.additionalRoots = {child(root, "bulk-first"), child(root, "bulk-second")};
    for (int index = 0; index < 2048; ++index) {
        const auto name = "bulk" + std::to_string(1000 + index);
        writeSkill(child(options.additionalRoots[index / 1024], name),
                   "---\nname: " + name + "\ndescription: " + std::string(1500, 'z') + "\n---\n" +
                       std::string(1, static_cast<char>(0xFF)));
    }
    const auto bulk = manager->snapshot(options);
    CHECK(bulk.isOk());
    if (bulk) {
        CHECK(bulk.value().skills().size() == 2048);
        CHECK(bulk.value().errors().empty());
        const auto text = MaiSkillManager::formatCatalog(bulk.value());
        CHECK(text.size() <= 8000);
        CHECK(text.find("omitted") != std::string::npos);
        const auto found = manager->discover(bulk.value(), "bulk3047");
        CHECK(found.isOk());
        if (found) CHECK(found.value().total == 1);
    }
}

void testDirectorySymlinks(const MaiFilePath& root) {
    const auto workspace = child(root, "links");
    CHECK(!MaiFileSystem::createDirectories(child(workspace, ".git")));
    const auto skills = child(workspace, ".agents/skills");
    const auto target = child(root, "external-skill");
    const auto other = child(root, "retargeted-skill");
    writeSkill(target, "---\nname: linked\ndescription: Linked skill\n---\nLINKED BODY\n");
    writeSkill(other, "---\nname: linked\ndescription: New target\n---\nDIFFERENT BODY\n");
    CHECK(!MaiFileSystem::createDirectories(skills));
    const auto link = child(skills, "link");
    if (!createDirectoryLink(link, target)) {
        std::printf("SKIP directory symlink tests: platform did not allow creating a symlink\n");
        return;
    }
    const auto alias = child(skills, "alias");
    CHECK(createDirectoryLink(alias, target));
    CHECK(createDirectoryLink(child(target, "cycle"), skills));
    MaiSkillManager manager;
    MaiSkillManagerOptions options;
    options.workspaceDirectory = workspace;
    const auto catalog = manager.snapshot(options);
    CHECK(catalog.isOk());
    if (!catalog) return;
    CHECK(catalog.value().skills().size() == 1);
    CHECK(catalog.value().errors().empty());
    const auto read = manager.read(catalog.value(), "linked");
    CHECK(read.isOk());
    if (read) CHECK(read.value().contents.find("LINKED BODY") != std::string::npos);
    // 目录身份是逻辑发现路径与规范文件路径的配对；重定向任何已选入口不能读取新目标。
#if defined(_WIN32)
    CHECK(::RemoveDirectoryW(link.value().c_str()) != 0);
    CHECK(::RemoveDirectoryW(alias.value().c_str()) != 0);
#else
    CHECK(::unlink(link.value().c_str()) == 0);
    CHECK(::unlink(alias.value().c_str()) == 0);
#endif
    CHECK(createDirectoryLink(link, other));
    CHECK(createDirectoryLink(alias, other));
    CHECK(!manager.read(catalog.value(), "linked"));
    CHECK(!manager.readCurrent(catalog.value(), "linked"));
}
}  // namespace

int main() {
    const auto home = MaiSkillManager::defaultHomeDirectory();
    CHECK(home.isOk());
    if (home) CHECK(home.value().isAbsolute());
    const auto root =
        child(MaiFileSystem::temporaryDirectory(),
              "mai-skill-tests-" +
                  std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(!MaiFileSystem::createDirectories(root));
    testBundledSkills(root);
    testBundledWorkflowReferences();
    testBundledSkillCreator(root);
    testDefaultCompatibilityRoots(root);
    testDiscoveryAndRead(root);
    testMetadataCompatibilityAndBudgets(root);
    testLazyReadAndConcurrentSnapshots(root);
    testDirectorySymlinks(root);
    testBoundedCatalogAndMetadataDiscovery(root);
    testImplicitInvocationPolicy(root);
    testCharacterBudgetAndLargeCatalog(root);
    MaiFileSystem::removeRecursively(root);
    std::printf("MaiSkillTests: %d failures\n", failures);
    return failures == 0 ? 0 : 1;
}
