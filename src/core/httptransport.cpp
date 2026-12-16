/// @file httptransport.cpp
/// @brief MCP Streamable HTTP transport on a bare QTcpServer.

// MCP "Streamable HTTP" transport on top of a bare QTcpServer.
//
// Implements just enough HTTP/1.1 for MCP clients: keep-alive, Content-Length
// and chunked request bodies, JSON responses to POST, a server-sent-events
// stream on GET for server -> client notifications, and DELETE to end a
// session. A 2026-07-28 POST has no session: its answer is a server-sent-events
// stream of its own once it has a notification to send (design 0073, phase 2).

#include "server_p.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonDocument>
#include <QtCore/QUrl>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <cstddef>
#include <utility>

namespace Sonde {

/// @brief How long a refused connection stays open after its 503, so the client can read it.
static constexpr int kRefusedLingerMs = 200;
/// @brief What Qt buffers of a connection's input that Sonde doesn't read yet: while a
///        connection is busy, TCP flow control holds its client back beyond this (design 0074).
static constexpr qint64 kReadBufferBytes = qint64{ 64 } * 1024;
/// @brief How long closing waits, for all connections together, for the ends of their
///        2026-07-28 streams to be written (as the local transport does).
static constexpr int kCloseWriteMs = 200;

/// @brief Per-connection parser state.
struct HttpTransport::Connection
{
    QByteArray buffer; ///< Received bytes not yet parsed.
    Http::ParseState parse; ///< How far the request in the buffer was parsed.
    QElapsedTimer
            since; ///< Since the current request started arriving, or since the last activity when idle.
    bool busy = false; ///< Waiting for an asynchronous reply; further requests wait.
    bool streaming = false; ///< Turned into an SSE stream; input closes it.
    bool held = false; ///< Above the write mark: requests wait until the client reads.
    qint64 dropped = 0; ///< Notifications dropped above the write mark, not yet reported.
    /// @brief The sessionless session of the 2026-07-28 request being answered (design 0073).
    QString sessionless;
    /// @brief The answer to the POST being answered became an SSE stream: a 2026-07-28
    ///        request's notifications, or a session call's progress (design 0118).
    bool answerStream = false;
};

/// @brief A session's POST being answered: its requests' answers, by message index.
struct HttpTransport::PendingPost
{
    Request request; ///< The POST.
    bool batch = false; ///< Whether its body was an array.
    QList<QPair<QByteArray, QByteArray>> headers; ///< Extra headers of a JSON answer.
    QList<QJsonValue> ids; ///< Each message's id, for a cancelled one's error.
    QList<QJsonObject> responses; ///< Responses by message index (empty for notifications).
    QList<bool> written; ///< Whether each response went out as an event (design 0118).
    qsizetype remaining = 0; ///< Requests not yet answered.
};

HttpTransport::HttpTransport(ServerPrivate *server, ToolProfile profile)
    : d(server), m_profile(profile), m_server(new QTcpServer(this))
{

    connect(m_server, &QTcpServer::pendingConnectionAvailable, this,
            &HttpTransport::onNewConnection);

    m_pingTimer.setInterval(15000);
    connect(&m_pingTimer, &QTimer::timeout, this, [this] {
        for (const auto &s : std::as_const(m_streams)) {
            if (s && !d->aboveWriteMark(s->bytesToWrite()))
                s->write(": ping\n\n");
        }
        // Collected first: a failed write can close a connection, and take it off the list.
        QList<QPointer<QTcpSocket>> modern;
        for (auto it = m_connections.cbegin(); it != m_connections.cend(); ++it) {
            if (it.value()->answerStream)
                modern.append(it.key());
        }
        for (const auto &s : std::as_const(modern)) {
            if (s && !d->aboveWriteMark(s->bytesToWrite()))
                s->write(": ping\n\n");
        }
    });
    m_pingTimer.start();

    connect(&m_expiryTimer, &QTimer::timeout, this, &HttpTransport::expireSessions);
    applyLimits();

    m_connectionTimer.setInterval(250);
    connect(&m_connectionTimer, &QTimer::timeout, this, &HttpTransport::expireConnections);
    m_connectionTimer.start();
}

HttpTransport::~HttpTransport()
{
    // Sessions carried by this transport cannot be reached any more.
    const auto sessions = d->sessions;
    for (const SessionPtr &s : sessions) {
        if (s->listener == this)
            s->notify = nullptr;
    }
    // A 2026-07-28 request's session is its request's. Ending it writes the end of a
    // subscriptions/listen or events/stream (design 0073), which abort() would throw away
    // while it is still queued; a client that doesn't read is not waited for long.
    for (const SessionPtr &s : sessions) {
        if (s->sessionless && s->listener == this)
            d->endSession(s->id);
    }
    const QDeadlineTimer deadline(kCloseWriteMs);
    const auto sockets = m_connections.keys();
    for (QTcpSocket *socket : sockets) {
        socket->disconnect(this);
        while (socket->bytesToWrite() > 0 && !deadline.hasExpired()) {
            if (!socket->waitForBytesWritten(static_cast<int>(deadline.remainingTime())))
                break; // the connection failed, or the time is up
        }
        socket->abort();
        delete socket;
    }
    m_connections.clear();
}

bool HttpTransport::listen(const QHostAddress &address, quint16 port, const QString &path)
{
    m_path = path.startsWith(QLatin1Char('/')) ? path : QLatin1Char('/') + path;
    if (!m_server->listen(address, port)) {
        qWarning("Sonde: cannot listen on %s:%u: %s", qPrintable(address.toString()), port,
                 qPrintable(m_server->errorString()));
        return false;
    }
    return true;
}

quint16 HttpTransport::port() const
{
    return m_server->serverPort();
}
QHostAddress HttpTransport::address() const
{
    return m_server->serverAddress();
}

void HttpTransport::applyLimits()
{
    // Check a few times per timeout period, at most once a minute; not at all when
    // sessions never expire.
    const std::chrono::milliseconds idle = d->limits.sessionIdleTimeout;
    if (idle.count() <= 0) {
        m_expiryTimer.stop();
        return;
    }
    m_expiryTimer.start(
            qBound(std::chrono::milliseconds(50), idle / 4, std::chrono::milliseconds(60000)));
}

void HttpTransport::sessionEnded(const QString &id)
{
    if (const QPointer<QTcpSocket> s = m_streams.take(id))
        s->disconnectFromHost();
}

void HttpTransport::onNewConnection()
{
    while (QTcpSocket *socket = m_server->nextPendingConnection()) {
        if (m_connections.size() >= d->limits.maxHttpConnections) {
            // Read and drop the client's request, and close a moment after answering: closing
            // while its data is still arriving would reset the connection, and the client
            // could lose the 503 before reading it.
            connect(socket, &QTcpSocket::readyRead, socket, [socket] { socket->readAll(); });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            const QByteArray body = "Too many connections";
            socket->write("HTTP/1.1 503 Service Unavailable\r\nContent-Type: "
                          "text/plain\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n"
                          + body);
            QTimer::singleShot(kRefusedLingerMs, socket,
                               [socket] { socket->disconnectFromHost(); });
            continue;
        }
        socket->setReadBufferSize(kReadBufferBytes);
        const auto conn = std::make_shared<Connection>();
        conn->since.start();
        m_connections.insert(socket, conn);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QTcpSocket::bytesWritten, this,
                [this, socket] { onBytesWritten(socket); });
        connect(socket, &QTcpSocket::disconnected, this,
                [this, socket] { onDisconnected(socket); });
    }
}

void HttpTransport::onDisconnected(QTcpSocket *socket)
{
    const auto closed = m_connections.take(socket);
    // Closing a 2026-07-28 request's connection cancels it (Streamable HTTP, MUST),
    // and nothing more is sent for it.
    if (closed && !closed->sessionless.isEmpty())
        d->endSession(std::exchange(closed->sessionless, { }));
    if (closed && closed->streaming) {
        for (auto it = m_streams.begin(); it != m_streams.end();) {
            if (it.value() == socket || !it.value()) {
                if (const SessionPtr s = d->sessions.value(it.key()))
                    s->notify = nullptr;
                it = m_streams.erase(it);
            } else {
                ++it;
            }
        }
    }
    socket->deleteLater();
}

void HttpTransport::onReadyRead(QTcpSocket *socket)
{
    const auto conn = m_connections.value(socket);
    if (!conn)
        return;
    if (conn->answerStream) {
        // A request pipelined behind an answer that became a stream: it isn't
        // answered here (the stream says Connection: close, so the client sends it again
        // elsewhere), and must not end the request being streamed. Read and dropped, not
        // left unread: closing a socket with unread input can reset the connection, and lose
        // the stream's end before the client reads it (the review of 1.15.0).
        socket->readAll();
        return;
    }
    if (conn->streaming) {
        // Nothing can follow a GET whose response never ends: a client sending more
        // is broken, and what it sends would pile up (design 0074).
        socket->readAll();
        socket->disconnectFromHost();
        return;
    }
    if (d->aboveWriteMark(socket->bytesToWrite())) {
        conn->held = true; // onBytesWritten() goes on once the client has read enough
        return;
    }
    // A busy connection leaves its input with Qt, whose buffer is bounded, so TCP holds the
    // client back; finishPost() reads it once the answer is written (design 0074).
    if (conn->busy)
        return;
    if (conn->buffer.isEmpty())
        conn->since.restart(); // a new request starts arriving
    conn->buffer += socket->readAll();

    // One request at a time: a busy connection waits for its asynchronous reply,
    // and a streaming one no longer takes requests.
    while (!conn->busy && !conn->streaming && m_connections.contains(socket)) {
        Request req;
        int errorStatus = 0;
        Http::ParseLimits limits;
        limits.maxBodyBytes = d->limits.maxRequestBytes;
        const Http::ParseStatus status =
                Http::parseRequest(&conn->buffer, limits, &req, &errorStatus, &conn->parse);
        if (status == Http::ParseStatus::Incomplete)
            return;
        if (status == Http::ParseStatus::Error) {
            req.keepAlive = false;
            writeResponse(socket, errorStatus, { }, { }, { }, req);
            conn->buffer.clear();
            return;
        }
        conn->since.restart();
        handleRequest(socket, req);
        if (m_connections.contains(socket) && d->aboveWriteMark(socket->bytesToWrite())) {
            conn->held = true; // the rest waits until the client reads (design 0074)
            return;
        }
    }
}

void HttpTransport::onBytesWritten(QTcpSocket *socket)
{
    const auto conn = m_connections.value(socket);
    if (conn && conn->answerStream && !conn->sessionless.isEmpty()
        && d->belowResumeMark(socket->bytesToWrite())) {
        d->resumeEventStreams(conn->sessionless); // their gaps, as the extension says (0075)
        return;
    }
    if (!conn || (!conn->held && conn->dropped == 0) || !d->belowResumeMark(socket->bytesToWrite()))
        return;
    if (conn->dropped > 0) {
        const QJsonObject notice = d->droppedNotice(m_streams.key(socket), conn->dropped);
        conn->dropped = 0;
        if (!notice.isEmpty())
            writeEvent(socket, notice);
    }
    if (conn->held) {
        // Queued: bytesWritten can be emitted from inside a write, in the middle of a request.
        conn->held = false;
        QMetaObject::invokeMethod(
                this,
                [self = QPointer<HttpTransport>(this), sock = QPointer<QTcpSocket>(socket)] {
                    if (self && sock)
                        self->onReadyRead(sock);
                },
                Qt::QueuedConnection);
    }
}

void HttpTransport::writeEvent(QTcpSocket *socket, const QJsonObject &message)
{
    socket->write("event: message\ndata: " + QJsonDocument(message).toJson(QJsonDocument::Compact)
                  + "\n\n");
    socket->flush(); // as in writeResponse()
}

bool HttpTransport::originAllowed(const QByteArray &origin) const
{
    // Protects against DNS rebinding: browsers always send Origin, other
    // clients usually don't.
    if (origin.isEmpty() || origin == "null")
        return origin.isEmpty();
    const QString host = QUrl(QString::fromLatin1(origin)).host();
    return host == QLatin1StringView("localhost") || host == QLatin1StringView("127.0.0.1")
            || host == QLatin1StringView("::1") || host.endsWith(QLatin1StringView(".localhost"));
}

void HttpTransport::handleRequest(QTcpSocket *socket, const Request &req)
{
    if (!originAllowed(req.header("origin"))) {
        writeResponse(socket, 403, "Forbidden origin", "text/plain", { }, req);
        return;
    }

    if (req.method == "OPTIONS") {
        writeResponse(socket, 204, { }, { }, { }, req);
        return;
    }

    if (req.path != m_path.toUtf8()) {
        writeResponse(socket, 404, "Not found", "text/plain", { }, req);
        return;
    }

    if (!m_token.isEmpty()
        && !Http::bearerTokenMatches(req.header("authorization"), m_token.toUtf8())) {
        writeResponse(socket, 401, "Unauthorized", "text/plain",
                      { { "WWW-Authenticate", "Bearer" } }, req);
        return;
    }

    if (req.method == "POST") {
        handlePost(socket, req);
    } else if (req.method == "GET") {
        handleGet(socket, req);
    } else if (req.method == "DELETE") {
        const QString id = QString::fromLatin1(req.header("mcp-session-id"));
        const SessionPtr session = d->sessions.value(id);
        if (!session || session->listener != this) {
            writeResponse(socket, 404, "Session not found", "text/plain", { }, req);
            return;
        }
        d->endSession(id);
        writeResponse(socket, 200, { }, { }, { }, req);
    } else {
        writeResponse(socket, 405, { }, { }, { { "Allow", "GET, POST, DELETE, OPTIONS" } }, req);
    }
}

void HttpTransport::handlePost(QTcpSocket *socket, const Request &req)
{
    // 2026-07-28 is told apart by its body, as on the local socket, or by its header; it
    // ignores Mcp-Session-Id (Streamable HTTP, "Earlier revisions").
    const bool modernHeader =
            req.header("mcp-protocol-version") == ServerPrivate::modernProtocolVersion().toLatin1();
    if (const QJsonDocument doc = QJsonDocument::fromJson(req.body); doc.isObject()) {
        const QJsonObject message = doc.object();
        const QString method = message.value(QStringLiteral("method")).toString();
        if ((modernHeader && method != QLatin1StringView("initialize"))
            || (JsonRpc::expectsResponse(message)
                && ServerPrivate::isModernRequest(
                        method, message.value(QStringLiteral("params")).toObject()))) {
            handleModernPost(socket, req, message);
            return;
        }
    } else if (modernHeader && doc.isArray()) {
        writeJsonRpcError(
                socket, 400, JsonRpc::InvalidRequest,
                QStringLiteral("MCP 2026-07-28 has no batches: send one message per POST"), req);
        return;
    }
    bool batch = false;
    const auto messages = parseMessages(socket, req, &batch);
    if (!messages)
        return;
    bool isInitialize = false;
    const SessionPtr session = sessionFor(socket, req, *messages, &isInitialize);
    if (!session)
        return;
    dispatchPost(socket, req, session, *messages, batch, isInitialize);
}

std::optional<QList<QJsonObject>> HttpTransport::parseMessages(QTcpSocket *socket,
                                                               const Request &req, bool *batch)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(req.body, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        writeJsonRpcError(socket, 400, JsonRpc::ParseError, parseError.errorString(), req);
        return std::nullopt;
    }
    QList<QJsonObject> messages;
    *batch = doc.isArray();
    if (doc.isObject())
        messages << doc.object();
    for (const auto &v : doc.array()) {
        if (!v.isObject()) {
            writeJsonRpcError(socket, 400, JsonRpc::InvalidRequest,
                              QStringLiteral("Batch entries must be objects"), req);
            return std::nullopt;
        }
        messages << v.toObject();
    }
    if (messages.isEmpty()) {
        writeJsonRpcError(socket, 400, JsonRpc::InvalidRequest, QStringLiteral("Empty request"),
                          req);
        return std::nullopt;
    }
    return messages;
}

SessionPtr HttpTransport::sessionFor(QTcpSocket *socket, const Request &req,
                                     const QList<QJsonObject> &messages, bool *isInitialize)
{
    // Only a request starts a session: an initialize sent as a notification would hold a
    // session that no client knows the id of (design 0074).
    *isInitialize = std::any_of(messages.cbegin(), messages.cend(), [](const QJsonObject &m) {
        return m.value(QStringLiteral("method")).toString() == QLatin1StringView("initialize")
                && JsonRpc::expectsResponse(m);
    });
    if (*isInitialize) {
        if (messages.size() != 1) {
            writeJsonRpcError(socket, 400, JsonRpc::InvalidRequest,
                              QStringLiteral("initialize must not be part of a batch"), req);
            return nullptr;
        }
        if (SessionPtr session = d->createSession(QStringLiteral("http"), this, m_profile)) {
            session->peer.address = socket->peerAddress(); // for the application (design 0033)
            return session;
        }
        writeJsonRpcError(socket, 503, JsonRpc::InternalError, QStringLiteral("Too many sessions"),
                          req);
        return nullptr;
    }
    const QString id = QString::fromLatin1(req.header("mcp-session-id"));
    if (id.isEmpty()) {
        writeJsonRpcError(socket, 400, JsonRpc::InvalidRequest,
                          QStringLiteral("Missing Mcp-Session-Id header"), req);
        return nullptr;
    }
    SessionPtr session = d->sessions.value(id);
    if (!session || session->listener != this) {
        writeJsonRpcError(socket, 404, JsonRpc::InvalidRequest, QStringLiteral("Session not found"),
                          req);
        return nullptr;
    }
    return session;
}

namespace {

/// @brief A header value of a 2026-07-28 request, decoded if the client had to encode it
///        in Base64 between its markers, for a value that isn't plain ASCII.
QString decodedHeader(const QByteArray &value)
{
    static const QByteArray prefix = "=?base64?";
    static const QByteArray suffix = "?=";
    if (value.startsWith(prefix) && value.endsWith(suffix)
        && value.size() >= prefix.size() + suffix.size()) {
        const QByteArray encoded =
                value.mid(prefix.size(), value.size() - prefix.size() - suffix.size());
        return QString::fromUtf8(QByteArray::fromBase64(encoded));
    }
    return QString::fromUtf8(value);
}

/// @brief The body value that Mcp-Name names for @p method, or a null string if the method
///        has none.
QString nameInBody(const QString &method, const QJsonObject &params)
{
    if (method == QLatin1StringView("tools/call") || method == QLatin1StringView("prompts/get"))
        return params.value(QStringLiteral("name")).toString(QStringLiteral(""));
    if (method == QLatin1StringView("resources/read"))
        return params.value(QStringLiteral("uri")).toString(QStringLiteral(""));
    return { };
}

} // namespace

QJsonObject HttpTransport::headerMismatch(const Request &req, const QJsonObject &message)
{
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    const auto error = [&id](const QString &text) {
        return JsonRpc::error(id, JsonRpc::HeaderMismatch,
                              QStringLiteral("Header mismatch: ") + text);
    };
    const QByteArray version = req.header("mcp-protocol-version");
    if (version.isEmpty())
        return error(QStringLiteral("the MCP-Protocol-Version header is missing"));
    const QJsonValue bodyVersion = params.value(QStringLiteral("_meta"))
                                           .toObject()
                                           .value(QStringLiteral("io.modelcontextprotocol/"
                                                                 "protocolVersion"));
    if (bodyVersion.isString() && bodyVersion.toString() != QString::fromLatin1(version)) {
        return error(QStringLiteral("MCP-Protocol-Version header value '%1' does not match body "
                                    "value '%2'")
                             .arg(QString::fromLatin1(version), bodyVersion.toString()));
    }
    const QByteArray headerMethod = req.header("mcp-method");
    if (headerMethod.isEmpty())
        return error(QStringLiteral("the Mcp-Method header is missing"));
    if (QString::fromUtf8(headerMethod) != method) {
        return error(QStringLiteral("Mcp-Method header value '%1' does not match body value '%2'")
                             .arg(QString::fromUtf8(headerMethod), method));
    }
    const QString name = nameInBody(method, params);
    if (name.isNull())
        return { };
    if (!req.headers.contains("mcp-name"))
        return error(QStringLiteral("the Mcp-Name header is missing"));
    if (const QString headerName = decodedHeader(req.header("mcp-name")); headerName != name) {
        return error(QStringLiteral("Mcp-Name header value '%1' does not match body value '%2'")
                             .arg(headerName, name));
    }
    return { };
}

void HttpTransport::handleModernPost(QTcpSocket *socket, const Request &req,
                                     const QJsonObject &message)
{
    const QJsonValue id = message.value(QStringLiteral("id"));
    const auto reject = [&](int status, const QJsonObject &error) {
        writeResponse(socket, status, QJsonDocument(error).toJson(QJsonDocument::Compact),
                      "application/json", { }, req);
    };
    if (d->hasApproval) {
        // No session to approve: a dual-era client falls back to initialize on this error,
        // which isn't a 2026-07-28 one, and is approved in a session (decision 2).
        reject(400,
               JsonRpc::error(id, JsonRpc::InvalidRequest,
                              QStringLiteral("Missing Mcp-Session-Id header: this "
                                             "application approves each client, so it "
                                             "serves MCP 2026-07-28, which has no "
                                             "sessions, only on its local socket; "
                                             "initialize with an earlier version")));
        return;
    }
    if (!message.contains(QStringLiteral("method"))) {
        reject(400,
               JsonRpc::error(QJsonValue::Null, JsonRpc::InvalidRequest,
                              QStringLiteral("MCP 2026-07-28 clients send no responses")));
        return;
    }
    if (!JsonRpc::expectsResponse(message)) {
        // 2026-07-28 defines none from the client over HTTP; cancelling is closing the stream.
        writeResponse(socket, 202, { }, { }, { }, req);
        return;
    }
    // Answered before anything else, with 400, so that a dual-era client can tell them from a
    // legacy server's errors (Streamable HTTP, "Backward compatibility").
    if (const QJsonObject error = headerMismatch(req, message); !error.isEmpty()) {
        reject(400, error);
        return;
    }
    if (const QJsonObject error = ServerPrivate::modernMetaError(
                id, message.value(QStringLiteral("params")).toObject());
        !error.isEmpty()) {
        reject(400, error);
        return;
    }

    const SessionPtr session = d->createSessionless(QStringLiteral("http"), this, m_profile);
    session->peer.address = socket->peerAddress();
    const auto conn = m_connections.value(socket);
    conn->busy = true; // later pipelined requests wait
    conn->sessionless = session->id;

    // Only the request's own notifications reach its session; the first turns the answer
    // into a stream. Above the write mark they are dropped; event streams catch up (0074).
    Request head = req;
    head.body.clear();
    const QPointer<HttpTransport> self(this);
    const QPointer<QTcpSocket> sock(socket);
    session->notify = answerStreamWriter(socket, head);
    const QString sessionId = session->id;
    d->handleMessage(session, message, [self, sock, head, sessionId](const QJsonObject &response) {
        if (self)
            self->finishModern(sock, head, sessionId, response);
    });
}

void HttpTransport::startAnswerStream(QTcpSocket *socket, const Request &req)
{
    const auto conn = m_connections.value(socket);
    if (!conn || conn->answerStream)
        return;
    conn->answerStream = true;
    conn->streaming = true; // nothing can follow a response that ends with its connection
    // Requests pipelined behind it aren't answered here: the stream says Connection: close,
    // so the client sends them again elsewhere. Read and dropped now, and as more arrives
    // (onReadyRead), rather than left unread: closing a socket with unread input can reset
    // the connection, and lose the stream's end before the client reads it.
    conn->buffer.clear();
    conn->parse = { };
    socket->readAll();
    QByteArray head = "HTTP/1.1 200 OK\r\n"
                      "Content-Type: text/event-stream\r\n"
                      "Cache-Control: no-cache\r\n"
                      "X-Accel-Buffering: no\r\n"
                      "Connection: close\r\n";
    const QByteArray origin = req.header("origin");
    if (!origin.isEmpty())
        head += "Access-Control-Allow-Origin: " + origin + "\r\nVary: Origin\r\n";
    head += "\r\n";
    socket->write(head);
}

NotifyFunction HttpTransport::answerStreamWriter(QTcpSocket *socket, const Request &head)
{
    const QPointer<HttpTransport> self(this);
    const QPointer<QTcpSocket> sock(socket);
    const std::weak_ptr<Connection> weak = m_connections.value(socket);
    return [self, sock, weak, head](const QJsonObject &notification) {
        const auto c = weak.lock();
        if (!self || !sock || !c || sock->state() != QAbstractSocket::ConnectedState)
            return false;
        if (self->d->aboveWriteMark(sock->bytesToWrite()))
            return false; // the client isn't reading (design 0074)
        self->startAnswerStream(sock, head);
        self->writeEvent(sock, notification);
        return true;
    };
}

void HttpTransport::finishModern(QTcpSocket *socket, const Request &req, const QString &sessionId,
                                 const QJsonObject &response)
{
    const auto conn = socket ? m_connections.value(socket) : nullptr;
    if (!conn || conn->sessionless != sessionId) {
        d->endSession(sessionId); // its client went: nothing more is sent for it
        return;
    }
    conn->sessionless.clear();
    if (conn->answerStream) {
        // The final response ends the stream, and the connection with it.
        if (!response.isEmpty())
            writeEvent(socket, response);
        socket->disconnectFromHost();
    } else if (response.isEmpty()) {
        socket->disconnectFromHost(); // cancelled before it streamed: nobody waits
    } else {
        const int code = response.value(QStringLiteral("error"))
                                 .toObject()
                                 .value(QStringLiteral("code"))
                                 .toInt();
        // An unknown method is 404 in 2026-07-28 (Streamable HTTP, MUST).
        finishPost(socket, req, QJsonDocument(response).toJson(QJsonDocument::Compact), { },
                   code == JsonRpc::MethodNotFound ? 404 : 200);
    }
    d->endSession(sessionId); // already answered: ends nothing the client waits on
}

namespace {

/// @brief The body answering a POST: the single response, or an array of the batch's responses.
QByteArray postBody(const QList<QJsonObject> &responses, bool batch)
{
    if (!batch)
        return QJsonDocument(responses.constFirst()).toJson(QJsonDocument::Compact);
    QJsonArray array;
    for (const QJsonObject &r : responses) {
        if (!r.isEmpty()) // notifications and cancelled requests have no response
            array.append(r);
    }
    if (array.isEmpty())
        return { }; // every request was cancelled: answered with 202
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

} // namespace

void HttpTransport::finishPost(QTcpSocket *socket, const Request &req, const QByteArray &body,
                               const QList<QPair<QByteArray, QByteArray>> &headers, int status)
{
    if (const auto c = m_connections.value(socket)) {
        c->busy = false;
        // Idle from the response, not the request: a sweep before the queued call below
        // would otherwise close a keep-alive connection whose call took longer than
        // requestTimeout.
        c->since.restart();
    }
    if (body.isEmpty()) {
        writeResponse(socket, 202, { }, { }, headers, req);
    } else {
        writeResponse(socket, status, body, "application/json", headers, req);
    }
    // Continue with any pipelined request that arrived meanwhile.
    QMetaObject::invokeMethod(
            this,
            [self = QPointer<HttpTransport>(this), sock = QPointer<QTcpSocket>(socket)] {
                if (self && sock)
                    self->onReadyRead(sock);
            },
            Qt::QueuedConnection);
}

void HttpTransport::dispatchPost(QTcpSocket *socket, const Request &req, const SessionPtr &session,
                                 const QList<QJsonObject> &messages, bool batch, bool isInitialize)
{
    const qsizetype requestCount =
            std::count_if(messages.cbegin(), messages.cend(), JsonRpc::expectsResponse);
    if (requestCount == 0) {
        for (const QJsonObject &m : messages)
            d->handleMessage(session, m, nullptr);
        writeResponse(socket, 202, { }, { }, { }, req);
        return;
    }

    // The connection is busy (later pipelined requests wait) until every request is answered.
    const auto pending = std::make_shared<PendingPost>();
    pending->request = req;
    pending->batch = batch;
    pending->responses.resize(messages.size());
    pending->written.resize(messages.size());
    for (const QJsonObject &m : messages)
        pending->ids.append(m.value(QStringLiteral("id")));
    pending->remaining = requestCount;
    m_connections.value(socket)->busy = true;

    if (isInitialize) {
        pending->headers.append({ "Mcp-Session-Id", session->id.toLatin1() });
        // A client that hangs up while the application decides whether to let it in has
        // given up: end the session, as the local socket does, rather than let it in later
        // with nobody there (design 0033).
        connect(
                socket, &QTcpSocket::disconnected, this,
                [this, weak = std::weak_ptr<Session>(session)] {
                    const SessionPtr s = weak.lock();
                    if (s && s->admission == Session::Admission::Waiting)
                        d->endSession(s->id);
                },
                Qt::SingleShotConnection);
    }

    // A call's progress goes on this answer, never on the GET stream (design 0118).
    session->progressOnRequest = true;
    Request head = req;
    head.body.clear();
    const QPointer<HttpTransport> self(this);
    const QPointer<QTcpSocket> sock(socket);
    const std::weak_ptr<Session> weakSession = session;
    for (qsizetype i = 0; i < messages.size(); ++i) {
        if (!JsonRpc::expectsResponse(messages.at(i))) {
            d->handleMessage(session, messages.at(i), nullptr);
            continue;
        }
        // An id the session is still answering is refused (design 0074): its call's progress
        // stays where it goes.
        const QString key = requestKey(messages.at(i).value(QStringLiteral("id")));
        const bool owns = !session->requestStreams.contains(key);
        if (owns)
            session->requestStreams.insert(key, answerStreamWriter(socket, head));
        d->handleMessage(
                session, messages.at(i),
                [self, sock, pending, i, key, owns, weakSession](const QJsonObject &response) {
                    const SessionPtr s = weakSession.lock();
                    if (s && owns)
                        s->requestStreams.remove(key); // answered: no more progress
                    if (self && sock)
                        self->postAnswered(sock, pending, i, response);
                });
    }
}

void HttpTransport::postAnswered(QTcpSocket *socket, const std::shared_ptr<PendingPost> &pending,
                                 qsizetype index, const QJsonObject &response)
{
    // A cancelled request is left out of a batch's answer, and out of a stream, which can
    // end without it; alone in a JSON answer it is answered with an error, since that needs
    // some answer (design 0074).
    const auto conn = m_connections.value(socket);
    const bool streamed = conn && conn->answerStream;
    const QJsonValue id = response.isEmpty() ? pending->ids.value(index) : QJsonValue();
    const QJsonObject answer = response.isEmpty() && !pending->batch && !streamed
            ? JsonRpc::error(id, JsonRpc::Cancelled, QStringLiteral("Cancelled"))
            : response;
    pending->responses.replace(index, answer);
    if (conn && conn->answerStream && !answer.isEmpty()) {
        writeEvent(socket, answer);
        pending->written.replace(index, true);
    }
    if (--pending->remaining == 0)
        completePost(socket, pending);
}

void HttpTransport::completePost(QTcpSocket *socket, const std::shared_ptr<PendingPost> &pending)
{
    const auto conn = m_connections.value(socket);
    if (!conn || !conn->answerStream) {
        finishPost(socket, pending->request, postBody(pending->responses, pending->batch),
                   pending->headers);
        return;
    }
    // Those answered before it streamed, then the end of the stream and its connection.
    for (qsizetype i = 0; i < pending->responses.size(); ++i) {
        if (!pending->written.at(i) && !pending->responses.at(i).isEmpty())
            writeEvent(socket, pending->responses.at(i));
    }
    socket->disconnectFromHost();
}

void HttpTransport::handleGet(QTcpSocket *socket, const Request &req)
{
    if (!req.header("accept").contains("text/event-stream")) {
        writeResponse(socket, 405, { }, { }, { { "Allow", "POST, DELETE, OPTIONS" } }, req);
        return;
    }
    const QString id = QString::fromLatin1(req.header("mcp-session-id"));
    if (id.isEmpty()) {
        writeResponse(socket, 400, "Missing Mcp-Session-Id header", "text/plain", { }, req);
        return;
    }
    const SessionPtr session = d->sessions.value(id);
    if (!session || session->listener != this) {
        writeResponse(socket, 404, "Session not found", "text/plain", { }, req);
        return;
    }

    // One stream per session; a new GET replaces the old one.
    if (const QPointer<QTcpSocket> old = m_streams.take(id); old && old != socket)
        old->disconnectFromHost();

    QByteArray head = "HTTP/1.1 200 OK\r\n"
                      "Content-Type: text/event-stream\r\n"
                      "Cache-Control: no-cache\r\n"
                      "Connection: keep-alive\r\n";
    const QByteArray origin = req.header("origin");
    if (!origin.isEmpty())
        head += "Access-Control-Allow-Origin: " + origin + "\r\n";
    head += "\r\n: stream open\n\n";
    socket->write(head);

    m_connections.value(socket)->streaming = true;
    m_streams.insert(id, socket);
    const QPointer<QTcpSocket> sock(socket);
    const std::weak_ptr<Connection> weak = m_connections.value(socket);
    session->notify = [this, sock, weak](const QJsonObject &message) {
        if (!sock)
            return false;
        if (d->aboveWriteMark(sock->bytesToWrite())) {
            if (const auto conn = weak.lock())
                ++conn->dropped; // the client isn't reading (design 0074)
            return false;
        }
        writeEvent(sock, message);
        return true;
    };
}

void HttpTransport::writeResponse(QTcpSocket *socket, int status, const QByteArray &body,
                                  const QByteArray &contentType,
                                  const QList<QPair<QByteArray, QByteArray>> &headers,
                                  const Request &request)
{
    QByteArray out =
            "HTTP/1.1 " + QByteArray::number(status) + ' ' + Http::reasonPhrase(status) + "\r\n";
    if (!contentType.isEmpty())
        out += "Content-Type: " + contentType + "\r\n";
    if (status != 204)
        out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    for (const auto &h : headers)
        out += h.first + ": " + h.second + "\r\n";

    const QByteArray origin = request.header("origin");
    if (!origin.isEmpty() && originAllowed(origin)) {
        out += "Access-Control-Allow-Origin: " + origin
                + "\r\n"
                  "Access-Control-Expose-Headers: Mcp-Session-Id\r\n"
                  "Vary: Origin\r\n";
        if (request.method == "OPTIONS") {
            out += "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n"
                   "Access-Control-Allow-Headers: Content-Type, Accept, Authorization, "
                   "Mcp-Session-Id, Mcp-Protocol-Version, Mcp-Method, Mcp-Name, "
                   "Last-Event-ID\r\n"
                   "Access-Control-Max-Age: 86400\r\n";
        }
    }
    out += request.keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    out += "\r\n";
    out += body;
    socket->write(out);
    // At once, without waiting: the thread may block next, as after app_freeze's answer
    // (design 0063).
    socket->flush();
    if (!request.keepAlive)
        socket->disconnectFromHost();
}

void HttpTransport::writeJsonRpcError(QTcpSocket *socket, int status, int code,
                                      const QString &message, const Request &request)
{
    const QByteArray body = QJsonDocument(JsonRpc::error(QJsonValue::Null, code, message))
                                    .toJson(QJsonDocument::Compact);
    writeResponse(socket, status, body, "application/json", { }, request);
}

void HttpTransport::expireSessions()
{
    if (d->limits.sessionIdleTimeout.count() <= 0)
        return; // sessions never expire
    const auto sessions = d->sessions;
    for (const SessionPtr &s : sessions) {
        // A sessionless one lasts as long as its request, and ends with its connection.
        if (s->listener != this || s->sessionless || m_streams.value(s->id)
            || !s->activeCalls.isEmpty())
            continue;
        if (s->lastActivity.hasExpired(d->limits.sessionIdleTimeout.count()))
            d->endSession(s->id);
    }
}

void HttpTransport::expireConnections()
{
    const qint64 timeout = d->limits.requestTimeout.count();
    const auto sockets = m_connections.keys();
    for (QTcpSocket *socket : sockets) {
        const auto conn = m_connections.value(socket);
        if (!conn || conn->busy || conn->streaming || !conn->since.hasExpired(timeout))
            continue;
        if (conn->buffer.isEmpty()) {
            socket->disconnectFromHost(); // idle keep-alive connection
            continue;
        }
        Request partial;
        partial.keepAlive = false;
        conn->buffer.clear();
        conn->parse = { };
        writeResponse(socket, 408, "Request timed out", "text/plain", { }, partial);
    }
}

} // namespace Sonde
