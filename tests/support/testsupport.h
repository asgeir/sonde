#pragma once

/// @file testsupport.h
/// @brief Helpers shared by the Sonde unit tests: event-loop waiting and
///        in-process MCP clients for the local-socket and HTTP transports.

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEventLoop>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QTimer>
#include <QtNetwork/QLocalSocket>
#include <QtNetwork/QTcpSocket>

#include <functional>
#include <memory>

namespace SondeTest {

/// @brief For the tests' main(): on Windows, sends the C runtime's reports (qFatal() and
///        failed assertions in a debug build) to stderr, and stops abort() from asking
///        Windows Error Reporting, so a test that dies (a death test, or an assertion) ends
///        at once instead of waiting for a click on a dialog. Does nothing elsewhere.
void reportCrashesOnStderr();

/// @brief Runs the event loop until @p predicate is true or @p timeoutMs expires.
/// @return Whether the predicate became true.
bool waitUntil(const std::function<bool()> &predicate, int timeoutMs = 5000);

/// @brief Runs the event loop for @p ms milliseconds.
void spin(int ms);

/// @brief Returns a process-unique name with the given prefix (for sockets).
QString uniqueName(const QString &prefix);

/// @brief Concatenates the text blocks of a tool result's content array; for a result with
///        structured content, its `$message`, then its other fields as indented JSON, then
///        its events and trace rows as the lines the tools wrote before design 0040.
QString resultText(const QJsonObject &toolResult);

/// @brief The entry named @p name (in @p library, if given) of a ui_template_list result,
///        among its templates and components; empty if there is none.
QJsonObject templateEntry(const QJsonObject &listResult, const QString &name,
                          const QString &library = QString());

/// @brief Minimal MCP client speaking newline-delimited JSON over QLocalSocket.
///
/// Responses are matched by id; everything without an id (notifications) is
/// collected in notifications().
class LocalClient
{
public:
    /// @brief Connects to the local server @p name; check isConnected().
    explicit LocalClient(const QString &name);

    /// @brief Whether the socket connected.
    bool isConnected() const;

    /// @brief Sends a request and waits for its response.
    /// @return The full JSON-RPC response, or an empty object on timeout.
    QJsonObject request(const QString &method, const QJsonObject &params = { },
                        int timeoutMs = 5000);

    /// @brief Sends a request without waiting; returns the id used.
    int sendRequest(const QString &method, const QJsonObject &params = { });

    /// @brief Waits for the response to request @p id.
    QJsonObject waitForResponse(int id, int timeoutMs = 5000);

    /// @brief Whether the response to request @p id has arrived (and not been collected).
    bool hasResponse(int id) const { return m_responses.contains(id); }

    /// @brief Sends a notification (no id).
    void notify(const QString &method, const QJsonObject &params = { });

    /// @brief Writes raw bytes to the socket.
    void sendRaw(const QByteArray &data);

    /// @brief Performs initialize + notifications/initialized.
    QJsonObject initialize(const QString &protocolVersion = QStringLiteral("2025-06-18"));

    /// @brief Calls a tool and returns its result object (empty on JSON-RPC error).
    QJsonObject callTool(const QString &name, const QJsonObject &arguments = { },
                         int timeoutMs = 5000);

    /// @brief Calls a tool with @p meta as the request's _meta; returns its result object.
    QJsonObject callToolWithMeta(const QString &name, const QJsonObject &arguments,
                                 const QJsonObject &meta, int timeoutMs = 5000);

    /// @brief Calls a tool and returns the concatenated text of its result.
    QString callToolText(const QString &name, const QJsonObject &arguments = { },
                         int timeoutMs = 5000);

    /// @brief Waits until a notification with @p method arrives (counting from @p from).
    bool waitForNotification(const QString &method, int timeoutMs = 3000, qsizetype from = 0);

    /// @brief The params of the first notification with @p method (counting from @p from), or
    ///        an empty object. Others may arrive after it, so the last one isn't it.
    QJsonObject notificationParams(const QString &method, qsizetype from = 0) const;

    /// @brief All notifications received so far.
    const QList<QJsonObject> &notifications() const { return m_notifications; }

    /// @brief Responses that arrived as JSON arrays (legacy batches).
    const QList<QJsonArray> &batches() const { return m_batches; }

    /// @brief The underlying socket.
    QLocalSocket &socket() { return m_socket; }

private:
    /// @brief Parses complete lines from the read buffer.
    void onReadyRead();

    QLocalSocket m_socket; ///< Connection to the server.
    QByteArray m_buffer; ///< Received bytes not yet split into lines.
    QHash<int, QJsonObject> m_responses; ///< Responses not yet collected, by id.
    QList<QJsonObject> m_notifications; ///< Messages without an id.
    QList<QJsonArray> m_batches; ///< Array responses.
    int m_nextId = 1; ///< Next request id.
};

/// @brief A parsed HTTP response.
struct HttpResponse
{
    int status = 0; ///< Status code, 0 if no response arrived.
    QHash<QByteArray, QByteArray> headers; ///< Header fields, names lower-cased.
    QByteArray body; ///< Response body.

    /// @brief The body parsed as a JSON object.
    QJsonObject json() const { return QJsonDocument::fromJson(body).object(); }
    /// @brief A header value by lower-case name.
    QByteArray header(const char *name) const { return headers.value(QByteArray(name)); }
};

/// @brief Sends raw request bytes over a fresh connection and reads @p count responses.
QList<HttpResponse> rawHttp(quint16 port, const QByteArray &request, int count = 1,
                            int timeoutMs = 5000);

/// @brief Sends one HTTP request and returns its response.
HttpResponse http(quint16 port, const QByteArray &method, const QByteArray &path,
                  const QList<QPair<QByteArray, QByteArray>> &headers = { },
                  const QByteArray &body = { }, int timeoutMs = 5000);

/// @brief MCP client for the Streamable HTTP transport.
class HttpClient
{
public:
    /// @brief Creates a client for the server on 127.0.0.1:@p port.
    explicit HttpClient(quint16 port) : m_port(port) { }

    /// @brief Sends initialize and stores the returned session id.
    QJsonObject initialize();
    /// @brief POSTs a JSON-RPC request with the session header.
    QJsonObject request(const QString &method, const QJsonObject &params = { });
    /// @brief POSTs any JSON body with the session header.
    HttpResponse post(const QJsonValue &body,
                      const QList<QPair<QByteArray, QByteArray>> &extraHeaders = { });
    /// @brief The session id from initialize.
    QByteArray sessionId() const { return m_session; }

private:
    quint16 m_port; ///< Server port.
    QByteArray m_session; ///< Mcp-Session-Id from initialize.
    int m_nextId = 1; ///< Next request id.
};

/// @brief An open server-sent-events stream (GET /mcp).
class SseStream
{
public:
    /// @brief Opens the stream for @p session on @p port.
    SseStream(quint16 port, const QByteArray &session);

    /// @brief Waits for the response head; returns the status code.
    int waitForStatus(int timeoutMs = 3000);
    /// @brief Waits until a message with @p method has arrived.
    bool waitForMessage(const QString &method, int timeoutMs = 3000);
    /// @brief Messages received so far.
    const QList<QJsonObject> &messages() const { return m_messages; }
    /// @brief Whether the server closed the stream.
    bool isClosed() const { return m_socket.state() == QAbstractSocket::UnconnectedState; }

private:
    /// @brief Parses received SSE data.
    void onReadyRead();

    QTcpSocket m_socket; ///< Stream connection.
    QByteArray m_buffer; ///< Received bytes not yet parsed.
    int m_status = 0; ///< Response status, 0 until the head arrives.
    QList<QJsonObject> m_messages; ///< Parsed data: payloads.
};

} // namespace SondeTest
