#pragma once

#include <QByteArray>
#include <functional>
#include <memory>

namespace session {
class Session;
}

/** @brief 绑定桌面活会话的本机 MCP 服务，由 GUI 线程创建和销毁。 */
class QLocalMcpServer {
public:
    QLocalMcpServer(session::Session& session, QByteArray token, std::function<void()> first_model_created = {});
    ~QLocalMcpServer();

    //! @brief 监听回环地址，port 为 0 时由系统分配端口。
    int start(int port);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
