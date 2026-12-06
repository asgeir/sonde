/// @file bridge.cpp
/// @brief The bridge between stdio and a Sonde local socket server, which `sonde-bridge` and
///        `sonde bridge` both run (design 0030).

// sonde-bridge: exposes a Sonde local-socket server as a stdio MCP server.
//
//   sonde-bridge [--wait | --wait-timeout SECONDS] [--reconnect [--hold SECONDS]] <local server name or path>
//
// Lines read from stdin are forwarded to the socket and lines from the socket
// are written to stdout, so any stdio-only MCP client can talk to an
// application that called Server::listenLocal(). Diagnostics go to stderr.
//
// When stdin closes, the bridge still delivers everything it has read and
// waits (up to kDrainTimeoutMs) for the responses to the requests it passed
// on, so piping a fixed list of requests through it works.
//
// With --reconnect, the bridge outlives the application: when the connection
// closes (the application exited or is restarting), it answers the requests
// left unanswered with an error, holds new ones (for 15 s, or --hold), and
// reconnects when the application is back. It then replays the client's
// handshake (initialize, notifications/initialized, logging/setLevel and
// resource subscriptions) with ids of its own, swallows the answers, and tells
// the client the tool and resource lists may have changed. So the MCP client
// keeps one working connection across any number of restarts.
//
// A bridge that waits (--wait, --reconnect) and still has no application when the client
// has waited --answer-after seconds (2) for its initialize answers the client itself, with
// no tools (design 0038). When the application comes, it replays the handshake as after a
// restart, and the client fetches the application's tools on tools/list_changed.

#include "bridge.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QHash>
#include <QtCore/QProcess>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtNetwork/QLocalSocket>

#include <functional>
#include <memory>
#include <mutex>

#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

namespace Sonde::Bridge {

namespace {

/// @brief How often a waiting bridge retries the connection.
constexpr int kRetryIntervalMs = 500;
/// @brief After stdin closes, the longest the bridge waits for outstanding responses.
constexpr int kDrainTimeoutMs = 30000;
/// @brief JSON-RPC error code for "the application is not connected" (server-defined range).
constexpr int kNotConnectedCode = -32000;
/// @brief Prefix of the ids the bridge uses for its own (replayed) requests.
constexpr QLatin1StringView kOwnIdPrefix("sonde-bridge:");

/// @brief What the bridge tells the client while it answers for an application that isn't
///        running yet (design 0038, decision 4).
constexpr QLatin1StringView kWaitingInstructions(
        "The application isn't running yet, so this server has no tools. Start it (with "
        "`sonde start`, or as your project does); its tools appear here once it is up. Then "
        "`sonde describe` prints the application's full instructions: read them before using "
        "the tools.");

/// @brief The messages in a JSON-RPC line: one object, or the elements of a batch.
QList<QJsonObject> messagesIn(const QByteArray &line)
{
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    QList<QJsonObject> out;
    if (doc.isObject()) {
        out << doc.object();
    } else {
        for (const auto &m : doc.array())
            out << m.toObject();
    }
    return out;
}

/// @brief An id as a hash key (its compact JSON text, so 1 and "1" differ).
QString idKey(const QJsonValue &id)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray{ id }).toJson(QJsonDocument::Compact));
}

/// @brief The ids of the requests (@p requests true: have a method) or responses
///        (false: no method) in @p line, by idKey().
QHash<QString, QJsonValue> messageIds(const QByteArray &line, bool requests)
{
    QHash<QString, QJsonValue> ids;
    for (const QJsonObject &o : messagesIn(line)) {
        if (o.contains(QStringLiteral("id")) && o.contains(QStringLiteral("method")) == requests)
            ids.insert(idKey(o.value(QStringLiteral("id"))), o.value(QStringLiteral("id")));
    }
    return ids;
}

/// @brief One line of JSON-RPC: @p message, compact, with a newline.
QByteArray jsonLine(const QJsonObject &message)
{
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}

/// @brief A JSON-RPC error response to @p id saying the application is not connected.
QByteArray notConnectedError(const QJsonValue &id, const QString &message)
{
    return jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                      { QStringLiteral("id"), id },
                      { QStringLiteral("error"),
                        QJsonObject{ { QStringLiteral("code"), kNotConnectedCode },
                                     { QStringLiteral("message"), message } } } });
}

/// @brief What the client set up on its connection, so it can be replayed to a restarted application.
class Handshake
{
public:
    /// @brief Notes the parts of a client message that set up the session.
    void observe(const QJsonObject &message)
    {
        const QString method = message.value(QStringLiteral("method")).toString();
        const QJsonObject params = message.value(QStringLiteral("params")).toObject();
        if (method == QLatin1StringView("initialize")) {
            m_initialize = params;
            m_initialized = false;
            m_logLevel = { };
            m_subscriptions.clear();
        } else if (method == QLatin1StringView("notifications/initialized")) {
            m_initialized = true;
        } else if (method == QLatin1StringView("logging/setLevel")) {
            m_logLevel = params;
        } else if (method == QLatin1StringView("resources/subscribe")) {
            m_subscriptions.insert(params.value(QStringLiteral("uri")).toString());
        } else if (method == QLatin1StringView("resources/unsubscribe")) {
            m_subscriptions.remove(params.value(QStringLiteral("uri")).toString());
        }
    }

    /// @brief Whether the client has sent initialize (so there is something to replay).
    bool isEmpty() const { return m_initialize.isEmpty(); }

    /// @brief The lines that set the session up again; @p ids receives the keys of the requests among them.
    QByteArray replay(QSet<QString> *ids)
    {
        QByteArray out;
        const auto request = [&](const QString &method, const QJsonObject &params) {
            const QString id = kOwnIdPrefix + QString::number(++m_nextId);
            ids->insert(idKey(id));
            out += jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                              { QStringLiteral("id"), id },
                              { QStringLiteral("method"), method },
                              { QStringLiteral("params"), params } });
        };
        request(QStringLiteral("initialize"), m_initialize);
        m_initializeKey = idKey(kOwnIdPrefix + QString::number(m_nextId));
        if (m_initialized) {
            out += jsonLine(
                    { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                      { QStringLiteral("method"), QStringLiteral("notifications/initialized") } });
        }
        if (!m_logLevel.isEmpty())
            request(QStringLiteral("logging/setLevel"), m_logLevel);
        for (const QString &uri : m_subscriptions)
            request(QStringLiteral("resources/subscribe"), { { QStringLiteral("uri"), uri } });
        return out;
    }

    /// @brief The key of the replayed initialize's id (see idKey()), once replay() has run.
    QString initializeKey() const { return m_initializeKey; }

    /// @brief The protocol version the client asked for in its initialize.
    QString requestedVersion() const
    {
        return m_initialize.value(QStringLiteral("protocolVersion")).toString();
    }

private:
    QString m_initializeKey; ///< idKey() of the last replayed initialize.
    QJsonObject m_initialize; ///< Params of the client's initialize.
    bool m_initialized = false; ///< Whether it sent notifications/initialized.
    QJsonObject m_logLevel; ///< Params of its last logging/setLevel.
    QSet<QString> m_subscriptions; ///< Resources it subscribed to.
    int m_nextId = 0; ///< Counter for the bridge's own request ids.
};

/// @brief Why a connection attempt failed.
struct Failure
{
    bool transient = false; ///< Worth waiting for: the server isn't there yet.
    bool accessDenied = false; ///< The socket is there, but this user may not use it.
    QString message; ///< What went wrong.
};

/// @brief What the bridge talks to: a local socket, or a child process that talks to one
///        (design 0051). Reports through the callbacks the bridge sets.
class Upstream
{
public:
    Upstream() = default;
    Upstream(const Upstream &) = delete; ///< Not copyable.
    Upstream &operator=(const Upstream &) = delete; ///< Not copyable.
    Upstream(Upstream &&) = delete; ///< Not movable.
    Upstream &operator=(Upstream &&) = delete; ///< Not movable.
    virtual ~Upstream() = default;

    /// @brief What it is, for messages: the socket's name in quotes, or the container.
    virtual QString name() const = 0;
    /// @brief Starts a connection attempt: opened() or failed() follows.
    virtual void open() = 0;
    /// @brief Whether lines can be written and read.
    virtual bool isOpen() const = 0;
    /// @brief Writes @p data.
    virtual void write(const QByteArray &data) = 0;
    /// @brief What has arrived.
    virtual QByteArray readAll() = 0;
    /// @brief How much is written but not yet sent.
    virtual qint64 bytesToWrite() const = 0;

    std::function<void()> opened; ///< Connected.
    std::function<void(const Failure &)> failed; ///< A connection attempt failed.
    std::function<void()> closed; ///< The connection closed after it opened.
    std::function<void()> readyRead; ///< Data arrived.
    std::function<void()> bytesWritten; ///< Data was sent.
};

/// @brief A Sonde local socket server.
class LocalUpstream : public Upstream
{
public:
    /// @brief The local server @p name.
    explicit LocalUpstream(QString name) : m_name(std::move(name))
    {
        QObject::connect(&m_socket, &QLocalSocket::connected, [this] { opened(); });
        QObject::connect(&m_socket, &QLocalSocket::disconnected, [this] { closed(); });
        QObject::connect(&m_socket, &QLocalSocket::readyRead, [this] { readyRead(); });
        QObject::connect(&m_socket, &QLocalSocket::bytesWritten, [this] { bytesWritten(); });
        QObject::connect(&m_socket, &QLocalSocket::errorOccurred,
                         [this](QLocalSocket::LocalSocketError error) {
                             // A closed connection is reported by disconnected().
                             if (m_socket.state() == QLocalSocket::ConnectedState
                                 || error == QLocalSocket::PeerClosedError)
                                 return;
                             // Only "not there (yet)" is worth waiting for.
                             Failure f;
                             f.transient = error == QLocalSocket::ServerNotFoundError
                                     || error == QLocalSocket::ConnectionRefusedError
                                     || error == QLocalSocket::SocketTimeoutError;
                             f.accessDenied = error == QLocalSocket::SocketAccessError;
                             f.message = m_socket.errorString();
                             failed(f);
                         });
    }
    /// @brief Closes the connection without telling the bridge, which is going too.
    ~LocalUpstream() override { m_socket.disconnect(); }
    LocalUpstream(const LocalUpstream &) = delete; ///< Not copyable.
    LocalUpstream &operator=(const LocalUpstream &) = delete; ///< Not copyable.
    LocalUpstream(LocalUpstream &&) = delete; ///< Not movable.
    LocalUpstream &operator=(LocalUpstream &&) = delete; ///< Not movable.

    QString name() const override
    {
        return u'\'' + (m_socket.fullServerName().isEmpty() ? m_name : m_socket.fullServerName())
                + u'\'';
    }
    void open() override { m_socket.connectToServer(m_name); }
    bool isOpen() const override { return m_socket.state() == QLocalSocket::ConnectedState; }
    void write(const QByteArray &data) override { m_socket.write(data); }
    QByteArray readAll() override { return m_socket.readAll(); }
    qint64 bytesToWrite() const override { return m_socket.bytesToWrite(); }

private:
    QString m_name; ///< Server name or socket path.
    QLocalSocket m_socket; ///< The connection.
};

/// @brief The id of the request a child process's server is probed with.
constexpr QLatin1StringView kProbeId("sonde-bridge:probe");
/// @brief The most of a child's stderr kept, to say why it failed.
constexpr qsizetype kMaxChildStderr = 4096;

/// @brief A child process, such as `docker exec -i <container> sonde-bridge ...`, that
///        talks to the server on its stdin and stdout (design 0051). It counts as open once
///        the server answers a probe through it, not when it starts: inside, a bridge may
///        still be waiting for the application.
class ProcessUpstream : public Upstream
{
public:
    /// @brief A child that @p find gives the command of, each time a connection is tried.
    explicit ProcessUpstream(FindCommand find) : m_find(std::move(find)) { }
    /// @brief Ends the child without telling the bridge, which is going too: a QProcess
    ///        destroyed while it runs kills it and says it finished.
    ~ProcessUpstream() override { stopChild(); }
    ProcessUpstream(const ProcessUpstream &) = delete; ///< Not copyable.
    ProcessUpstream &operator=(const ProcessUpstream &) = delete; ///< Not copyable.
    ProcessUpstream(ProcessUpstream &&) = delete; ///< Not movable.
    ProcessUpstream &operator=(ProcessUpstream &&) = delete; ///< Not movable.

    QString name() const override { return m_name; }
    void open() override
    {
        const FoundCommand found = m_find();
        m_name = found.name;
        if (found.command.isEmpty()) {
            Failure f;
            f.transient = !found.fatal;
            f.message = found.why;
            failed(f);
            return;
        }
        m_open = false;
        m_early.clear();
        m_stderr.clear();
        stopChild(); // the one before, which has ended
        m_process = std::make_unique<QProcess>();
        QProcess *process = m_process.get();
        QObject::connect(process, &QProcess::started, [this] {
            m_process->write(jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                        { QStringLiteral("id"), kProbeId },
                                        { QStringLiteral("method"), QStringLiteral("ping") } }));
        });
        QObject::connect(process, &QProcess::readyReadStandardOutput, [this] { onOutput(); });
        QObject::connect(process, &QProcess::readyReadStandardError, [this] {
            const QByteArray err = m_process->readAllStandardError();
            (void)std::fwrite(err.constData(), 1, static_cast<size_t>(err.size()), stderr);
            if (m_stderr.size() < kMaxChildStderr)
                m_stderr += err;
        });
        QObject::connect(process, &QProcess::bytesWritten, [this] {
            if (m_open)
                bytesWritten();
        });
        QObject::connect(process, &QProcess::finished, [this] { onFinished(); });
        QObject::connect(process, &QProcess::errorOccurred,
                         [this, program = found.command.first()](QProcess::ProcessError e) {
                             if (e != QProcess::FailedToStart)
                                 return; // the rest end in finished()
                             Failure f;
                             f.message = QStringLiteral("can't run %1: %2")
                                                 .arg(program, m_process->errorString());
                             failed(f);
                         });
        process->start(found.command.first(), found.command.mid(1));
    }
    bool isOpen() const override { return m_open; }
    void write(const QByteArray &data) override
    {
        if (m_process)
            m_process->write(data);
    }
    QByteArray readAll() override
    {
        QByteArray data = std::exchange(m_early, { });
        if (m_process)
            data += m_process->readAllStandardOutput();
        return data;
    }
    qint64 bytesToWrite() const override { return m_process ? m_process->bytesToWrite() : 0; }

private:
    /// @brief Forgets the child, without its signals: ending it says nothing to the bridge.
    void stopChild()
    {
        if (!m_process)
            return;
        m_process->disconnect();
        m_process->kill();
        m_process->waitForFinished(1000);
        m_process = nullptr;
    }

    /// @brief Before the probe's answer, looks for it; after, passes the output on.
    void onOutput()
    {
        if (m_open) {
            readyRead();
            return;
        }
        m_early += m_process->readAllStandardOutput();
        qsizetype start = 0;
        for (qsizetype nl = m_early.indexOf('\n'); nl >= 0; nl = m_early.indexOf('\n', start)) {
            const QByteArray line = m_early.mid(start, nl - start);
            if (QJsonDocument::fromJson(line).object().value(QStringLiteral("id")).toString()
                == kProbeId) {
                m_early.remove(start, nl - start + 1); // the answer is the bridge's own
                m_open = true;
                opened();
                if (!m_early.isEmpty())
                    readyRead();
                return;
            }
            start = nl + 1;
        }
    }
    /// @brief The child ended: closed, or, before it opened, a failed attempt.
    void onFinished()
    {
        if (m_open) {
            m_open = false;
            closed();
            return;
        }
        Failure f;
        const QString last = QString::fromLocal8Bit(m_stderr).trimmed().section(u'\n', -1);
        // What waiting won't change: the bridge inside isn't allowed to use the socket, or
        // is older than 1.4 and doesn't know --answer-after (design 0038).
        if (m_stderr.contains("permission denied")) {
            f.message = last.section(QLatin1StringView("sonde-bridge: "), -1);
        } else if (m_stderr.contains("answer-after")) {
            f.message = QStringLiteral(
                    "the sonde-bridge in the container is older than 1.4 and doesn't know "
                    "--answer-after: use a container built with Sonde 1.4 or newer");
        } else {
            f.transient = true; // most likely the container stopping
            f.message = last.isEmpty() ? QStringLiteral("it ended") : last;
        }
        failed(f);
    }

    FindCommand m_find; ///< Gives the command to run, when there is one.
    QString m_name; ///< What the command reaches, for messages.
    std::unique_ptr<QProcess> m_process; ///< The child, once started.
    bool m_open = false; ///< Whether the probe was answered.
    QByteArray m_early; ///< Output read while looking for the probe's answer.
    QByteArray m_stderr; ///< The child's stderr, to say why it failed.
};

/// @brief Copies lines between stdin/stdout and an Upstream.
class Bridge : public QObject
{
public:
    /// @brief A bridge to @p upstream.
    Bridge(std::unique_ptr<Upstream> upstream, RetryPolicy policy)
        : m_up(std::move(upstream)), m_policy(policy)
    {
        m_retry.setSingleShot(true);
        m_retry.setInterval(kRetryIntervalMs);
        connect(&m_retry, &QTimer::timeout, this, &Bridge::connectNow);
        m_up->opened = [this] { onConnected(); };
        m_up->failed = [this](const Failure &f) { onFailed(f); };
        m_up->closed = [this] { onDisconnected(); };
        m_up->readyRead = [this] { onReadyRead(); };
        m_up->bytesWritten = [this] { finishIfDone(); };
        m_holdCheck.setInterval(250);
        connect(&m_holdCheck, &QTimer::timeout, this, &Bridge::expireHeld);
        m_answerTimer.setSingleShot(true);
        connect(&m_answerTimer, &QTimer::timeout, this, &Bridge::answerEarly);
    }

    /// @brief Starts connecting once the event loop runs (so an immediate failure can exit() it).
    void start()
    {
        m_waited.start();
        QTimer::singleShot(0, this, &Bridge::connectNow);
    }

    /// @brief Forwards one line read from stdin (newline included).
    void onStdinLine(const QByteArray &line)
    {
        const QHash<QString, QJsonValue> ids = messageIds(line, true);
        for (auto it = ids.begin(); it != ids.end(); ++it)
            m_outstanding.insert(it.key(), it.value());
        bool initialize = false;
        for (const QJsonObject &m : messagesIn(line)) {
            m_handshake.observe(m);
            initialize = initialize
                    || m.value(QStringLiteral("method")).toString()
                            == QLatin1StringView("initialize");
        }
        if (m_up->isOpen()) {
            m_up->write(line);
        } else if (m_answeredEarly) {
            answerLocally(line); // the application isn't there yet (design 0038)
        } else if (m_everConnected) {
            m_held.append({ line, ids,
                            QDeadlineTimer(qint64{ m_policy.holdSeconds } * 1000) }); // restarting
        } else {
            m_pending += line;
            if (initialize && m_policy.retry && !m_answerTimer.isActive())
                m_answerTimer.start(m_policy.answerAfterSeconds * 1000);
        }
    }

    /// @brief Stdin reached end of file: finish once everything has been delivered and answered.
    void onStdinClosed()
    {
        m_stdinClosed = true;
        if (m_answeredEarly) {
            QCoreApplication::exit(0); // everything was answered here; the application never came
            return;
        }
        if (m_everConnected && !m_up->isOpen()) {
            // Reconnecting, and the client has gone: answer what is held, then stop.
            for (Held &h : m_held)
                h.deadline = QDeadlineTimer(0);
            expireHeld();
            QCoreApplication::exit(0);
            return;
        }
        QTimer::singleShot(kDrainTimeoutMs, this, [this] {
            (void)std::fprintf(stderr, "sonde-bridge: gave up waiting for %lld response(s)\n",
                               static_cast<long long>(m_outstanding.size()));
            QCoreApplication::exit(1);
        });
        finishIfDone();
    }

private:
    /// @brief Starts a connection attempt.
    void connectNow() { m_up->open(); }

    /// @brief Sends what arrived on stdin before the connection; after a reconnection,
    ///        replays the handshake first and tells the client its lists may have changed.
    void onConnected()
    {
        (void)std::fprintf(stderr, "sonde-bridge: %s %s\n",
                           m_everConnected ? "reconnected to" : "connected to",
                           qPrintable(m_up->name()));
        // After answering the client itself, the application is set up as after a restart.
        const bool reconnected = m_everConnected || m_answeredEarly;
        m_everConnected = true;
        m_answeredEarly = false;
        m_answerTimer.stop();
        m_waited.invalidate();
        if (reconnected) {
            m_holdCheck.stop();
            if (!m_handshake.isEmpty())
                m_up->write(m_handshake.replay(&m_ownIds));
            for (const Held &h : std::exchange(m_held, { }))
                m_up->write(h.line);
            if (!m_handshake.isEmpty()) {
                for (const char *list : { "notifications/tools/list_changed",
                                          "notifications/resources/list_changed" }) {
                    writeStdout(
                            jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                                       { QStringLiteral("method"), QString::fromLatin1(list) } }));
                }
            }
        }
        if (!m_pending.isEmpty())
            m_up->write(std::exchange(m_pending, { }));
        finishIfDone();
    }

    /// @brief The application didn't come in time for the client's initialize: answer the
    ///        client here, and go on answering it until the application connects (design 0038).
    void answerEarly()
    {
        if (m_up->isOpen())
            return;
        (void)std::fprintf(stderr,
                           "sonde-bridge: answering the client until the application is there\n");
        m_answeredEarly = true;
        answerLocally(std::exchange(m_pending, { }));
        if (m_stdinClosed)
            QCoreApplication::exit(0);
    }

    /// @brief Answers the requests in @p lines as a server with no tools would.
    void answerLocally(const QByteArray &lines)
    {
        QByteArray out;
        for (const QByteArray &line : lines.split('\n')) {
            for (const QJsonObject &m : messagesIn(line)) {
                if (!m.contains(QStringLiteral("method")) || !m.contains(QStringLiteral("id")))
                    continue; // a notification, or the client's answer to a request
                m_outstanding.remove(idKey(m.value(QStringLiteral("id"))));
                out += localAnswer(m);
            }
        }
        writeStdout(out);
    }

    /// @brief The answer to request @p m from a server with no tools, no resources, and
    ///        instructions saying why.
    QByteArray localAnswer(const QJsonObject &m)
    {
        const QJsonValue id = m.value(QStringLiteral("id"));
        const QString method = m.value(QStringLiteral("method")).toString();
        QJsonObject result;
        if (method == QLatin1StringView("initialize")) {
            const QStringList versions = protocolVersions();
            const QString asked = m_handshake.requestedVersion();
            m_answeredVersion = versions.contains(asked) ? asked : versions.constFirst();
            result = {
                { QStringLiteral("protocolVersion"), m_answeredVersion },
                { QStringLiteral("capabilities"),
                  QJsonObject{ { QStringLiteral("tools"),
                                 QJsonObject{ { QStringLiteral("listChanged"), true } } },
                               { QStringLiteral("resources"),
                                 QJsonObject{ { QStringLiteral("subscribe"), true },
                                              { QStringLiteral("listChanged"), true } } },
                               { QStringLiteral("logging"), QJsonObject() } } },
                { QStringLiteral("serverInfo"),
                  QJsonObject{
                          { QStringLiteral("name"), QStringLiteral("sonde-bridge") },
                          { QStringLiteral("version"), QStringLiteral(SONDE_BRIDGE_VERSION) } } },
                { QStringLiteral("instructions"), QString(kWaitingInstructions) },
            };
        } else if (method == QLatin1StringView("tools/list")) {
            result = { { QStringLiteral("tools"), QJsonArray() } };
        } else if (method == QLatin1StringView("resources/list")) {
            result = { { QStringLiteral("resources"), QJsonArray() } };
        } else if (method == QLatin1StringView("resources/templates/list")) {
            result = { { QStringLiteral("resourceTemplates"), QJsonArray() } };
        } else if (method != QLatin1StringView("ping")
                   && method != QLatin1StringView("logging/setLevel")
                   && method != QLatin1StringView("resources/subscribe")
                   && method != QLatin1StringView("resources/unsubscribe")) {
            return notConnectedError(id,
                                     QStringLiteral("The application isn't running yet; start "
                                                    "it, and its tools appear in this server's "
                                                    "list."));
        }
        return jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                          { QStringLiteral("id"), id },
                          { QStringLiteral("result"), result } });
    }

    /// @brief Says on stderr if the application answered the replayed initialize, @p line,
    ///        with another protocol version than the bridge gave the client.
    void checkVersion(const QByteArray &line)
    {
        if (m_answeredVersion.isEmpty())
            return;
        const QString version = QJsonDocument::fromJson(line)
                                        .object()
                                        .value(QStringLiteral("result"))
                                        .toObject()
                                        .value(QStringLiteral("protocolVersion"))
                                        .toString();
        if (!version.isEmpty() && version != m_answeredVersion) {
            (void)std::fprintf(stderr,
                               "sonde-bridge: the application speaks protocol %s; the client "
                               "was told %s\n",
                               qPrintable(version), qPrintable(m_answeredVersion));
        }
        m_answeredVersion.clear();
    }

    /// @brief The server closed the connection: exit, or (with --reconnect) answer what was
    ///        left unanswered and start waiting for the application to come back.
    void onDisconnected()
    {
        if (!m_policy.reconnect || m_stdinClosed) {
            (void)std::fprintf(stderr, "sonde-bridge: server closed the connection\n");
            QCoreApplication::exit(0);
            return;
        }
        (void)std::fprintf(
                stderr,
                "sonde-bridge: server closed the connection; waiting for it to come back\n");
        m_buffer.clear();
        m_ownIds.clear();
        for (auto it = m_outstanding.cbegin(); it != m_outstanding.cend(); ++it) {
            writeStdout(notConnectedError(
                    it.value(),
                    QStringLiteral("The application closed the connection before answering (it "
                                   "exited, crashed or is restarting). "
                                   "sonde-bridge reconnects when it is back; send the request "
                                   "again then.")));
        }
        m_outstanding.clear();
        m_holdCheck.start();
        m_announcedWait = false;
        m_retry.start();
    }

    /// @brief Answers held requests that waited longer than the hold time with an error.
    void expireHeld()
    {
        QList<Held> keep;
        for (const Held &h : m_held) {
            if (!h.deadline.hasExpired()) {
                keep << h;
                continue;
            }
            for (auto it = h.ids.cbegin(); it != h.ids.cend(); ++it) {
                m_outstanding.remove(it.key());
                writeStdout(notConnectedError(
                        it.value(),
                        QStringLiteral("The application is not running (it may be restarting or "
                                       "have crashed); waited %1 s for it. "
                                       "Try again once it is back.")
                                .arg(m_policy.holdSeconds)));
            }
        }
        m_held = std::move(keep);
    }

    /// @brief Retries (if the policy allows), or answers what is outstanding with the
    ///        reason and exits with status 1.
    void onFailed(const Failure &failure)
    {
        const bool timedOut = !m_everConnected && m_policy.seconds > 0
                && m_waited.elapsed() >= qint64{ m_policy.seconds } * 1000;
        // After a successful connection, --reconnect keeps retrying for as long as the client
        // is there.
        const bool retry = m_everConnected ? m_policy.reconnect : m_policy.retry;
        if (retry && failure.transient && !timedOut) {
            if (!m_announcedWait) {
                (void)std::fprintf(stderr, "sonde-bridge: waiting for %s (%s)\n",
                                   qPrintable(m_up->name()), qPrintable(failure.message));
                m_announcedWait = true;
            }
            m_retry.start();
            return;
        }
        const QString why = failure.accessDenied
                ? QStringLiteral("permission denied for %1: the bridge must run as the same "
                                 "user as the application (or as root)")
                          .arg(m_up->name())
                : QStringLiteral("cannot connect to %1: %2").arg(m_up->name(), failure.message);
        (void)std::fprintf(stderr, "sonde-bridge: %s\n", qPrintable(why));
        // The client hears why, not only that the server went away.
        for (auto it = m_outstanding.cbegin(); it != m_outstanding.cend(); ++it)
            writeStdout(notConnectedError(it.value(), why));
        QCoreApplication::exit(1);
    }

    /// @brief Copies complete lines from the socket to stdout and notes which requests were answered.
    void onReadyRead()
    {
        m_buffer += m_up->readAll();
        const qsizetype lastNl = m_buffer.lastIndexOf('\n');
        if (lastNl < 0)
            return;
        const QByteArray complete = m_buffer.left(lastNl + 1);
        m_buffer.remove(0, lastNl + 1);
        QByteArray out;
        for (const QByteArray &line : complete.split('\n')) {
            if (line.isEmpty())
                continue;
            const QHash<QString, QJsonValue> ids = messageIds(line, false);
            if (ids.size() == 1 && m_ownIds.remove(ids.begin().key())) {
                if (ids.begin().key() == m_handshake.initializeKey())
                    checkVersion(line);
                continue; // the answer to a replayed request: the client never asked
            }
            for (auto it = ids.cbegin(); it != ids.cend(); ++it)
                m_outstanding.remove(it.key());
            out += line + '\n';
        }
        writeStdout(out);
        finishIfDone();
    }

    /// @brief Writes @p data to stdout and flushes it.
    static void writeStdout(const QByteArray &data)
    {
        if (data.isEmpty())
            return;
        (void)std::fwrite(data.constData(), 1, static_cast<size_t>(data.size()), stdout);
        (void)std::fflush(stdout);
    }

    /// @brief Exits once stdin is closed, everything was written and every request answered.
    void finishIfDone()
    {
        const bool delivered = m_up->isOpen() && m_pending.isEmpty() && m_up->bytesToWrite() == 0;
        if (m_stdinClosed && delivered && m_outstanding.isEmpty())
            QCoreApplication::exit(0);
    }

    /// @brief A line from stdin held while the application is away (--reconnect).
    struct Held
    {
        QByteArray line; ///< The line, newline included.
        QHash<QString, QJsonValue> ids; ///< Its requests' ids.
        QDeadlineTimer deadline; ///< When to give up on it.
    };

    std::unique_ptr<Upstream> m_up; ///< What the bridge talks to.
    RetryPolicy m_policy; ///< Whether and how long to retry.
    QByteArray m_pending; ///< Stdin data received before the first connection.
    QList<Held> m_held; ///< Stdin lines received while reconnecting.
    QByteArray m_buffer; ///< Socket data not yet ending in a newline.
    QHash<QString, QJsonValue> m_outstanding; ///< Forwarded requests not yet answered, by idKey().
    QSet<QString> m_ownIds; ///< Ids of replayed requests whose answers are swallowed.
    Handshake m_handshake; ///< The client's session setup, for replaying.
    bool m_everConnected = false; ///< Whether the first connection succeeded.
    bool m_stdinClosed = false; ///< Whether stdin reached end of file.
    bool m_announcedWait = false; ///< Whether "waiting for ..." was printed.
    bool m_answeredEarly = false; ///< Whether the bridge answers the client itself, until the
    ///< application connects (design 0038).
    QString m_answeredVersion; ///< The protocol version the bridge gave the client, until the
    ///< application's answer to the replayed initialize is checked.
    QTimer m_answerTimer; ///< Fires when the client has waited long enough for initialize.
    QTimer m_retry; ///< Delays connection retries.
    QTimer m_holdCheck; ///< Expires held lines while reconnecting.
    QElapsedTimer m_waited; ///< Time spent trying to connect.
};

} // namespace

QList<OptionDoc> commandLineOptions()
{
    return {
        { QStringLiteral("wait"),
          { },
          QStringLiteral("Keep retrying until the server is available.") },
        { QStringLiteral("wait-timeout"), QStringLiteral("seconds"),
          QStringLiteral("Like --wait, but give up after <seconds>.") },
        { QStringLiteral("reconnect"),
          { },
          QStringLiteral("Keep running when the application exits, and reconnect when it is back "
                         "(implies --wait).") },
        { QStringLiteral("answer-after"), QStringLiteral("seconds"),
          QStringLiteral("When waiting: answer the client's initialize after <seconds>, with no "
                         "tools until the application is there (default %1).")
                  .arg(kDefaultAnswerAfterSeconds) },
        { QStringLiteral("hold"), QStringLiteral("seconds"),
          QStringLiteral("With --reconnect: how long to hold requests while the application is "
                         "away (default %1).")
                  .arg(kDefaultHoldSeconds) },
    };
}

QString commandLineDescription()
{
    return QStringLiteral("Bridge stdio to a Sonde local socket server.");
}

std::pair<QString, QString> commandLineArgument()
{
    return { QStringLiteral("name"), QStringLiteral("Local server name or socket path.") };
}

QStringList protocolVersions()
{
    // Every Sonde 1.x server speaks these (tests/cli checks the server still does).
    return { QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"),
             QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05") };
}

std::optional<int> holdSeconds(const QString &text)
{
    bool ok = false;
    const int seconds = text.toInt(&ok);
    if (!ok || seconds < 0 || seconds > kMaxHoldSeconds)
        return std::nullopt;
    return seconds;
}

namespace {

/// @brief Where the stdin reader hands its lines: the bridge, until it is gone.
///
/// The reader blocks in getline() and can't be joined, so it outlives the bridge. It posts
/// only while holding @c mutex and @c bridge is set, and runBridge() clears @c bridge under
/// the same mutex before the bridge is destroyed.
struct StdinTarget
{
    std::mutex mutex; ///< Held while posting, and while clearing bridge.
    Bridge *bridge = nullptr; ///< Null once the bridge has ended.
};

/// @brief Runs @p bridge until it is done: reads stdin on a thread of its own.
int runBridge(Bridge &bridge)
{
    // Portable blocking stdin reader; lines are handed to the main thread.
    auto target = std::make_shared<StdinTarget>();
    target->bridge = &bridge;
    std::thread reader([target, b = &bridge] {
        // Posts @p work to the bridge; false once the bridge has ended.
        const auto post = [&target](auto work) {
            const std::scoped_lock lock(target->mutex);
            if (target->bridge == nullptr)
                return false;
            QMetaObject::invokeMethod(target->bridge, std::move(work), Qt::QueuedConnection);
            return true;
        };
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!post([b, data = QByteArray::fromStdString(line) + '\n'] { b->onStdinLine(data); }))
                return;
        }
        post([b] { b->onStdinClosed(); });
    });
    reader.detach();

    bridge.start();
    const int rc = QCoreApplication::exec();
    {
        const std::scoped_lock lock(target->mutex);
        target->bridge = nullptr;
    }
    (void)std::fflush(stdout);
    return rc;
}

} // namespace

int run(const QString &name, const RetryPolicy &policy)
{
    Bridge bridge(std::make_unique<LocalUpstream>(name), policy);
    return runBridge(bridge);
}

int run(FindCommand find, const RetryPolicy &policy)
{
    Bridge bridge(std::make_unique<ProcessUpstream>(std::move(find)), policy);
    return runBridge(bridge);
}

} // namespace Sonde::Bridge
