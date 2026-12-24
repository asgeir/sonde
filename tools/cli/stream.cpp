/// @file stream.cpp
/// @brief MCP over a stream of JSON lines: a local socket, or sonde-bridge in a container
///        (design 0047).

#include "stream.h"

#include "bridge.h"
#include "bridgecommand.h"
#include "common.h"
#include "crashreport_p.h"
#include "localname_p.h"

#include <QtCore/QEventLoop>
#include <QtCore/QJsonDocument>
#include <QtCore/QTimer>

#include <algorithm>
#include <chrono>
#include <utility>

namespace Sonde::Cli {

namespace {

/// @brief How often to try the local socket again while waiting for it, in milliseconds.
constexpr int kRetryIntervalMs = 500;
/// @brief The longest one attempt to connect to the local socket may take, in milliseconds.
constexpr int kConnectTimeoutMs = 5000;
/// @brief How long sonde-bridge may take to finish once its input is closed, in milliseconds.
constexpr int kBridgeExitMs = 3000;
/// @brief Milliseconds in a second.
constexpr qint64 kMsPerSecond = 1000;

/// @brief A JSON-RPC request.
QJsonObject rpc(int id, const QString &method, const QJsonObject &params)
{
    return { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
             { QStringLiteral("id"), id },
             { QStringLiteral("method"), method },
             { QStringLiteral("params"), params } };
}

/// @brief Runs an event loop until @p sender emits one of @p events (any of them), or until
///        @p deadline, or for @p ms milliseconds at most, whichever comes first.
template <typename Sender, typename... Signals>
void waitFor(Sender *sender, const QDeadlineTimer &deadline, qint64 ms, Signals... events)
{
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const qint64 remaining = deadline.isForever() ? ms : std::min(ms, deadline.remainingTime());
    timer.start(std::chrono::milliseconds(std::max<qint64>(0, remaining)));
    if (sender != nullptr)
        (QObject::connect(sender, events, &loop, &QEventLoop::quit), ...);
    loop.exec();
}

/// @brief As long as an event loop may wait: a day.
constexpr qint64 kLongWaitMs = 24LL * 60 * 60 * kMsPerSecond;

} // namespace

Stream::Stream(StreamTarget target) : m_target(std::move(target)) { }

Stream::~Stream()
{
    if (m_process && m_process->state() != QProcess::NotRunning) {
        // sonde-bridge exits once its input is closed and every request is answered.
        m_process->closeWriteChannel();
        if (!m_process->waitForFinished(kBridgeExitMs)) {
            m_process->kill();
            m_process->waitForFinished(kBridgeExitMs);
        }
    }
    if (m_socket)
        m_socket->abort();
}

QString Stream::describe() const
{
    if (!m_target.local.isEmpty() && !m_target.origin.isEmpty()) {
        return QStringLiteral("the local socket '%1' (this project's, from %2)")
                .arg(m_target.local, m_target.origin);
    }
    if (!m_target.local.isEmpty() && !m_target.variable.isEmpty()) {
        return QStringLiteral("the local socket '%1' (from %2)")
                .arg(m_target.local, m_target.variable);
    }
    if (!m_target.local.isEmpty())
        return QStringLiteral("the local socket '%1'").arg(m_target.local);
    return QStringLiteral("sonde-bridge in container %1")
            .arg(m_containerId.isEmpty() ? m_target.container : m_containerId);
}

bool Stream::isOpen() const
{
    if (m_socket)
        return m_socket->state() == QLocalSocket::ConnectedState;
    return m_process && m_process->state() != QProcess::NotRunning;
}

namespace {

/// @brief What follows "nothing is listening at" the local socket of @p target: how to tell
///        whether its application runs, and what became of the copy that listened there.
QString notListeningDetail(const StreamTarget &target)
{
    // A name sonde found itself: say how to tell whether its application runs.
    QString status = target.origin.isEmpty()
            ? QString()
            : QStringLiteral("; `sonde status` says whether it is running");
    if (!target.hint.isEmpty())
        status += QStringLiteral("; ") + target.hint;
    // If it crashed, say so (design 0139).
    if (const QString ended = CrashReport::endedNote(target.local); !ended.isEmpty())
        status += u'\n' + ended;
    return status;
}

} // namespace

void Stream::connectLocal()
{
    const QDeadlineTimer deadline(std::chrono::seconds(m_target.waitSeconds));
    // Qt reports a name no socket can have as one nothing listens on: don't wait for it.
    if (const QString problem = LocalName::nameProblem(m_target.local); !problem.isEmpty())
        fail(QStringLiteral("cannot connect to %1: %2").arg(describe(), problem), 1);
    bool announced = false;
    while (true) {
        m_socket = std::make_unique<QLocalSocket>();
        m_socket->connectToServer(m_target.local);
        if (m_socket->state() == QLocalSocket::ConnectingState) {
            waitFor(m_socket.get(), QDeadlineTimer(kConnectTimeoutMs), kConnectTimeoutMs,
                    &QLocalSocket::connected, &QLocalSocket::errorOccurred);
        }
        if (m_socket->state() == QLocalSocket::ConnectedState) {
            m_listener = LocalName::listenerOf(m_socket->socketDescriptor());
            return;
        }
        const bool stillConnecting = m_socket->state() == QLocalSocket::ConnectingState;
        const QLocalSocket::LocalSocketError error = m_socket->error();
        const QString reason = m_socket->errorString();
        m_socket->abort();
        // Only "not there (yet)" is worth waiting for, as with sonde-bridge: a permission
        // error won't go away.
        const bool transient = stillConnecting || error == QLocalSocket::ServerNotFoundError
                || error == QLocalSocket::ConnectionRefusedError
                || error == QLocalSocket::SocketTimeoutError;
        if (error == QLocalSocket::SocketAccessError) {
            fail(QStringLiteral("permission denied for %1: sonde must run as the same user as "
                                "the application")
                         .arg(describe()),
                 1);
        }
        if (!transient)
            fail(QStringLiteral("cannot connect to %1: %2").arg(describe(), reason), 1);
        if (deadline.hasExpired()) {
            const QString status = notListeningDetail(m_target);
            if (m_target.waitSeconds == 0)
                fail(QStringLiteral("nothing is listening at %1%2").arg(describe(), status), 1);
            fail(QStringLiteral("nothing is listening at %1 (waited %2 s)%3")
                         .arg(describe())
                         .arg(m_target.waitSeconds)
                         .arg(status),
                 1);
        }
        if (!announced) {
            printError(QStringLiteral("sonde: waiting for %1").arg(describe()));
            announced = true;
        }
        // An event loop rather than a sleep: a server in this thread (in the tests) keeps
        // running meanwhile.
        waitFor<QObject>(nullptr, deadline, kRetryIntervalMs);
    }
}

void Stream::startDocker()
{
    const QDeadlineTimer deadline(std::chrono::seconds(m_target.waitSeconds));
    m_containerId = waitForContainer(m_target.container, m_target.socket, deadline);
    QStringList args{ QStringLiteral("exec"), QStringLiteral("-i") };
    if (!m_target.user.isEmpty())
        args << QStringLiteral("--user") << m_target.user;
    args << m_containerId << QStringLiteral("sonde-bridge");
    if (m_target.waitSeconds > 0) {
        // What is left of the wait, at least a second (0 would be a single attempt). The
        // bridge would answer initialize itself after --answer-after: not before it gives up.
        const qint64 left = (deadline.remainingTime() + kMsPerSecond - 1) / kMsPerSecond;
        args << QStringLiteral("--wait-timeout") << QString::number(std::max<qint64>(1, left))
             << QStringLiteral("--answer-after") << QString::number(Bridge::kMaxHoldSeconds);
    }
    args << m_target.socket;
    m_process = std::make_unique<QProcess>();
    // What sonde-bridge says on stderr ("connected to ...") is passed on only if it fails:
    // then it says why.
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    m_process->start(QStringLiteral("docker"), args);
    if (!m_process->waitForStarted(-1))
        fail(QStringLiteral("cannot start docker: %1").arg(m_process->errorString()), 1);
}

void Stream::send(const QJsonObject &message)
{
    QIODevice *device = m_socket ? static_cast<QIODevice *>(m_socket.get()) : m_process.get();
    device->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void Stream::passOnBridgeErrors()
{
    if (!m_process)
        return;
    const QString said = QString::fromLocal8Bit(m_process->readAllStandardError()).trimmed();
    if (!said.isEmpty())
        printError(said);
}

void Stream::closedEarly()
{
    if (m_process) {
        passOnBridgeErrors();
        fail(QStringLiteral("%1 exited (status %2) before answering")
                     .arg(describe())
                     .arg(m_process->exitCode()),
             1);
    }
    const QString why = CrashReport::cutOff(m_target.local, m_listener).text;
    fail(QStringLiteral("the server at %1 closed the connection before answering").arg(describe())
                 + (why.isEmpty() ? QString() : u'\n' + why),
         1);
}

QJsonObject Stream::answer(int id, const QDeadlineTimer &deadline)
{
    QIODevice *device = m_socket ? static_cast<QIODevice *>(m_socket.get()) : m_process.get();
    while (true) {
        m_buffer += device->readAll();
        qsizetype newline = 0;
        while ((newline = m_buffer.indexOf('\n')) >= 0) {
            const QByteArray line = m_buffer.left(newline);
            m_buffer.remove(0, newline + 1);
            const QJsonObject message = QJsonDocument::fromJson(line).object();
            // Notifications, and requests from the server, aren't the answer.
            if (message.value(QStringLiteral("id")) == QJsonValue(id)
                && (message.contains(QStringLiteral("result"))
                    || message.contains(QStringLiteral("error")))) {
                return message;
            }
        }
        if (!isOpen())
            closedEarly();
        if (deadline.hasExpired()) {
            passOnBridgeErrors();
            fail(QStringLiteral("timed out"), 1);
        }
        if (m_socket) {
            waitFor(m_socket.get(), deadline, kLongWaitMs, &QLocalSocket::readyRead,
                    &QLocalSocket::disconnected);
        } else {
            waitFor(m_process.get(), deadline, kLongWaitMs, &QProcess::readyReadStandardOutput,
                    &QProcess::finished);
        }
    }
}

void Stream::ensureSession(int timeoutMs)
{
    if (m_initialized && isOpen())
        return;
    m_initialized = false;
    m_buffer.clear();
    if (!m_target.local.isEmpty()) {
        connectLocal();
    } else {
        startDocker();
    }
    const QJsonObject params{
        { QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18") },
        { QStringLiteral("capabilities"), QJsonObject() },
        { QStringLiteral("clientInfo"),
          QJsonObject{ { QStringLiteral("name"), QStringLiteral("sonde") },
                       { QStringLiteral("version"), QStringLiteral(SONDE_VERSION_STRING) } } }
    };
    const int id = m_nextId++;
    send(rpc(id, QStringLiteral("initialize"), params));
    // In a container, sonde-bridge may still be waiting for the application.
    const QJsonObject reply =
            answer(id, QDeadlineTimer(timeoutMs + m_target.waitSeconds * kMsPerSecond));
    if (reply.contains(QStringLiteral("error"))) {
        fail(QStringLiteral("initialize failed: %1")
                     .arg(pyStr(reply.value(QStringLiteral("error"))
                                        .toObject()
                                        .value(QStringLiteral("message")))),
             1);
    }
    m_instructions = reply.value(QStringLiteral("result"))
                             .toObject()
                             .value(QStringLiteral("instructions"))
                             .toString();
    send({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
           { QStringLiteral("method"), QStringLiteral("notifications/initialized") } });
    m_initialized = true;
    if (m_target.expectedExecutable && !m_target.expectedExecutable->isEmpty())
        checkExecutable(timeoutMs);
}

void Stream::checkExecutable(int timeoutMs)
{
    // As Client::checkExecutable() does over HTTP: a fixed name may be another checkout's
    // copy's (designs 0069, 0109).
    const QJsonObject params{ { QStringLiteral("name"), QStringLiteral("app_info") },
                              { QStringLiteral("arguments"), QJsonObject() } };
    const int id = m_nextId++;
    send(rpc(id, QStringLiteral("tools/call"), params));
    const QJsonObject reply = answer(id, QDeadlineTimer(timeoutMs));
    const QString found = reply.value(QStringLiteral("result"))
                                  .toObject()
                                  .value(QStringLiteral("structuredContent"))
                                  .toObject()
                                  .value(QStringLiteral("executable"))
                                  .toString();
    const QString expected = m_target.expectedExecutable.value_or(QString());
    if (!found.isEmpty() && found != expected) {
        fail(QStringLiteral("%1 is %2, not this checkout's %3. Run `sonde endpoint` to find "
                            "this checkout's copy.")
                     .arg(describe(), found, expected),
             1);
    }
}

QJsonObject Stream::request(const QString &method, const QJsonObject &params, int timeoutMs)
{
    ensureSession(timeoutMs);
    const int id = m_nextId++;
    send(rpc(id, method, params));
    const QJsonObject reply = answer(id, QDeadlineTimer(timeoutMs));
    if (reply.contains(QStringLiteral("error"))) {
        fail(pyStr(reply.value(QStringLiteral("error"))
                           .toObject()
                           .value(QStringLiteral("message"))),
             1);
    }
    return reply.value(QStringLiteral("result")).toObject();
}

QString Stream::instructions(int timeoutMs)
{
    ensureSession(timeoutMs);
    return m_instructions;
}

} // namespace Sonde::Cli
