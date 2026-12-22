/// @file localtransport.cpp
/// @brief Newline-delimited JSON-RPC over QLocalServer.

// Newline-delimited JSON-RPC over QLocalServer (the MCP stdio framing, on a
// local socket). Each connection is one MCP session.

#include "crashrecord_p.h"
#include "localname_p.h"
#include "peer_p.h"
#include "server_p.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QJsonDocument>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>

#include <algorithm>
#include <cstddef>

namespace Sonde {

namespace {

/// @brief The longest closing the transport waits, for all its connections together, for
///        what ending their sessions wrote.
constexpr int kCloseWriteMs = 200;

} // namespace

LocalTransport::LocalTransport(ServerPrivate *server, ToolProfile profile)
    : d(server), m_profile(profile), m_server(new QLocalServer(this))
{

    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &LocalTransport::onNewConnection);
}

LocalTransport::~LocalTransport()
{
    if (!m_marked.isEmpty()) {
        Detail::CrashRecord::uninstall(m_marked); // a crash from here on isn't Sonde's to record
        LocalName::clearMarker(m_marked, QCoreApplication::applicationPid());
    }
    const auto sockets = m_server->findChildren<QLocalSocket *>();
    // Ending a session writes the end of its subscriptions/listen requests (design 0073),
    // which abort() would throw away while it is still queued: on Windows a named pipe has
    // one write in flight at a time. A client that doesn't read is not waited for long.
    const QDeadlineTimer deadline(kCloseWriteMs);
    for (QLocalSocket *socket : sockets) {
        socket->disconnect(this);
        const QString id = socket->property("sonde_session").toString();
        d->endSession(id);
        while (socket->bytesToWrite() > 0 && !deadline.hasExpired()) {
            if (!socket->waitForBytesWritten(static_cast<int>(deadline.remainingTime())))
                break; // the connection failed, or the time is up
        }
        socket->abort();
    }
}

bool LocalTransport::listen(const QString &name)
{
    if (name.isEmpty()) {
        qWarning("Sonde: empty local server name");
        return false;
    }
    // QLocalServer with socket options binds in a private location and
    // renames into place, which would silently replace a live server's
    // socket. Refuse if somebody is answering on that name.
    {
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(200)) {
            // Say who, here and beside the socket, where the bridge and `sonde status` look
            // (design 0105): an agent rarely sees this process's output.
            const qint64 holder = LocalName::listenerOf(probe.socketDescriptor());
            const QString who =
                    holder > 0 ? QStringLiteral(": ") + LocalName::describe(holder) : QString();
            qWarning("Sonde: local server name '%s' is in use by another process%s",
                     qPrintable(name), qPrintable(who));
            LocalName::writeRefusal(name, QCoreApplication::applicationPid(), holder);
            return false;
        }
    }
    if (m_server->listen(name)) {
        listening();
        return true;
    }
    if (m_server->serverError() == QAbstractSocket::AddressInUseError) {
        // A stale socket file from a crashed process.
        QLocalServer::removeServer(name);
        if (m_server->listen(name)) {
            listening();
            return true;
        }
    }
    const QString problem = LocalName::nameProblem(name);
    qWarning("Sonde: cannot listen on local socket '%s': %s", qPrintable(name),
             qPrintable(problem.isEmpty() ? m_server->errorString() : problem));
    return false;
}

void LocalTransport::listening()
{
    LocalName::clearRefusal(m_server->serverName());
    // Beside the socket, so `sonde` can tell Sonde's from other programs' (design 0136).
    m_marked = m_server->fullServerName();
    LocalName::writeMarker(m_marked, QCoreApplication::applicationPid());
    // A fatal signal is written down beside it (design 0139); an earlier copy's record goes.
    Detail::CrashRecord::forget(m_marked);
    Detail::CrashRecord::install(m_marked);
}

QString LocalTransport::fullServerName() const
{
    return m_server->fullServerName();
}
QString LocalTransport::serverName() const
{
    return m_server->serverName();
}

void LocalTransport::closeSession(const QString &id)
{
    const auto sockets = m_server->findChildren<QLocalSocket *>();
    for (QLocalSocket *socket : sockets) {
        if (socket->property("sonde_session").toString() == id)
            socket->disconnectFromServer(); // after what is written: a refusal's reason
    }
}

/// @brief What Qt buffers of a connection's input that Sonde doesn't read yet (design 0074).
static constexpr qint64 kReadBufferBytes = qint64{ 64 } * 1024;

/// @brief Per-connection state: the socket, its session, and data not yet split into lines.
struct LocalTransport::Connection
{
    QPointer<QLocalSocket> socket; ///< The connection (null once it is gone).
    QString sessionId; ///< The session this connection carries.
    QByteArray buffer; ///< Received bytes not yet handled.
    bool queued = false; ///< handleLines() is queued for this connection.
    bool held = false; ///< Above the write mark: requests wait until the client reads.
    qint64 dropped = 0; ///< Notifications dropped above the write mark, not yet reported.

    /// @brief Writes @p json as one line, if the socket is still connected. Flushed at once,
    ///        without waiting: the thread may block next, as after app_freeze's answer
    ///        (design 0063).
    void write(const QJsonDocument &json) const
    {
        if (socket && socket->state() == QLocalSocket::ConnectedState) {
            socket->write(json.toJson(QJsonDocument::Compact) + '\n');
            socket->flush();
        }
    }
};

void LocalTransport::onNewConnection()
{
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        const SessionPtr session = d->createSession(QStringLiteral("local"), this, m_profile);
        if (!session) {
            // Over the session limit: say why, then close.
            socket->write(QJsonDocument(JsonRpc::error(QJsonValue::Null, JsonRpc::InternalError,
                                                       QStringLiteral("Too many sessions")))
                                  .toJson(QJsonDocument::Compact)
                          + '\n');
            socket->disconnectFromServer();
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            continue;
        }
        // Who is at the other end, for the application to see (design 0033).
        session->peer.pid = Peer::localSocketPeer(socket->socketDescriptor());
        session->peer.executable = Peer::executableOf(session->peer.pid);
        session->peer.parentPid = Peer::parentOf(session->peer.pid);
        session->peer.parentExecutable = Peer::executableOf(session->peer.parentPid);
        const auto conn = std::make_shared<Connection>();
        conn->socket = socket;
        conn->sessionId = session->id;
        socket->setProperty("sonde_session", conn->sessionId);
        // What Sonde doesn't read yet stays with Qt, bounded, so that a connection held
        // above the write mark holds its client back (design 0074).
        socket->setReadBufferSize(kReadBufferBytes);
        d->sessions.value(conn->sessionId)->notify = [this, conn](const QJsonObject &message) {
            if (!conn->socket)
                return false;
            if (d->aboveWriteMark(conn->socket->bytesToWrite())) {
                ++conn->dropped; // the client isn't reading (design 0074)
                return false;
            }
            conn->write(QJsonDocument(message));
            return true;
        };
        connect(socket, &QLocalSocket::readyRead, this, [this, conn] { onReadyRead(conn); });
        connect(socket, &QLocalSocket::bytesWritten, this, [this, conn] { onBytesWritten(conn); });
        connect(socket, &QLocalSocket::disconnected, this, [this, conn, socket] {
            handleLines(conn); // what the client sent before it closed
            d->endSession(conn->sessionId);
            socket->deleteLater();
        });
    }
}

void LocalTransport::onBytesWritten(const std::shared_ptr<Connection> &conn)
{
    if (!conn->socket || (!conn->held && conn->dropped == 0)
        || !d->belowResumeMark(conn->socket->bytesToWrite()))
        return;
    if (conn->dropped > 0) {
        const QJsonObject notice = d->droppedNotice(conn->sessionId, conn->dropped);
        conn->dropped = 0;
        if (!notice.isEmpty())
            conn->write(QJsonDocument(notice));
        d->resumeEventStreams(conn->sessionId); // their gaps, as the extension says (0075)
    }
    if (conn->held) {
        // Queued: bytesWritten can be emitted from inside a write, in the middle of a line.
        conn->held = false;
        QMetaObject::invokeMethod(this, [this, conn] { onReadyRead(conn); }, Qt::QueuedConnection);
    }
}

void LocalTransport::onReadyRead(const std::shared_ptr<Connection> &conn)
{
    if (!conn->socket)
        return;
    if (d->aboveWriteMark(conn->socket->bytesToWrite())) {
        conn->held = true; // onBytesWritten() goes on once the client has read enough
        return;
    }
    conn->buffer += conn->socket->readAll();
    // The lines are handled after this slot returns. A tool may run an event loop
    // (a modal dialog), and while a readyRead slot is running Qt doesn't emit
    // readyRead again: what the client sent meanwhile would wait for its next message.
    if (!conn->queued) {
        conn->queued = true;
        QMetaObject::invokeMethod(
                this,
                [this, conn] {
                    conn->queued = false;
                    handleLines(conn);
                },
                Qt::QueuedConnection);
    }
}

void LocalTransport::handleLines(const std::shared_ptr<Connection> &conn)
{
    // Each line leaves the buffer before it is handled: a tool's event loop may
    // handle the lines after it before this returns.
    qsizetype nl = 0;
    while (conn->socket && (nl = conn->buffer.indexOf('\n')) >= 0) {
        if (d->aboveWriteMark(conn->socket->bytesToWrite())) {
            conn->held = true; // the rest waits until the client reads (design 0074)
            return;
        }
        if (nl > d->limits.maxRequestBytes) {
            // Whole or not, a line over the limit closes the connection.
            qWarning("Sonde: dropping oversized message on local socket");
            conn->buffer.clear();
            conn->socket->abort();
            return;
        }
        const QByteArray line = conn->buffer.left(nl).trimmed();
        conn->buffer.remove(0, nl + 1);
        if (!line.isEmpty())
            handleLine(conn, line);
        if (!d->sessions.contains(conn->sessionId))
            return; // the session ended while handling the line
    }
    if (conn->buffer.size() > d->limits.maxRequestBytes && conn->socket) {
        qWarning("Sonde: dropping oversized message on local socket");
        conn->buffer.clear();
        conn->socket->abort();
    }
}

void LocalTransport::handleLine(const std::shared_ptr<Connection> &conn, const QByteArray &line)
{
    const SessionPtr session = d->sessions.value(conn->sessionId);
    if (!session)
        return;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError) {
        conn->write(QJsonDocument(
                JsonRpc::error(QJsonValue::Null, JsonRpc::ParseError, err.errorString())));
        return;
    }
    if (doc.isArray()) {
        handleBatch(conn, session, doc.array());
        return;
    }
    const QJsonObject message = doc.object();
    ReplyFunction reply;
    if (JsonRpc::expectsResponse(message)) {
        reply = [conn](const QJsonObject &response) {
            if (!response.isEmpty()) // empty: cancelled, and a cancelled request gets no answer
                conn->write(QJsonDocument(response));
        };
    }
    d->handleMessage(session, message, reply);
}

void LocalTransport::handleBatch(const std::shared_ptr<Connection> &conn, const SessionPtr &session,
                                 const QJsonArray &batch)
{
    struct Pending
    {
        QJsonArray responses; ///< Responses so far, in completion order.
        qsizetype remaining = 0; ///< Requests not yet answered.
    };
    if (batch.isEmpty()) {
        conn->write(QJsonDocument(JsonRpc::error(QJsonValue::Null, JsonRpc::InvalidRequest,
                                                 QStringLiteral("Empty batch"))));
        return;
    }
    const auto pending = std::make_shared<Pending>();
    // One more than the requests, taken off after the loop: an answer given at once must
    // not send the batch before the rest has been read.
    pending->remaining = 1 + std::count_if(batch.begin(), batch.end(), [](const auto &v) {
                             return v.isObject() && JsonRpc::expectsResponse(v.toObject());
                         });
    const auto answered = [conn, pending] {
        if (--pending->remaining == 0 && !pending->responses.isEmpty())
            conn->write(QJsonDocument(pending->responses));
    };
    for (const auto &v : batch) {
        if (!v.isObject()) {
            pending->responses.append(
                    JsonRpc::error(QJsonValue::Null, JsonRpc::InvalidRequest,
                                   QStringLiteral("Batch entries must be objects")));
            continue;
        }
        const QJsonObject m = v.toObject();
        if (!JsonRpc::expectsResponse(m)) {
            d->handleMessage(session, m, nullptr);
            continue;
        }
        d->handleMessage(session, m, [pending, answered](const QJsonObject &r) {
            if (!r.isEmpty()) // empty: cancelled, left out of the batch's answer
                pending->responses.append(r);
            answered();
        });
    }
    answered();
}

} // namespace Sonde
