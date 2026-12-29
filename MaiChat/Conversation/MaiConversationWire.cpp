// Display snapshots are independent of transport, storage and the native Agent.
#include "MaiConversationWire.h"
#include "MaiConversationStep.h"
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <set>
#include <string_view>

namespace MaiConversation {
namespace wire {
using Json = nlohmann::json;
using Kind = MaiConversationPartKind;
using Role = MaiConversationRole;
using State = MaiConversationToolState;
constexpr std::size_t limit = 8 * 1024 * 1024;
constexpr std::uint64_t maxInteger = 9007199254740991ULL;
constexpr const char* roles[] = {"user", "assistant", "system"};
constexpr const char* kinds[] = {"text", "reasoning", "tool", "image", "audio", "video", "file"};
constexpr const char* states[] = {"pending", "running", "completed", "error", "canceled", "unknown", "declined"};

template<class T, std::size_t N>
T lookup(const char* const (&names)[N], const Json& value) {
    for (std::size_t i = 0; i < N; ++i)
        if (value == names[i]) return static_cast<T>(i);
    throw std::invalid_argument("unknown conversation enum");
}

bool token(std::string_view value) {
    if (value.empty() || value.size() > 256 || value == "." || value == "..") return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == ':' || c == '@';
    });
}

// Slash-separated project paths only. Never normalize an absolute or
// traversing path into a plausible relative display label.
bool relativePath(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.find_first_of(":\\") != path.npos ||
        std::any_of(path.begin(),path.end(),[](unsigned char c){ return c < 32 || c == 127; })) return false;
    for (;;) {
        const auto end = path.find('/');
        const auto component = path.substr(0,end);
        if (component.empty() || component == "." || component == "..") return false;
        if (end == path.npos) return true;
        path.remove_prefix(end+1);
    }
}

// Validate the common public subset once for both read and write. Rich tool
// details, local files and provider-specific continuation data stay with owners.
Json project(const std::string& session, const ConversationSnapshot& snapshot) {
    const auto& m = snapshot.message;
    if (!token(session) || !token(m.id) || (!m.turnId.empty() && !token(m.turnId)) ||
        m.imported || m.parts.size() > 1024 || unsigned(m.role) >= std::size(roles) ||
        std::uint64_t(m.createdMillis) > maxInteger || std::uint64_t(m.completedMillis) > maxInteger ||
        (snapshot.active && m.completedMillis) || snapshot.seq > maxInteger) return {};
    Json row = {{"messageVersion",1},{"id",m.id},{"sessionId",session},{"turnId",m.turnId},
                {"role",roles[unsigned(m.role)]},{"created",m.createdMillis},{"completed",m.completedMillis},
                {"active",snapshot.active},{"parts",Json::array()}};
    if (snapshot.seq) row["seq"] = snapshot.seq;
    if (snapshot.fragmentIndex || snapshot.fragmentCount) {
        if (!snapshot.seq || snapshot.active || snapshot.fragmentCount < 2 || snapshot.fragmentCount > 256 ||
            !snapshot.fragmentIndex || snapshot.fragmentIndex > snapshot.fragmentCount || m.parts.size() != 1 ||
            m.parts.front().kind != Kind::Text || m.parts.front().text.empty() || m.quote) return {};
        row["fragment"] = {{"index",snapshot.fragmentIndex},{"count",snapshot.fragmentCount}};
    }
    if (m.quote) {
        if (!token(m.quote->messageId) || m.quote->preview.size() > 8192 ||
            m.quote->preview.find('\0') != std::string::npos) return {};
        row["quote"] = {{"messageId",m.quote->messageId},{"preview",m.quote->preview}};
    }
    std::set<std::string> ids;
    for (const auto& p : m.parts) {
        if (p.modelDraft || p.kind == Kind::Reasoning) continue;
        if (!token(p.id) || !ids.insert(p.id).second || unsigned(p.kind) >= std::size(kinds) ||
            std::uint64_t(p.createdMillis) > maxInteger) return {};
        Json part = {{"id",p.id},{"kind",kinds[unsigned(p.kind)]},{"created",p.createdMillis}};
        if (p.file) {
            const auto& f = *p.file;
            if (p.kind != Kind::Tool || p.toolName != "fileChange" || p.id.size() != 64 ||
                p.id.find_first_not_of("0123456789abcdef") != std::string::npos || p.id != m.id ||
                m.parts.size()!=1 || m.role!=Role::Assistant || m.turnId.empty() || m.quote ||
                !snapshot.seq || snapshot.seq>1000000 || snapshot.active ||
                p.toolState==State::Running || p.toolState==State::Pending ||
                (f.action!="add" && f.action!="update" && f.action!="delete" && f.action!="rename") ||
                !relativePath(f.path) || (f.oldPath && !relativePath(*f.oldPath)) ||
                f.additions>maxInteger || f.deletions>maxInteger) return {};
            part["file"]={{"path",f.path},{"action",f.action},{"additions",f.additions},{"deletions",f.deletions}};
            if (f.oldPath) part["file"]["oldPath"]=*f.oldPath;
        }
        if (p.kind == Kind::Text) {
            if (p.text.find('\0') != std::string::npos) return {};
            part["text"] = p.text;
        } else if (p.kind == Kind::Tool) {
            if (!token(p.toolName) || unsigned(p.toolState) >= std::size(states)) return {};
            part["tool"] = std::string(maiConversationOperation(p.toolName));
            part["state"] = states[unsigned(p.toolState)];
            if (p.exitCode) part["exitCode"] = *p.exitCode;
        } else {
            if (!token(p.attachmentId) || p.attachmentId.rfind("local-image-",0) == 0) return {};
            part["remotePartId"] = p.attachmentId;
        }
        if (p.durationMillis && p.kind != Kind::Text) {
            if (!std::isfinite(*p.durationMillis) || *p.durationMillis < 0 || *p.durationMillis > maxInteger) return {};
            part["durationMs"] = *p.durationMillis;
        }
        row["parts"].push_back(std::move(part));
    }
    return row["parts"].empty() ? Json{} : row;
}

// Reject duplicate keys before the DOM can collapse them. Restrict nesting
// since v1 has no recursive fields or embedded action payloads.
Json parse(const std::string& bytes) {
    if (bytes.size() > limit) return {};
    std::vector<std::set<std::string>> keys;
    return Json::parse(bytes, [&](int depth, Json::parse_event_t event, Json& v) {
        using Event = Json::parse_event_t;
        if (depth > 6) throw std::invalid_argument("deep conversation");
        if (event == Event::object_start) keys.emplace_back();
        if (event == Event::key && !keys.back().insert(v.get<std::string>()).second)
            throw std::invalid_argument("duplicate conversation field");
        if (event == Event::object_end) keys.pop_back();
        return true;
    });
}

std::optional<ConversationSnapshot> decode(const std::string& session, const Json& row) {
    if (!row.is_object() || !row.at("messageVersion").is_number_unsigned() || row.at("messageVersion") != 1 ||
        row.at("sessionId") != session || !row.at("parts").is_array() || row.at("parts").size() > 1024)
        return {};
    ConversationSnapshot result;
    auto& m = result.message;
    row.at("id").get_to(m.id);
    row.at("turnId").get_to(m.turnId);
    m.role = lookup<Role>(roles,row.at("role"));
    row.at("active").get_to(result.active);
    if (row.contains("seq")) {
        if (!row.at("seq").is_number_unsigned()) return {};
        row.at("seq").get_to(result.seq);
    }
    if (row.contains("fragment")) {
        const auto& f = row.at("fragment");
        if (!f.at("index").is_number_unsigned() || !f.at("count").is_number_unsigned()) return {};
        f.at("index").get_to(result.fragmentIndex);
        f.at("count").get_to(result.fragmentCount);
    }
    const auto stamp = [](const Json& value) {
        if (!value.is_number_unsigned()) throw std::invalid_argument("invalid conversation timestamp");
        return value.get<std::int64_t>();
    };
    m.createdMillis = stamp(row.at("created"));
    m.completedMillis = stamp(row.at("completed"));
    if (row.contains("quote")) {
        const auto& q = row.at("quote");
        m.quote = MaiConversationQuote{q.at("messageId").get<std::string>(), q.at("preview").get<std::string>(), {}};
    }
    for (const auto& value : row.at("parts")) {
        MaiConversationPart p;
        value.at("id").get_to(p.id);
        p.kind = lookup<Kind>(kinds,value.at("kind"));
        p.createdMillis = stamp(value.at("created"));
        if (p.kind == Kind::Text) value.at("text").get_to(p.text);
        else if (p.kind == Kind::Tool) {
            value.at("tool").get_to(p.toolName);
            p.toolState = lookup<State>(states,value.at("state"));
            if (value.contains("file")) {
                const auto& f=value.at("file");
                if (!f.at("additions").is_number_unsigned() || !f.at("deletions").is_number_unsigned()) return {};
                auto& file=p.file.emplace();
                f.at("path").get_to(file.path);
                f.at("action").get_to(file.action);
                f.at("additions").get_to(file.additions);
                f.at("deletions").get_to(file.deletions);
                if (f.contains("oldPath")) file.oldPath=f.at("oldPath").get<std::string>();
            }
            if (value.contains("exitCode")) {
                if (!value.at("exitCode").is_number_integer()) return {};
                p.exitCode = value.at("exitCode").get<int>();
            }
        } else value.at("remotePartId").get_to(p.attachmentId);
        if (value.contains("durationMs")) {
            if (!value.at("durationMs").is_number()) return {};
            p.durationMillis = value.at("durationMs").get<double>();
        }
        m.parts.push_back(std::move(p));
    }
    // No implicit downgrade, silent removal of fields or private extensions.
    if (project(session,result) != row) return {};
    return result;
}
} // namespace wire

std::string EncodeConversation(const std::string& session, const ConversationSnapshot& snapshot) {
    try {
        const auto row = wire::project(session,snapshot);
        if (row.is_null()) return {};
        auto bytes = row.dump();
        if (bytes.size() <= wire::limit) return bytes;
    } catch (const std::exception&) {}
    return {};
}

std::optional<ConversationSnapshot> DecodeConversation(const std::string& session, const std::string& bytes) {
    try {
        return wire::decode(session,wire::parse(bytes));
    } catch (const std::exception&) { return {}; }
}
} // namespace MaiConversation
