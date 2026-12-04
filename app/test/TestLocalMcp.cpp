#include "FeatureEvents.h"
#include "FeatureSystem.h"
#include "QLocalMcpServer.h"
#include "Session.h"
#include "SessionQuery.h"
#include "SystemPluginManager.h"
#include "UndoStack.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QTimer>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>

namespace {
constexpr auto kToken = "test-zenithgrid-mcp-token";

struct Reply {
    int status;
    QJsonObject body;
};

Reply post(QNetworkAccessManager& client, const QUrl& endpoint, const QJsonObject& message,
    bool authorize = true, const QByteArray& origin = {})
{
    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("Accept", "application/json, text/event-stream");
    request.setRawHeader("MCP-Protocol-Version", "2025-11-25");
    if (authorize)
        request.setRawHeader("Authorization", QByteArray("Bearer ") + kToken);
    if (!origin.isEmpty())
        request.setRawHeader("Origin", origin);
    auto* reply = client.post(request, QJsonDocument(message).toJson());
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    REQUIRE(reply->isFinished());
    const Reply result { reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
        QJsonDocument::fromJson(reply->readAll()).object() };
    reply->deleteLater();
    return result;
}

QJsonObject rpc(const char* method, const QJsonObject& params = {})
{
    return { { "jsonrpc", "2.0" }, { "id", 1 }, { "method", method }, { "params", params } };
}

QJsonObject call(const char* name, const QJsonObject& arguments = {})
{
    return rpc("tools/call", { { "name", name }, { "arguments", arguments } });
}
}

TEST_CASE("MCP client operates the already-running session", "[mcp]")
{
    int argc = 1;
    char name[] = "TestLocalMcp";
    char* argv[] = { name, nullptr };
    QCoreApplication app(argc, argv);
    session::Session session;
    REQUIRE(session.pluginManager().registerPlugin(std::filesystem::path(PRECESS_CREATE_BOX_PLUGIN)));

    auto& features = session.featureSystem();
    REQUIRE(features.setParameter("CreateBox", 6, core::ArgObject::create<ArgTypeEnum::Combo>(2)));
    features.invoke("CreateBox");
    const auto original_models = session.query().listModels();
    REQUIRE(original_models.size() == 1);

    using Event = systems::feature::ModelEvent;
    std::vector<Event> events;
    auto subscription = session.events().subscribe<Event>([&](const Event& event) { events.push_back(event); });
    int first_model_events = 0;
    QLocalMcpServer server(session, kToken, [&] { ++first_model_events; });
    const int port = server.start(0);
    REQUIRE(port > 0);

    QNetworkAccessManager client;
    client.setProxy(QNetworkProxy::NoProxy);
    const QUrl endpoint(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port));
    const auto initialize = rpc("initialize", { { "protocolVersion", "2025-11-25" }, { "capabilities", QJsonObject {} }, { "clientInfo", QJsonObject { { "name", "TestLocalMcp" }, { "version", "1" } } } });
    CHECK(post(client, endpoint, initialize, false).status == 401);
    CHECK(post(client, endpoint, initialize, true, "http://other.example").status == 403);
    const auto handshake = post(client, endpoint, initialize);
    REQUIRE(handshake.status == 200);
    CHECK(handshake.body["result"].toObject()["protocolVersion"].toString() == "2025-11-25");
    auto ready = rpc("notifications/initialized");
    ready.remove("id");
    CHECK(post(client, endpoint, ready).status == 202);
    CHECK(post(client, endpoint, rpc("tools/list")).body["result"].toObject()["tools"].toArray().size() == 2);

    const auto before = post(client, endpoint, call("list_models")).body["result"].toObject()["structuredContent"].toObject()["models"].toArray();
    REQUIRE(before.size() == 1);
    CHECK(before[0].toObject()["model_id"].toInt() == original_models[0].model_id);
    CHECK(post(client, endpoint, call("create_box", { { "length_x", -1 } })).body["result"].toObject()["isError"].toBool());
    CHECK(session.query().listModels().size() == 1);
    CHECK(events.empty());

    const auto reply = post(client, endpoint, call("create_box", { { "length_x", 2 }, { "length_y", 3 }, { "length_z", 4 } }));
    REQUIRE(reply.status == 200);
    const auto result = reply.body["result"].toObject();
    REQUIRE(result["isError"] == QJsonValue(false));
    const auto data = result["structuredContent"].toObject();
    const auto model_id = data["model_id"].toInt(-1);
    const auto component_id = data["component_id"].toInt(-1);
    CHECK(session.query().findModelIdByComponent(component_id) == model_id);
    CHECK(session.query().geometrySummary(component_id).solid_count == 1);
    CHECK(std::ranges::any_of(events, [&](const Event& event) {
        return event.kind == Event::Kind::ModelAdded && event.model_id == model_id;
    }));
    REQUIRE(session.undoStack().undo());
    CHECK_FALSE(session.query().hasModel(model_id));
    CHECK(session.query().hasModel(original_models[0].model_id));
    REQUIRE(session.undoStack().redo());
    CHECK(session.query().hasComponent(component_id));
    CHECK(first_model_events == 0);

    REQUIRE(session.undoStack().undo());
    REQUIRE(session.undoStack().undo());
    REQUIRE(session.query().listModels().empty());
    const auto first_box = post(client, endpoint, call("create_box", { { "length_x", 2 }, { "length_y", 3 }, { "length_z", 4 } }));
    CHECK(first_box.body["result"].toObject()["isError"] == QJsonValue(false));
    CHECK(first_model_events == 1);
}
