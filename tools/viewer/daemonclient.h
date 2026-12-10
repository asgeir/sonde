#pragma once

/// @file daemonclient.h
/// @brief The viewer's own MCP session with the application (design 0071): mirrors read
///        and write through it, and events come through it, without touching the agent's
///        session that the relay carries.

#include "bridge.h"

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>

#include <functional>
#include <memory>

namespace Sonde::Viewer {

/// @brief An MCP client on a connection the relay's extension opens.
///
/// Requests made before the session is ready wait for it; when the connection closes,
/// every request still waiting is answered with an error.
class DaemonClient : public QObject
{
public:
    /// @brief The answer to a request: its JSON-RPC response, with "result" or "error".
    using Reply = std::function<void(const QJsonObject &response)>;

    /// @brief A client whose connections @p factory makes.
    explicit DaemonClient(Bridge::UpstreamFactory factory, QObject *parent = nullptr);
    ~DaemonClient() override;
    DaemonClient(const DaemonClient &) = delete; ///< Not copyable.
    DaemonClient &operator=(const DaemonClient &) = delete; ///< Not copyable.
    DaemonClient(DaemonClient &&) = delete; ///< Not movable.
    DaemonClient &operator=(DaemonClient &&) = delete; ///< Not movable.

    /// @brief Connects, or connects again, and sets the session up.
    void open();
    /// @brief Closes the connection; requests still waiting fail.
    void close();
    /// @brief Whether the session is set up.
    bool isReady() const { return m_ready; }
    /// @brief The application's serverInfo name, once ready.
    QString serverName() const { return m_serverName; }

    /// @brief Sends @p method with @p params; @p reply gets the response.
    void request(const QString &method, const QJsonObject &params, Reply reply);
    /// @brief Calls tool @p name with @p arguments, its request's _meta @p meta.
    void callTool(const QString &name, const QJsonObject &arguments, Reply reply,
                  const QJsonObject &meta = { });

    /// @brief The session became ready. Called before the requests that waited are sent, so
    ///        what it asks goes first.
    std::function<void()> ready;
    /// @brief The application answered the session's initialize with an error, saying why.
    std::function<void(const QString &why)> refused;
    /// @brief A notification arrived from the application.
    std::function<void(const QJsonObject &notification)> notified;

private:
    /// @brief The connection opened: initialize.
    void onOpened();
    /// @brief The application answered the session's initialize with @p response.
    /// @return Whether the session is ready; false if refused, and closed.
    bool onInitialized(const QJsonObject &response);
    /// @brief Lines arrived.
    void onReadyRead();
    /// @brief The connection closed or failed.
    void onClosed(const QString &why);
    /// @brief Writes request @p id now.
    void send(int id, const QString &method, const QJsonObject &params);

    /// @brief A request waiting to be sent or answered.
    struct Pending
    {
        QString method; ///< Its method.
        QJsonObject params; ///< Its params.
        Reply reply; ///< Gets its response.
        bool sent = false; ///< Whether it was written.
    };

    Bridge::UpstreamFactory m_factory; ///< Makes connections.
    std::unique_ptr<Bridge::Upstream> m_up; ///< The connection, once opened.
    QByteArray m_buffer; ///< Data not yet ending in a newline.
    QHash<int, Pending> m_pending; ///< Requests by id.
    QList<int> m_order; ///< Ids not yet sent, in order.
    int m_nextId = 0; ///< Last id used.
    int m_initializeId = -1; ///< The id of the session's initialize.
    bool m_ready = false; ///< See isReady().
    QString m_serverName; ///< See serverName().
    QString m_refusal; ///< Why the application refused the session, until open() again.
};

} // namespace Sonde::Viewer
