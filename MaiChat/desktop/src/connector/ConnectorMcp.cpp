#include <httplib.h>
#include "connector/ConnectorMcp.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QTimer>
#include <atomic>
#include <future>
#include <utility>
#include <thread>

namespace {
using Json = QJsonObject;
using Value = QJsonValue;
struct Pending {
    std::promise<Json> response;
    std::atomic<bool> answered{false};
    void answer(Json body) {
        if (!answered.exchange(true)) response.set_value(std::move(body));
    }
};
Json failure(int code, const QString& why) {
    return {{"error",Json{{"code",code},{"message",why}}}};
}
QString nonce() {
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words);
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(words),sizeof(words)).toHex());
}
}

struct ConnectorMcp::State {
    struct Route {
        QPointer<QObject> owner;
        std::function<QJsonArray()> catalog;
        Invoke invoke;
        std::function<void(Value)> cancel;
        QHash<QByteArray,std::shared_ptr<Pending>> pending;
    };
    // Only the HTTP listener touches sockets. All route and session state
    // belongs to the GUI thread; a request never waits on it during teardown.
    httplib::Server server;
    std::thread listener;
    std::atomic<bool> closing{false};
    QHash<QString,Route> routes;
    int port = 0;
    static QByteArray key(Value id) { return QJsonDocument(QJsonArray{id}).toJson(QJsonDocument::Compact); }

    void process(const QString& token,const Json& frame,const std::shared_ptr<Pending>& pending) {
        auto it = routes.find(token);
        if (it == routes.end() || !it->owner || pending->answered) return pending->answer({});
        auto& r = it.value();
        const auto method = frame["method"].toString();
        const auto id = frame.value("id");
        const auto params = frame["params"].toObject();
        if (id.isUndefined()) {
            if (method == "notifications/cancelled") {
                auto target = params.value("requestId");
                if (auto call = r.pending.take(key(target))) {
                    call->answer(failure(-32800,"Cancelled"));
                    r.cancel(target);
                }
            }
            return pending->answer({{"notification",true}});
        }
        if (!id.isString() && !id.isDouble()) return pending->answer(failure(-32600,"Invalid ID"));
        if (method == "initialize") {
            auto version = params["protocolVersion"].toString();
            if (version != "2025-03-26" && version != "2025-06-18" && version != "2025-11-25") version = "2025-06-18";
            return pending->answer({{"result",Json{{"protocolVersion",version},
                {"capabilities",Json{{"tools",Json{}}}},{"serverInfo",Json{{"name","MaiChat"},{"version","1"}}}}}});
        }
        if (method == "ping") return pending->answer({{"result",Json{}}});
        if (method == "tools/list") {
            QJsonArray tools;
            for (const auto& spec : r.catalog()) {
                const auto t = spec.toObject();
                tools.append(Json{{"name",t["name"]},{"description",t["description"]},{"inputSchema",t["inputSchema"]}});
            }
            return pending->answer({{"result",Json{{"tools",tools}}}});
        }
        if (method != "tools/call") return pending->answer(failure(-32601,"Unsupported method"));
        const auto k = key(id);
        if (r.pending.contains(k) || r.pending.size() >= 4)
            return pending->answer(failure(-32600,"Duplicate or busy request"));
        r.pending.insert(k,pending);
        r.invoke(id,params["name"].toString(),params.value("arguments").isUndefined() ? Value(Json{}) : params.value("arguments"),
            [this,token,k,pending](bool ok,QString output) {
                if (pending->answered) return;
                auto it = routes.find(token);
                if (it == routes.end() || it->pending.value(k) != pending) return;
                it->pending.remove(k);
                pending->answer({{"result",Json{{"isError",!ok},{"content",QJsonArray{Json{{"type","text"},{"text",output}}}}}}});
            });
    }

    bool start(ConnectorMcp* owner) {
        if (port > 0) return server.is_running();
        server.new_task_queue = [] { return new httplib::ThreadPool(8,16); };
        server.set_read_timeout(4);
        server.set_write_timeout(4);
        server.set_payload_max_length(96*1024);
        server.set_keep_alive_max_count(1);
        server.Post("/mcp",[this,owner](const httplib::Request& req,httplib::Response& res) {
            if (req.remote_addr != "127.0.0.1" || req.has_header("Origin") ||
                req.get_header_value("Host") != "127.0.0.1:"+std::to_string(port) ||
                req.get_header_value_count("Authorization") != 1) { res.status = 403; return; }
            const auto auth = req.get_header_value("Authorization");
            if (auth.size() != 71 || auth.compare(0,7,"Bearer ") != 0) { res.status = 401; return; }
            if (req.get_header_value("Content-Type").find("application/json") != 0) { res.status = 415; return; }
            const auto frame = QJsonDocument::fromJson(QByteArray::fromStdString(req.body)).object();
            if (frame["jsonrpc"] != "2.0" || !frame["method"].isString()) { res.status = 400; return; }
            auto pending = std::make_shared<Pending>();
            auto future = pending->response.get_future();
            auto token = QString::fromStdString(auth.substr(7));
            QMetaObject::invokeMethod(owner,[this,pending,frame,token] { process(token,frame,pending); },Qt::QueuedConnection);
            const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(305);
            while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
                if (closing || std::chrono::steady_clock::now() > end) {
                    QMetaObject::invokeMethod(owner,[this,pending,frame,token] {
                        auto it = routes.find(token);
                        auto id = frame.value("id");
                        if (it == routes.end() || it->pending.value(key(id)) != pending) return;
                        it->pending.remove(key(id));
                        pending->answer({});
                        it->cancel(id);
                    },Qt::QueuedConnection);
                    res.status = 503; return;
                }
            }
            auto reply = future.get();
            if (reply.isEmpty()) { res.status = 403; return; }
            if (reply.contains("notification")) { res.status = 202; return; }
            reply["jsonrpc"] = "2.0";
            reply["id"] = frame["id"];
            res.set_content(QJsonDocument(reply).toJson(QJsonDocument::Compact).toStdString(),"application/json");
        });
        server.Get("/mcp",[](const auto&,auto& res) { res.status = 405; });
        port = server.bind_to_any_port("127.0.0.1");
        if (port <= 0) return false;
        listener = std::thread([this] { server.listen_after_bind(); });
        server.wait_until_ready();
        return server.is_running();
    }
    ~State() {
        closing = true;
        server.stop();
        if (listener.joinable()) listener.join();
    }
};

ConnectorMcp::ConnectorMcp(QObject* parent) : QObject(parent),state_(std::make_unique<State>()) {}
ConnectorMcp::~ConnectorMcp() = default;

QJsonObject ConnectorMcp::attach(QObject* session,std::function<QJsonArray()> catalog,Invoke invoke,
                                 std::function<void(Value)> cancel) {
    if (!session || !state_->start(this)) return {};
    detach(session);
    const auto token = nonce();
    state_->routes.insert(token,{session,std::move(catalog),std::move(invoke),std::move(cancel),{}});
    connect(session,&QObject::destroyed,this,[this,token] {
        for (const auto& p : state_->routes.take(token).pending) p->answer({});
    });
    return {{"type","http"},{"name","maichat"},{"url",QString("http://127.0.0.1:%1/mcp").arg(state_->port)},
            {"headers",QJsonArray{Json{{"name","Authorization"},{"value","Bearer "+token}}}}};
}
// Turn cancellation must also release the waiting HTTP requests, while
// leaving the session route available for a later user prompt.
void ConnectorMcp::cancelPending(QObject* session) {
    for (auto& route : state_->routes) {
        if (route.owner != session) continue;
        for (const auto& call : std::exchange(route.pending,{}))
            call->answer(failure(-32800,"Cancelled"));
    }
}

void ConnectorMcp::detach(QObject* session) {
    for (auto i = state_->routes.begin(); i != state_->routes.end();) {
        if (i->owner != session) { ++i; continue; }
        for (const auto& p : i->pending) p->answer({});
        i = state_->routes.erase(i);
    }
}
