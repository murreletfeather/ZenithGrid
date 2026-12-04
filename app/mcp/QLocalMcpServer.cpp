#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#endif
#include <httplib.h>

#include "FeatureSystem.h"
#include "ModelLayer.h"
#include "QLocalMcpServer.h"
#include "Session.h"
#include "SessionQuery.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <spdlog/spdlog.h>
#include <stop_token>
#include <thread>

namespace {
constexpr auto kProtocolVersion = "2025-11-25";
constexpr auto kCreateBox = "CreateBox";
// 与 CreateBoxHandler 的参数声明顺序对应。首版固定新建 Model。
constexpr std::array kBoxFields { "origin_x", "origin_y", "origin_z", "length_x", "length_y", "length_z" };
constexpr std::size_t kOriginFields = 3;

QJsonObject rpcError(const QJsonValue& id, int code, const char* message)
{
    return { { "jsonrpc", "2.0" }, { "id", id },
        { "error", QJsonObject { { "code", code }, { "message", message } } } };
}

QJsonObject toolResult(const QJsonObject& data, const QString& message = {})
{
    const auto output = message.isEmpty() ? QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)) : message;
    return { { "content", QJsonArray { QJsonObject { { "type", "text" }, { "text", output } } } },
        { "isError", data.isEmpty() }, { "structuredContent", data } };
}

bool isBoxAvailable(session::Session& session)
{
    const auto* params = session.featureSystem().params(kCreateBox);
    if (!params || params->count() != kBoxFields.size() + 1)
        return false;
    const auto& types = params->types();
    return std::all_of(types.begin(), types.end() - 1, [](const auto& type) {
        return type.type == ArgTypeEnum::Float;
    }) && types.back().type == ArgTypeEnum::Combo;
}

QJsonArray listTools(session::Session& session)
{
    const QJsonObject empty_schema { { "type", "object" }, { "additionalProperties", false } };
    QJsonArray tools { QJsonObject { { "name", "list_models" },
        { "description", "List models and components in the current ZenithGrid window." },
        { "inputSchema", empty_schema }, { "annotations", QJsonObject { { "readOnlyHint", true } } } } };
    if (isBoxAvailable(session)) {
        QJsonObject properties;
        QJsonArray required;
        for (std::size_t i = 0; i < kBoxFields.size(); ++i) {
            QJsonObject field { { "type", "number" } };
            if (i < kOriginFields) {
                field.insert("default", 0);
            } else {
                field.insert("exclusiveMinimum", 0);
                required.append(kBoxFields[i]);
            }
            properties.insert(kBoxFields[i], field);
        }
        auto schema = empty_schema;
        schema.insert("properties", properties);
        schema.insert("required", required);
        tools.prepend(QJsonObject { { "name", "create_box" },
            { "description", "Create a box in a new model in the current ZenithGrid window. The operation can be undone." },
            { "inputSchema", schema }, { "annotations", QJsonObject { { "destructiveHint", false } } } });
    }
    return tools;
}

QJsonObject listModels(const session::SessionQuery& query)
{
    QJsonArray models;
    for (const auto& model : query.listModels()) {
        QJsonArray components;
        for (const auto& component : query.componentSummaries(model.model_id)) {
            components.append(QJsonObject { { "component_id", component.component_id },
                { "name", QString::fromStdString(component.name) },
                { "has_mesh", component.has_mesh }, { "has_geometry", component.has_geometry } });
        }
        models.append(QJsonObject { { "model_id", model.model_id }, { "name", QString::fromStdString(model.name) },
            { "components", components } });
    }
    return toolResult({ { "models", models } });
}

QJsonObject createBox(session::Session& session, const QJsonObject& arguments, const std::function<void()>& first_model_created)
{
    std::array<double, kBoxFields.size()> values {};
    qsizetype supplied = 0;
    for (std::size_t i = 0; i < kBoxFields.size(); ++i) {
        const auto value = arguments.value(kBoxFields[i]);
        if (value.isUndefined() && i < kOriginFields)
            continue;
        if (!value.isDouble() || !std::isfinite(value.toDouble()) || (i >= kOriginFields && value.toDouble() <= 0))
            return toolResult({}, QStringLiteral("Invalid argument: ") + kBoxFields[i]);
        values[i] = value.toDouble();
        ++supplied;
    }
    if (supplied != arguments.size())
        return toolResult({}, QStringLiteral("Unexpected create_box argument."));
    session.model().assertOperationIdle();

    const auto before = session.query().listModels();
    auto& features = session.featureSystem();
    for (std::size_t i = 0; i < values.size(); ++i)
        features.setParameter(kCreateBox, i, core::ArgObject::create<ArgTypeEnum::Float>(values[i]));
    features.setParameter(kCreateBox, values.size(), core::ArgObject::create<ArgTypeEnum::Combo>(2));
    const auto result = features.invoke(kCreateBox);
    const auto* message = std::any_cast<std::string>(&result);
    // 功能现有返回值是展示文本。用模型状态验证创建，并提取稳定 ID。
    for (const auto& model : session.query().listModels()) {
        if (std::ranges::find(before, model.model_id, &session::ModelSummary::model_id) != before.end())
            continue;
        const auto components = session.query().componentSummaries(model.model_id);
        if (components.size() == 1 && components.front().has_geometry) {
            if (before.empty() && first_model_created)
                first_model_created();
            return toolResult({ { "model_id", model.model_id }, { "component_id", components.front().component_id } });
        }
    }
    return toolResult({}, message ? QString::fromStdString(*message) : QStringLiteral("Box creation failed."));
}

QJsonObject invokeTool(session::Session& session, const QJsonObject& params, const std::function<void()>& first_model_created)
{
    const auto name = params.value("name").toString();
    const auto input = params.value("arguments");
    if (!input.isUndefined() && !input.isObject())
        return toolResult({}, QStringLiteral("Tool arguments must be an object."));
    const auto arguments = input.toObject();
    try {
        if (name == "list_models" && arguments.isEmpty())
            return listModels(session.query());
        if (name == "list_models")
            return toolResult({}, QStringLiteral("list_models takes no arguments."));
        if (name == "create_box" && isBoxAvailable(session))
            return createBox(session, arguments, first_model_created);
        return toolResult({}, QStringLiteral("Unknown or unavailable tool."));
    } catch (const ModelOperationBusy&) {
        return toolResult({}, QStringLiteral("The model is busy. Retry after the active job finishes."));
    } catch (const std::exception& error) {
        spdlog::error("MCP 工具执行失败: {}", error.what());
        return toolResult({}, QStringLiteral("Tool execution failed. See the ZenithGrid log."));
    } catch (...) {
        spdlog::error("MCP 工具执行失败: 未知异常");
        return toolResult({}, QStringLiteral("Tool execution failed. See the ZenithGrid log."));
    }
}

void writeJson(httplib::Response& response, const QJsonObject& json)
{
    response.set_content(QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString(), "application/json");
}

struct PendingCall {
    std::mutex mutex;
    std::condition_variable_any ready;
    std::optional<QJsonObject> result;
};
}

class QLocalMcpServer::Impl {
public:
    Impl(session::Session& session, QByteArray token, std::function<void()> first_model_created)
        : session_(session)
        , authorization_("Bearer " + token.toStdString())
        , first_model_created_(std::move(first_model_created))
    {
        // cpp-httplib 接管任务池的所有权。
        server_.new_task_queue = [] { return std::make_unique<httplib::ThreadPool>(2, 2, 8).release(); };
#ifdef _WIN32
        server_.set_socket_options([](auto socket) {
            httplib::set_socket_opt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
        });
#endif
        server_.set_read_timeout(2).set_write_timeout(2).set_keep_alive_max_count(1).set_payload_max_length(32 * 1024);
        server_.set_pre_request_handler([this](const auto& request, auto& response) {
            return authorize(request, response);
        });
        server_.Post("/mcp", [this](const auto& request, auto& response) { handle(request, response); });
        const auto method_not_allowed = [](const auto&, auto& response) {
            response.status = 405;
            response.set_header("Allow", "POST");
        };
        server_.Get("/mcp", method_not_allowed);
        server_.Delete("/mcp", method_not_allowed);
    }

    ~Impl()
    {
        // 先唤醒等待 GUI 的请求。GUI 线程可安全 join，排队回调随后由 QObject 清理。
        stopping_.request_stop();
        server_.stop();
        if (listener_.joinable())
            listener_.join();
    }

    int start(int port)
    {
        const int bound_port = port == 0 ? server_.bind_to_any_port("127.0.0.1")
                                         : (server_.bind_to_port("127.0.0.1", port) ? port : -1);
        if (bound_port > 0) {
            authority_ = "127.0.0.1:" + std::to_string(bound_port);
            listener_ = std::thread([this] {
                try {
                    server_.listen_after_bind();
                } catch (const std::exception& error) {
                    spdlog::error("MCP 监听失败: {}", error.what());
                }
            });
        }
        return bound_port;
    }

private:
    httplib::Server::HandlerResponse authorize(const httplib::Request& request, httplib::Response& response) const
    {
        using Response = httplib::Server::HandlerResponse;
        const auto origin_count = request.get_header_value_count("Origin");
        if (request.get_header_value_count("Host") != 1 || request.get_header_value("Host") != authority_
            || (origin_count != 0 && (origin_count != 1 || request.get_header_value("Origin") != "http://" + authority_))) {
            response.status = 403;
            return Response::Handled;
        }
        if (request.get_header_value_count("Authorization") != 1 || request.get_header_value("Authorization") != authorization_) {
            response.status = 401;
            response.set_header("WWW-Authenticate", "Bearer");
            return Response::Handled;
        }
        return Response::Unhandled;
    }

    void handle(const httplib::Request& request, httplib::Response& response)
    {
        const auto version = request.get_header_value("MCP-Protocol-Version");
        if (request.has_header("MCP-Protocol-Version") && version != kProtocolVersion
            && version != "2025-06-18" && version != "2025-03-26") {
            response.status = 400;
            return;
        }
        const auto type = request.get_header_value("Content-Type");
        if (type.substr(0, type.find(';')) != "application/json") {
            response.status = 415;
            return;
        }
        QJsonParseError parse_error;
        const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(request.body), &parse_error);
        if (parse_error.error != QJsonParseError::NoError) {
            writeJson(response, rpcError(QJsonValue::Null, -32700, "Parse error"));
            return;
        }
        const auto body = document.object();
        const auto id = body.value("id");
        const auto method = body.value("method").toString();
        const auto params = body.value("params");
        if (body.value("jsonrpc") != QJsonValue("2.0") || method.isEmpty()
            || (!id.isUndefined() && !id.isString() && !id.isDouble())
            || (!params.isUndefined() && !params.isObject())) {
            writeJson(response, rpcError(QJsonValue::Null, -32600, "Invalid Request"));
            return;
        }
        if (id.isUndefined()) {
            response.status = method.startsWith("notifications/") ? 202 : 400;
            return;
        }

        QJsonObject result;
        if (method == "initialize") {
            const auto requested = params.toObject().value("protocolVersion").toString();
            const auto negotiated = requested == "2025-06-18" || requested == "2025-03-26"
                ? requested
                : QString::fromLatin1(kProtocolVersion);
            result = { { "protocolVersion", negotiated },
                { "capabilities", QJsonObject { { "tools", QJsonObject {} } } },
                { "serverInfo", QJsonObject { { "name", "ZenithGrid" }, { "version", PRECESS_MCP_VERSION } } } };
        } else if (method == "tools/list" || method == "tools/call") {
            auto pending = std::make_shared<PendingCall>();
            const bool queued = QMetaObject::invokeMethod(&dispatch_, [this, pending, method, arguments = params.toObject()] {
                if (stopping_.stop_requested())
                    return;
                auto result = method == "tools/list" ? QJsonObject { { "tools", listTools(session_) } }
                                                     : invokeTool(session_, arguments, first_model_created_);
                {
                    std::lock_guard lock(pending->mutex);
                    pending->result.emplace(std::move(result));
                }
                pending->ready.notify_one(); }, Qt::QueuedConnection);
            if (!queued) {
                response.status = 503;
                return;
            }
            std::unique_lock lock(pending->mutex);
            if (!pending->ready.wait(lock, stopping_.get_token(), [&] { return pending->result.has_value(); })) {
                response.status = 503;
                return;
            }
            result = std::move(*pending->result);
        } else if (method != "ping") {
            writeJson(response, rpcError(id, -32601, "Method not found"));
            return;
        }
        writeJson(response, { { "jsonrpc", "2.0" }, { "id", id }, { "result", result } });
    }

    session::Session& session_;
    std::string authorization_;
    std::string authority_;
    std::function<void()> first_model_created_;
    QObject dispatch_;
    std::stop_source stopping_;
    httplib::Server server_;
    std::thread listener_;
};

QLocalMcpServer::QLocalMcpServer(session::Session& session, QByteArray token, std::function<void()> first_model_created)
    : impl_(std::make_unique<Impl>(session, std::move(token), std::move(first_model_created)))
{
}

QLocalMcpServer::~QLocalMcpServer() = default;

int QLocalMcpServer::start(int port)
{
    return impl_->start(port);
}
