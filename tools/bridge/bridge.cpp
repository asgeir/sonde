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
// restart, and the client fetches the application's tools on tools/list_changed. It does the
// same when the application is there but hasn't answered in 5 s, as when it is stopped in a
// debugger (design 0129).
//
// A client of MCP 2026-07-28 has no handshake (design 0073): the bridge relays its requests
// as they are, re-sends its open subscriptions/listen requests when the application comes
// back, and learns the application's era from a server/discover of its own on each
// connection. While waiting it answers 2026-07-28 requests with -31002, so a client that
// speaks both eras falls back to initialize.

#include "bridge.h"
#include "upstream.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDeadlineTimer>
#include <QtCore/QElapsedTimer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QSet>
#include <QtCore/QTimer>
#include <QtNetwork/QLocalSocket>

#include <algorithm>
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
/// @brief How long a connection that opened has to answer the bridge's server/discover
///        before what waits for it is answered with who holds the socket (design 0105). A
///        running application answers in milliseconds.
constexpr int kDiscoverTimeoutMs = 5000;
/// @brief After stdin closes, the longest the bridge waits for outstanding responses.
constexpr int kDrainTimeoutMs = 30000;
/// @brief A waiting bridge that failed before the client asked anything: the longest it
///        waits for the client's first request, to answer it with why.
constexpr int kFirstRequestWaitMs = 10000;
/// @brief JSON-RPC error code for "the application is not connected" (server-defined range).
constexpr int kNotConnectedCode = -32000;
/// @brief For a 2026-07-28 request: the application isn't connected (design 0073, decision 7).
constexpr int kNotConnectedModernCode = -31002;
/// @brief For a 2026-07-28 request: the application speaks only earlier versions.
constexpr int kLegacyApplicationCode = -31003;
/// @brief The protocol version without a handshake.
constexpr QLatin1StringView kModernVersion("2026-07-28");
/// @brief The _meta key of a 2026-07-28 request's protocol version.
constexpr QLatin1StringView kVersionKey("io.modelcontextprotocol/protocolVersion");
/// @brief The _meta key that tags a notification with its subscriptions/listen request.
constexpr QLatin1StringView kSubscriptionIdKey("io.modelcontextprotocol/subscriptionId");
/// @brief The _meta key of a 2026-07-28 result's server name and version.
constexpr QLatin1StringView kServerInfoKey("io.modelcontextprotocol/serverInfo");
/// @brief Prefix of the ids the bridge uses for its own (replayed) requests.
constexpr QLatin1StringView kOwnIdPrefix("sonde-bridge:");

/// @brief What the bridge tells the client while it answers for an application that isn't
///        there (designs 0038, decision 4, 0096 and 0129): what Sonde is, before why the
///        application isn't there.
constexpr QLatin1StringView kWaitingInstructionsLead(
        "This server is the running Qt application, seen from inside: its widgets and QML "
        "items with their geometry, properties and models; input delivered to a given object, "
        "with a report of where it went; signals; and waiting for a state. Use it to reproduce "
        "a problem and to check a change in the running application, not only in screenshots. ");

/// @brief Why, while the application isn't running yet (design 0038).
constexpr QLatin1StringView kNotRunningInstructions(
        "The application isn't running yet: start it as your project does, and its tools "
        "appear here. ");

/// @brief What follows why the application doesn't answer (design 0129).
constexpr QLatin1StringView kSilentInstructions(
        " Its tools appear here once it answers. If it is stopped in a debugger, ask the user to "
        "continue it; don't start another copy. ");

/// @brief The end of the waiting instructions.
constexpr QLatin1StringView kWaitingInstructionsEnd(
        "If a `sonde` skill is installed, load it before your first call, and before saying a "
        "change works.");

/// @brief What comes before the application's instructions in the first tool result after
///        the bridge answered the client itself (designs 0096 and 0098): it says where the
///        tool's own result ends, so the instructions aren't read as part of it.
constexpr QLatin1StringView kLateInstructionsLead(
        "The text above is this tool's result. Below are Sonde's instructions for this "
        "application, which your client couldn't receive when it connected, because the "
        "application wasn't running or answering yet:\n\n");

/// @brief kLateInstructionsLead for a result with no text of its own (design 0098).
constexpr QLatin1StringView kLateInstructionsLeadNoText(
        "This tool returned no text. Below are Sonde's instructions for this application, "
        "which your client couldn't receive when it connected, because the application "
        "wasn't running or answering yet:\n\n");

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

/// @brief A JSON-RPC error response line.
QByteArray errorLine(const QJsonValue &id, int code, const QString &message,
                     const QJsonValue &data = QJsonValue(QJsonValue::Undefined))
{
    QJsonObject error{ { QStringLiteral("code"), code }, { QStringLiteral("message"), message } };
    if (!data.isUndefined())
        error.insert(QStringLiteral("data"), data);
    return jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                      { QStringLiteral("id"), id },
                      { QStringLiteral("error"), error } });
}

/// @brief A JSON-RPC error response to @p id saying the application is not connected, with
///        the code of the client's era (@p modern: 2026-07-28).
QByteArray notConnectedError(const QJsonValue &id, const QString &message, bool modern)
{
    return errorLine(id, modern ? kNotConnectedModernCode : kNotConnectedCode, message);
}

/// @brief @p structured as compact JSON with `$message` first, as Sonde sends a structured
///        result's text block (design 0040): a model reads the message before the data.
QString messageFirst(const QJsonObject &structured)
{
    QJsonObject rest = structured;
    const QJsonValue message = rest.take(QStringLiteral("$message"));
    QString data = QString::fromUtf8(QJsonDocument(rest).toJson(QJsonDocument::Compact));
    if (message.isUndefined())
        return data;
    const QString head = QStringLiteral("{\"$message\":")
            + QString::fromUtf8(QJsonDocument(QJsonArray{ message }).toJson(QJsonDocument::Compact))
                      .mid(1)
                      .chopped(1);
    return rest.isEmpty() ? head + u'}' : head + u',' + data.mid(1);
}

/// @brief A notification line.
QByteArray notificationLine(const QString &method, const QJsonObject &params = { })
{
    QJsonObject m{ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                   { QStringLiteral("method"), method } };
    if (!params.isEmpty())
        m.insert(QStringLiteral("params"), params);
    return jsonLine(m);
}

/// @brief Whether @p m is a 2026-07-28 request: server/discover, or one whose _meta names a
///        protocol version (initialize selects the earlier era, whatever its _meta says).
bool isModernRequest(const QJsonObject &m)
{
    const QString method = m.value(QStringLiteral("method")).toString();
    if (method == QLatin1StringView("server/discover"))
        return true;
    if (method.isEmpty() || method == QLatin1StringView("initialize"))
        return false;
    return m.value(QStringLiteral("params"))
            .toObject()
            .value(QStringLiteral("_meta"))
            .toObject()
            .contains(kVersionKey);
}

/// @brief _meta tagging a notification with the subscription @p id.
QJsonObject subscriptionMeta(const QJsonValue &id)
{
    return { { kSubscriptionIdKey, id } };
}

/// @brief What the library agrees to of a subscriptions/listen request @p m: both
///        list_changed kinds and resource subscriptions, no prompts (Sonde has none).
QJsonObject agreedNotifications(const QJsonObject &m)
{
    const QJsonObject asked = m.value(QStringLiteral("params"))
                                      .toObject()
                                      .value(QStringLiteral("notifications"))
                                      .toObject();
    QJsonObject agreed;
    for (const char *key : { "toolsListChanged", "resourcesListChanged" }) {
        if (asked.value(QLatin1StringView(key)).toBool())
            agreed.insert(QLatin1StringView(key), true);
    }
    QJsonArray uris;
    for (const auto &uri : asked.value(QStringLiteral("resourceSubscriptions")).toArray()) {
        if (uri.isString() && !uris.contains(uri))
            uris.append(uri);
    }
    if (!uris.isEmpty())
        agreed.insert(QStringLiteral("resourceSubscriptions"), uris);
    return agreed;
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

/// @brief Copies lines between stdin/stdout and an Upstream.
class Bridge : public QObject
{
public:
    /// @brief A bridge to @p upstream, with what @p extension adds (may be null).
    Bridge(std::unique_ptr<Upstream> upstream, RetryPolicy policy, Extension *extension)
        : m_up(std::move(upstream)), m_policy(std::move(policy)), m_extension(extension)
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
        m_discoverTimer.setSingleShot(true);
        m_discoverTimer.setInterval(kDiscoverTimeoutMs);
        connect(&m_discoverTimer, &QTimer::timeout, this, &Bridge::onDiscoverSilent);
    }

    /// @brief Starts connecting once the event loop runs (so an immediate failure can exit() it).
    void start()
    {
        m_waited.start();
        QTimer::singleShot(0, this, &Bridge::connectNow);
    }

    /// @brief Forwards one line read from stdin (newline included).
    void onStdinLine(const QByteArray &received)
    {
        m_clientSpoke = true;
        const QByteArray line = askForToolProfiles(takeExtensionCalls(received));
        if (line.isEmpty())
            return; // the extension took all of it
        const QHash<QString, QJsonValue> ids = messageIds(line, true);
        for (auto it = ids.begin(); it != ids.end(); ++it)
            m_outstanding.insert(it.key(), it.value());
        bool initialize = false;
        for (const QJsonObject &m : messagesIn(line)) {
            m_handshake.observe(m);
            observeModern(m);
            if (m_extension && m.contains(QStringLiteral("id"))
                && m.value(QStringLiteral("method")).toString()
                        == QLatin1StringView("tools/list")) {
                m_toolLists.insert(idKey(m.value(QStringLiteral("id"))));
            }
            if (m_clientMissedInstructions && isToolCall(m))
                m_toolCalls.insert(idKey(m.value(QStringLiteral("id"))));
            // The client's first request, in either era, starts the answer timer.
            initialize = initialize || isModernRequest(m)
                    || m.value(QStringLiteral("method")).toString()
                            == QLatin1StringView("initialize");
        }
        if (!m_failedWhy.isEmpty()) {
            // The bridge failed before the client asked anything: it answers now, and goes.
            if (ids.isEmpty())
                return; // a notification: wait for a request
            for (auto it = ids.cbegin(); it != ids.cend(); ++it)
                toClient(notConnectedError(it.value(), m_failedWhy, m_clientModern));
            exitOnceExtensionAnswered(1); // what the extension took is still answered
            return;
        }
        if (m_up->isOpen() && m_probing) {
            waitForDiscover(line, ids);
        } else if (m_up->isOpen()) {
            noteStaleCopy(line);
            toApplication(line);
        } else if (m_answeredEarly) {
            answerLocally(line); // the application isn't there yet (design 0038)
        } else if (m_everConnected) {
            m_held.append({ line, ids, QDeadlineTimer(qint64{ m_policy.holdSeconds } * 1000),
                            false }); // restarting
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
        if (!m_failedWhy.isEmpty()) {
            QCoreApplication::exit(1); // failed, and the client left without asking anything
            return;
        }
        QTimer::singleShot(kDrainTimeoutMs, this, [this] {
            (void)std::fprintf(
                    stderr, "sonde-bridge: gave up waiting for %lld response(s)\n",
                    static_cast<long long>(m_outstanding.size() + m_extensionCalls.size()));
            QCoreApplication::exit(1);
        });
        if (m_answeredEarly) {
            // Everything was answered here; the application never came.
            exitOnceExtensionAnswered();
            return;
        }
        if (m_everConnected && !m_up->isOpen()) {
            // Reconnecting, and the client has gone: answer what is held, then stop.
            for (Held &h : m_held)
                h.deadline = QDeadlineTimer(0);
            expireHeld();
            exitOnceExtensionAnswered();
            return;
        }
        finishIfDone();
    }

private:
    /// @brief Starts a connection attempt.
    void connectNow() { m_up->open(); }

    /// @brief Notes what client message @p m says of its era and its subscriptions.
    void observeModern(const QJsonObject &m)
    {
        const QString method = m.value(QStringLiteral("method")).toString();
        if (method == QLatin1StringView("initialize")) {
            m_clientModern = false; // a client that speaks both eras fell back
            return;
        }
        if (method == QLatin1StringView("notifications/cancelled")) {
            const QString key = idKey(m.value(QStringLiteral("params"))
                                              .toObject()
                                              .value(QStringLiteral("requestId")));
            m_listens.remove(key);
            m_resentListens.remove(key);
            m_streams.remove(key);
            m_resentStreams.remove(key);
            return;
        }
        if (!isModernRequest(m))
            return;
        m_clientModern = true;
        if (method == QLatin1StringView("subscriptions/listen")
            && m.contains(QStringLiteral("id"))) {
            // Open until the client cancels it: not outstanding, and not ended when the
            // application goes away (0073, decision 5).
            const QString key = idKey(m.value(QStringLiteral("id")));
            m_outstanding.remove(key);
            m_listens.insert(key, m);
        }
        if (method == QLatin1StringView("events/stream") && m.contains(QStringLiteral("id"))) {
            // The same for an event stream (design 0075), with where it has got to.
            const QString key = idKey(m.value(QStringLiteral("id")));
            m_outstanding.remove(key);
            Stream stream;
            stream.request = m;
            stream.cursor = m.value(QStringLiteral("params"))
                                    .toObject()
                                    .value(QStringLiteral("cursor"))
                                    .toString();
            m_streams.insert(key, stream);
        }
    }

    /// @brief Writes @p line to the application, or, for a 2026-07-28 client and an
    ///        application that speaks only earlier versions, answers it here.
    void toApplication(const QByteArray &line)
    {
        if (m_appModern || !m_clientModern) {
            m_up->write(line);
            return;
        }
        QByteArray out;
        for (const QJsonObject &m : messagesIn(line)) {
            if (!isModernRequest(m)) {
                m_up->write(jsonLine(m));
                continue;
            }
            if (!m.contains(QStringLiteral("id")))
                continue;
            const QString key = idKey(m.value(QStringLiteral("id")));
            m_outstanding.remove(key);
            m_listens.remove(key);
            m_streams.remove(key);
            out += errorLine(m.value(QStringLiteral("id")), kLegacyApplicationCode,
                             QStringLiteral("The application speaks only MCP versions before "
                                            "%1: its Sonde is older than this bridge's. "
                                            "Connect with an earlier protocol version.")
                                     .arg(kModernVersion));
        }
        toClient(out);
    }

    /// @brief @p result, of a call the extension answered, with the fields every 2026-07-28
    ///        result has.
    QJsonObject modernResult(QJsonObject result) const
    {
        result.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
        QJsonObject meta = result.value(QStringLiteral("_meta")).toObject();
        meta.insert(
                kServerInfoKey,
                m_appServerInfo.isEmpty()
                        ? QJsonObject{ { QStringLiteral("name"), QStringLiteral("sonde-bridge") },
                                       { QStringLiteral("version"),
                                         QStringLiteral(SONDE_BRIDGE_VERSION) } }
                        : m_appServerInfo);
        result.insert(QStringLiteral("_meta"), meta);
        return result;
    }

    /// @brief Sends the bridge's own server/discover, which tells it the application's era.
    void probeEra()
    {
        m_probing = true;
        m_silentWhy.clear();
        m_discoverTimer.start();
        m_appModern = false;
        const QString id =
                kOwnIdPrefix + QStringLiteral("discover-") + QString::number(++m_probeCount);
        m_probeKey = idKey(id);
        m_ownIds.insert(m_probeKey);
        // No clientInfo: the application's list of sessions shows the client's own.
        m_up->write(
                jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                           { QStringLiteral("id"), id },
                           { QStringLiteral("method"), QStringLiteral("server/discover") },
                           { QStringLiteral("params"),
                             QJsonObject{ { QStringLiteral("_meta"),
                                            QJsonObject{ { kVersionKey, kModernVersion },
                                                         { QStringLiteral("io.modelcontextprotocol/"
                                                                          "clientCapabilities"),
                                                           QJsonObject() } } } } } }));
    }

    /// @brief Re-sends the client's open subscriptions/listen requests to the application,
    ///        with the client's ids, and tells each stream that its lists may have changed.
    void resendListens()
    {
        if (m_listens.isEmpty())
            return;
        if (!m_appModern) {
            QByteArray out;
            for (const QJsonObject &m : std::as_const(m_listens)) {
                out += errorLine(m.value(QStringLiteral("id")), kLegacyApplicationCode,
                                 QStringLiteral("The application speaks only MCP versions "
                                                "before %1: its Sonde is older than this "
                                                "bridge's.")
                                         .arg(kModernVersion));
            }
            m_listens.clear();
            toClient(out);
            return;
        }
        // A listen sent while the application was away goes with the held lines.
        QSet<QString> queued;
        for (const Held &h : std::as_const(m_held)) {
            for (auto it = h.ids.cbegin(); it != h.ids.cend(); ++it)
                queued.insert(it.key());
        }
        const auto pending = messageIds(m_pending, true);
        for (auto it = pending.cbegin(); it != pending.cend(); ++it)
            queued.insert(it.key());
        QByteArray out;
        for (auto it = m_listens.cbegin(); it != m_listens.cend(); ++it) {
            if (queued.contains(it.key()))
                continue;
            m_resentListens.insert(it.key()); // its second acknowledgement is dropped
            m_up->write(jsonLine(it.value()));
            const QJsonValue id = it.value().value(QStringLiteral("id"));
            const QJsonObject agreed = agreedNotifications(it.value());
            if (agreed.value(QStringLiteral("toolsListChanged")).toBool()) {
                out += notificationLine(QStringLiteral("notifications/tools/list_changed"),
                                        { { QStringLiteral("_meta"), subscriptionMeta(id) } });
            }
            if (agreed.value(QStringLiteral("resourcesListChanged")).toBool()) {
                out += notificationLine(QStringLiteral("notifications/resources/list_changed"),
                                        { { QStringLiteral("_meta"), subscriptionMeta(id) } });
            }
        }
        toClient(out);
    }

    /// @brief Re-sends the client's open events/stream requests to the application, from
    ///        the last cursor relayed, so the client misses nothing the application still has
    ///        (design 0075); its heartbeats stop, the application's take over.
    void resendStreams()
    {
        if (m_streams.isEmpty())
            return;
        for (Stream &stream : m_streams)
            stream.beat.reset();
        if (!m_appModern) {
            QByteArray out;
            for (const Stream &stream : std::as_const(m_streams)) {
                out += errorLine(stream.request.value(QStringLiteral("id")), kLegacyApplicationCode,
                                 QStringLiteral("The application speaks only MCP versions "
                                                "before %1: its Sonde is older than this "
                                                "bridge's.")
                                         .arg(kModernVersion));
            }
            m_streams.clear();
            toClient(out);
            return;
        }
        QSet<QString> queued; // sent while the application was away: they go as they are
        for (const Held &h : std::as_const(m_held)) {
            for (auto it = h.ids.cbegin(); it != h.ids.cend(); ++it)
                queued.insert(it.key());
        }
        const auto pending = messageIds(m_pending, true);
        for (auto it = pending.cbegin(); it != pending.cend(); ++it)
            queued.insert(it.key());
        for (auto it = m_streams.cbegin(); it != m_streams.cend(); ++it) {
            if (queued.contains(it.key()))
                continue;
            QJsonObject request = it->request;
            QJsonObject params = request.value(QStringLiteral("params")).toObject();
            if (!it->cursor.isEmpty())
                params.insert(QStringLiteral("cursor"), it->cursor);
            request.insert(QStringLiteral("params"), params);
            m_resentStreams.insert(it.key()); // its `active` is dropped, unless truncated
            m_up->write(jsonLine(request));
        }
    }

    /// @brief While the application is away, a heartbeat on each of the client's streams at
    ///        its granted interval, with the last cursor, so the client doesn't take them for
    ///        dead (design 0075).
    void beatStreams()
    {
        for (auto it = m_streams.begin(); it != m_streams.end(); ++it) {
            auto beat = std::make_shared<QTimer>();
            beat->setInterval(it->heartbeatMs);
            const QString &key = it.key();
            connect(beat.get(), &QTimer::timeout, this, [this, key] {
                const auto s = m_streams.constFind(key);
                if (s == m_streams.cend())
                    return;
                const QJsonValue cursor =
                        s->cursor.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(s->cursor);
                toClient(notificationLine(
                        QStringLiteral("notifications/events/heartbeat"),
                        { { QStringLiteral("cursor"), cursor },
                          { QStringLiteral("_meta"),
                            subscriptionMeta(s->request.value(QStringLiteral("id"))) } }));
            });
            beat->start();
            it->beat = std::move(beat);
        }
    }

    /// @brief Whether @p line from the application is one the client mustn't see of its event
    ///        streams: the `active` of a re-sent stream (unless it says events were lost), and
    ///        the end of a stream as the application closes the connection. Notes each
    ///        stream's cursor and heartbeat on the way (design 0075).
    bool isStreamNoise(const QByteArray &line)
    {
        if (m_streams.isEmpty())
            return false;
        const QJsonObject m = QJsonDocument::fromJson(line).object();
        const QString method = m.value(QStringLiteral("method")).toString();
        const QJsonObject params = m.value(QStringLiteral("params")).toObject();
        if (method.startsWith(QLatin1StringView("notifications/events/"))) {
            const QString key = idKey(
                    params.value(QStringLiteral("_meta")).toObject().value(kSubscriptionIdKey));
            const auto stream = m_streams.find(key);
            if (stream == m_streams.end())
                return false;
            if (method == QLatin1StringView("notifications/events/terminated")) {
                m_streams.erase(stream); // ended by the application: the client hears it
                m_resentStreams.remove(key);
                return false;
            }
            if (const QJsonValue cursor = params.value(QStringLiteral("cursor"));
                cursor.isString()) {
                stream->cursor = cursor.toString();
            }
            if (method != QLatin1StringView("notifications/events/active"))
                return false;
            stream->heartbeatMs =
                    params.value(QStringLiteral("heartbeatMs")).toInt(stream->heartbeatMs);
            return m_resentStreams.remove(key)
                    && !params.value(QStringLiteral("truncated")).toBool();
        }
        if (method == QLatin1StringView("notifications/cancelled"))
            return m_streams.contains(idKey(params.value(QStringLiteral("requestId"))));
        if (!method.isEmpty() || !m.contains(QStringLiteral("id")))
            return false;
        const QString key = idKey(m.value(QStringLiteral("id")));
        if (!m_streams.contains(key))
            return false;
        if (m.contains(QStringLiteral("result")))
            return true; // the application is closing; the bridge keeps the stream
        m_streams.remove(key); // refused: the client hears why, and it has ended
        m_resentStreams.remove(key);
        return false;
    }

    /// @brief Whether @p line from the application is one the client mustn't see: the
    ///        acknowledgement of a re-sent listen (the client has one), or the end of a
    ///        listen, which the application sends only as it closes the connection; the
    ///        bridge keeps the listen and re-sends it (decision 5).
    bool isListenNoise(const QByteArray &line)
    {
        if (m_listens.isEmpty())
            return false;
        const QJsonObject m = QJsonDocument::fromJson(line).object();
        const QString method = m.value(QStringLiteral("method")).toString();
        const QJsonObject params = m.value(QStringLiteral("params")).toObject();
        if (method == QLatin1StringView("notifications/subscriptions/acknowledged")) {
            return m_resentListens.remove(idKey(
                    params.value(QStringLiteral("_meta")).toObject().value(kSubscriptionIdKey)));
        }
        if (method == QLatin1StringView("notifications/cancelled"))
            return m_listens.contains(idKey(params.value(QStringLiteral("requestId"))));
        if (!method.isEmpty() || !m.contains(QStringLiteral("id")))
            return false;
        const QString key = idKey(m.value(QStringLiteral("id")));
        if (!m_listens.contains(key))
            return false;
        if (m.contains(QStringLiteral("result")))
            return true;
        m_listens.remove(key); // refused: the client hears why, and it has ended
        m_resentListens.remove(key);
        return false;
    }

    /// @brief A response for the client, in a batch some of whose calls the extension
    ///        answers: written as one array once every part is in (design 0071).
    struct Join
    {
        QJsonArray responses; ///< The responses so far.
        int waiting = 0; ///< Responses still to come.
    };

    /// @brief @p line without the tools/call requests the extension takes (design 0071): it
    ///        answers them here, and the application never sees them. Empty if it took all.
    QByteArray takeExtensionCalls(const QByteArray &line)
    {
        if (!m_extension)
            return line;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject()) {
            const QJsonObject m = doc.object();
            return isToolCall(m) && giveToExtension(m, nullptr) ? QByteArray() : line;
        }
        if (!doc.isArray())
            return line;
        // A batch: the extension's answers and the application's go back as one array.
        const auto join = std::make_shared<Join>();
        join->waiting = 1; // until every part is counted
        QJsonArray rest;
        bool took = false;
        for (const auto &v : doc.array()) {
            const QJsonObject m = v.toObject();
            ++join->waiting;
            if (isToolCall(m) && giveToExtension(m, join)) {
                took = true;
                continue;
            }
            --join->waiting;
            rest.append(v);
        }
        if (!took)
            return line;
        for (const auto &v : std::as_const(rest)) {
            const QJsonObject m = v.toObject();
            if (m.contains(QStringLiteral("id")) && m.contains(QStringLiteral("method"))) {
                ++join->waiting;
                m_joins.insert(idKey(m.value(QStringLiteral("id"))), join);
            }
        }
        joinDone(join);
        if (rest.isEmpty())
            return { };
        return QJsonDocument(rest).toJson(QJsonDocument::Compact) + '\n';
    }

    /// @brief @p line, with its tools/list requests asking for each tool's profile, if the
    ///        extension wants them (design 0081).
    QByteArray askForToolProfiles(const QByteArray &line) const
    {
        if (!m_extension || !m_extension->wantsToolProfiles() || !line.contains("tools/list"))
            return line;
        const auto ask = [](QJsonObject m) {
            if (m.value(QStringLiteral("method")).toString() != QLatin1StringView("tools/list"))
                return m;
            QJsonObject params = m.value(QStringLiteral("params")).toObject();
            QJsonObject meta = params.value(QStringLiteral("_meta")).toObject();
            meta.insert(QStringLiteral("sonde/profiles"), true);
            params.insert(QStringLiteral("_meta"), meta);
            m.insert(QStringLiteral("params"), params);
            return m;
        };
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            return jsonLine(ask(doc.object()));
        if (!doc.isArray())
            return line;
        QJsonArray out;
        for (const auto &v : doc.array())
            out.append(ask(v.toObject()));
        return QJsonDocument(out).toJson(QJsonDocument::Compact) + '\n';
    }

    /// @brief Whether @p m is a tools/call request.
    static bool isToolCall(const QJsonObject &m)
    {
        return m.contains(QStringLiteral("id"))
                && m.value(QStringLiteral("method")).toString() == QLatin1StringView("tools/call");
    }

    /// @brief Offers tools/call @p m to the extension; its answer goes into @p join, or
    ///        alone to the client without one. @return Whether the extension took it.
    bool giveToExtension(const QJsonObject &m, const std::shared_ptr<Join> &join)
    {
        const QJsonValue id = m.value(QStringLiteral("id"));
        const QString key = idKey(id);
        const QPointer<Bridge> self(this);
        const bool modern = isModernRequest(m);
        m_extensionCalls.insert(key); // before: the answer may come at once
        const bool taken = m_extension->call(
                m.value(QStringLiteral("params")).toObject(),
                [self, id, key, join, modern](const QJsonObject &result) {
                    if (!self || !self->m_extensionCalls.remove(key))
                        return; // answered already, or the bridge has ended
                    const QJsonObject response{
                        { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                        { QStringLiteral("id"), id },
                        { QStringLiteral("result"), modern ? self->modernResult(result) : result }
                    };
                    if (join) {
                        join->responses.append(response);
                        Bridge::joinDone(join);
                    } else {
                        writeStdout(jsonLine(response));
                    }
                    self->extensionAnswered();
                });
        if (!taken)
            m_extensionCalls.remove(key);
        return taken;
    }

    /// @brief One more part of @p join is in: writes it once all are.
    static void joinDone(const std::shared_ptr<Join> &join)
    {
        if (--join->waiting > 0 || join->responses.isEmpty())
            return;
        writeStdout(QJsonDocument(join->responses).toJson(QJsonDocument::Compact) + '\n');
    }

    /// @brief The extension answered a call: the bridge may be done.
    void extensionAnswered()
    {
        if (m_exitAfterExtension && m_extensionCalls.isEmpty()) {
            QCoreApplication::exit(m_exitStatus);
            return;
        }
        finishIfDone();
    }

    /// @brief Exits now, or once the extension has answered the calls it took.
    /// @param status The exit status: 1 if requests were left unanswered.
    void exitOnceExtensionAnswered(int status = 0)
    {
        m_exitAfterExtension = true;
        m_exitStatus = status;
        if (m_extensionCalls.isEmpty())
            QCoreApplication::exit(m_exitStatus);
    }

    /// @brief Writes @p data, lines of responses and notifications, to the client; a
    ///        response that belongs in a Join goes there instead.
    void toClient(const QByteArray &data)
    {
        if (m_joins.isEmpty()) {
            writeStdout(data);
            return;
        }
        QByteArray out;
        const auto joined = [this](const QJsonObject &m) {
            if (!m.contains(QStringLiteral("id")) || m.contains(QStringLiteral("method")))
                return false;
            const std::shared_ptr<Join> join = m_joins.take(idKey(m.value(QStringLiteral("id"))));
            if (!join)
                return false;
            join->responses.append(m);
            joinDone(join);
            return true;
        };
        for (const QByteArray &line : data.split('\n')) {
            if (line.isEmpty())
                continue;
            const QJsonDocument doc = QJsonDocument::fromJson(line);
            if (doc.isObject() && joined(doc.object()))
                continue;
            if (doc.isArray()) {
                QJsonArray keep;
                for (const auto &v : doc.array()) {
                    if (!joined(v.toObject()))
                        keep.append(v);
                }
                if (!keep.isEmpty())
                    out += QJsonDocument(keep).toJson(QJsonDocument::Compact) + '\n';
                continue;
            }
            out += line + '\n';
        }
        writeStdout(out);
    }

    /// @brief @p m, the application's answer to the client's tools/list, with the
    ///        extension's tools after the application's (design 0071).
    QJsonObject withAddedTools(QJsonObject m)
    {
        QJsonObject result = m.value(QStringLiteral("result")).toObject();
        if (result.isEmpty())
            return m; // an error
        QJsonArray tools =
                m_extension->toolsToKeep(result.value(QStringLiteral("tools")).toArray());
        const QJsonArray added = m_extension->toolsToAdd(tools);
        for (const auto &tool : added)
            tools.append(tool);
        result.insert(QStringLiteral("tools"), tools);
        m.insert(QStringLiteral("result"), result);
        return m;
    }

    /// @brief @p line, a response or a batch of them from the application, with the
    ///        extension's tools added to its answers to the client's tools/list.
    QByteArray withAddedTools(const QByteArray &line)
    {
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        const auto add = [this](const QJsonObject &m) {
            return m_toolLists.remove(idKey(m.value(QStringLiteral("id")))) ? withAddedTools(m) : m;
        };
        if (doc.isObject())
            return jsonLine(add(doc.object())).chopped(1);
        QJsonArray out;
        for (const auto &v : doc.array())
            out.append(add(v.toObject()));
        return QJsonDocument(out).toJson(QJsonDocument::Compact);
    }

    /// @brief Sends what arrived on stdin before the connection; after a reconnection,
    ///        replays the handshake first and tells the client its lists may have changed.
    void onConnected()
    {
        (void)std::fprintf(stderr, "sonde-bridge: %s %s\n",
                           m_everConnected ? "reconnected to" : "connected to",
                           qPrintable(m_up->name()));
        // After answering the client itself, the application is set up as after a restart.
        m_reconnected = m_everConnected || m_answeredEarly;
        m_everConnected = true;
        m_answeredEarly = false;
        m_answerTimer.stop();
        m_waited.invalidate();
        m_waitWhy.clear();
        // The client's lines wait for the application's era (design 0073).
        probeEra();
    }

    /// @brief The application answered the bridge's server/discover, @p answer: sends what
    ///        waited for it, after a reconnection the handshake or the listens first.
    void onProbed(const QJsonObject &answer)
    {
        m_probing = false;
        m_discoverTimer.stop();
        m_answeredEarly = false; // it answered while the application was silent (design 0129)
        m_appAnswered = true;
        if (!std::exchange(m_silentWhy, { }).isEmpty())
            (void)std::fprintf(stderr, "sonde-bridge: the application answers again\n");
        const QJsonObject result = answer.value(QStringLiteral("result")).toObject();
        m_appModern = result.value(QStringLiteral("supportedVersions"))
                              .toArray()
                              .contains(QJsonValue(kModernVersion));
        if (m_appModern) {
            m_appServerInfo = result.value(QStringLiteral("_meta"))
                                      .toObject()
                                      .value(kServerInfoKey)
                                      .toObject();
        }
        if (m_reconnected) {
            m_holdCheck.stop();
            if (!m_handshake.isEmpty())
                m_up->write(m_handshake.replay(&m_ownIds));
            resendListens();
            resendStreams();
            for (const Held &h : std::exchange(m_held, { }))
                toApplication(h.line);
            if (!m_handshake.isEmpty()) {
                for (const char *list : { "notifications/tools/list_changed",
                                          "notifications/resources/list_changed" }) {
                    writeStdout(notificationLine(QString::fromLatin1(list)));
                }
            }
        }
        if (!m_pending.isEmpty())
            toApplication(std::exchange(m_pending, { }));
        if (m_extension)
            m_extension->connected();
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
                const bool request =
                        m.contains(QStringLiteral("method")) && m.contains(QStringLiteral("id"));
                if (!request) {
                    // A cancellation of a held request goes after it, in order (design 0121);
                    // other notifications, and the client's answers, are dropped.
                    if (!m_held.isEmpty()
                        && m.value(QStringLiteral("method")).toString()
                                == QLatin1StringView("notifications/cancelled")) {
                        hold(jsonLine(m), { });
                    }
                    continue;
                }
                const QString key = idKey(m.value(QStringLiteral("id")));
                // Held only while the application may simply not be up yet: when the bridge
                // knows why it can't come (another copy holds the name, design 0105), or
                // the application is there but silent (0129), the client hears that at once.
                if (m_waitWhy.isEmpty() && m_silentWhy.isEmpty() && holdsUntilConnected(m)) {
                    // Passed on when the application connects, after the replayed handshake;
                    // still outstanding, and a tool call the instructions go with (0096), even
                    // one sent with the initialize answered just now.
                    if (m_clientMissedInstructions && isToolCall(m))
                        m_toolCalls.insert(key);
                    hold(jsonLine(m), { { key, m.value(QStringLiteral("id")) } });
                    continue;
                }
                m_outstanding.remove(key);
                m_toolLists.remove(key);
                m_toolCalls.remove(key);
                out += localAnswer(m);
            }
        }
        toClient(out);
    }

    /// @brief Whether request @p m, sent before the application first connected, waits for it
    ///        rather than being answered here: what a server with no tools would refuse
    ///        (design 0121). 2026-07-28 requests are answered with -31002, as before.
    static bool holdsUntilConnected(const QJsonObject &m)
    {
        if (isModernRequest(m))
            return false;
        const QString method = m.value(QStringLiteral("method")).toString();
        static const QStringList answeredHere = {
            QStringLiteral("initialize"),
            QStringLiteral("tools/list"),
            QStringLiteral("resources/list"),
            QStringLiteral("resources/templates/list"),
            QStringLiteral("ping"),
            QStringLiteral("logging/setLevel"),
            QStringLiteral("resources/subscribe"),
            QStringLiteral("resources/unsubscribe"),
        };
        return !answeredHere.contains(method);
    }

    /// @brief Holds @p line, with its requests' @p ids, until the application first connects
    ///        or the hold runs out (design 0121, decision 2): --hold if it was given, else
    ///        what is left of --wait-timeout, else the default hold. A hold that lasts as
    ///        long as the wait has no deadline of its own: when the wait gives up, onFailed()
    ///        answers it with why, and a second timer due at the same moment would race it.
    void hold(const QByteArray &line, const QHash<QString, QJsonValue> &ids)
    {
        QDeadlineTimer deadline(qint64{ m_policy.holdSeconds } * 1000);
        if (!m_policy.holdGiven && m_policy.seconds > 0 && m_waited.isValid())
            deadline = QDeadlineTimer(QDeadlineTimer::Forever);
        m_held.append({ line, ids, deadline, true });
        m_holdCheck.start();
    }

    /// @brief The instructions while the bridge answers the client itself: why the
    ///        application isn't there (designs 0038 and 0129).
    QString waitingInstructions() const
    {
        const QString why = m_silentWhy.isEmpty() ? QString(kNotRunningInstructions)
                                                  : m_silentWhy + kSilentInstructions;
        return kWaitingInstructionsLead + why + kWaitingInstructionsEnd;
    }

    /// @brief The answer to request @p m from a server with no tools, no resources, and
    ///        instructions saying why.
    QByteArray localAnswer(const QJsonObject &m)
    {
        if (isModernRequest(m))
            return modernLocalAnswer(m);
        const QJsonValue id = m.value(QStringLiteral("id"));
        const QString method = m.value(QStringLiteral("method")).toString();
        QJsonObject result;
        if (method == QLatin1StringView("initialize")) {
            m_clientMissedInstructions = true; // given in the first tool result (design 0096)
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
                { QStringLiteral("instructions"), waitingInstructions() },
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
            return notConnectedError(id, notRunningYet(), false);
        }
        return jsonLine({ { QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
                          { QStringLiteral("id"), id },
                          { QStringLiteral("result"), result } });
    }

    /// @brief The answer to 2026-07-28 request @p m while the application isn't there:
    ///        -31002, so a client that speaks both eras falls back to initialize, and one
    ///        that speaks only 2026-07-28 hears what to do (0073, decision 8). The bridge
    ///        answers for the application only before it first answers, so it can't have
    ///        seen the application's era yet.
    QByteArray modernLocalAnswer(const QJsonObject &m)
    {
        const QJsonValue id = m.value(QStringLiteral("id"));
        m_listens.remove(idKey(id));
        m_streams.remove(idKey(id));
        const QJsonValue version = m.value(QStringLiteral("params"))
                                           .toObject()
                                           .value(QStringLiteral("_meta"))
                                           .toObject()
                                           .value(kVersionKey);
        if (!version.isString())
            return errorLine(id, -32602, QStringLiteral("Missing _meta.%1").arg(kVersionKey));
        if (version.toString() != kModernVersion) {
            return errorLine(
                    id, -32022, QStringLiteral("Unsupported protocol version"),
                    QJsonObject{ { QStringLiteral("supported"), QJsonArray{ kModernVersion } },
                                 { QStringLiteral("requested"), version } });
        }
        return errorLine(id, kNotConnectedModernCode,
                         m_silentWhy.isEmpty()
                                 ? QStringLiteral("The application isn't connected; start it.")
                                 : m_silentWhy);
    }

    /// @brief Keeps the instructions in @p line, the application's answer to the replayed
    ///        initialize, to give a client that got only the waiting ones (design 0096).
    void noteInstructions(const QByteArray &line)
    {
        if (!m_clientMissedInstructions)
            return;
        const QString text = QJsonDocument::fromJson(line)
                                     .object()
                                     .value(QStringLiteral("result"))
                                     .toObject()
                                     .value(QStringLiteral("instructions"))
                                     .toString();
        m_lateInstructions = text == m_givenInstructions ? QString() : text;
    }

    /// @brief @p m, the application's answer to one of the client's tools/call, with the
    ///        instructions the client missed added once, as a last text block (design 0096).
    ///        Not to a result with structuredContent: a client may show the model only that
    ///        (Claude Code does), and the block would be lost.
    QJsonObject withLateInstructions(QJsonObject m)
    {
        if (!m_toolCalls.remove(idKey(m.value(QStringLiteral("id"))))
            || m_lateInstructions.isEmpty())
            return m;
        QJsonObject result = m.value(QStringLiteral("result")).toObject();
        if (result.isEmpty() || result.contains(QStringLiteral("structuredContent")))
            return m; // an error, or a result whose text may not be shown: a later call gets them
        QJsonArray content = result.value(QStringLiteral("content")).toArray();
        const bool hasText = std::any_of(content.cbegin(), content.cend(), [](const auto &b) {
            const QJsonObject block = b.toObject();
            return block.value(QStringLiteral("type")).toString() == QLatin1String("text")
                    && !block.value(QStringLiteral("text")).toString().trimmed().isEmpty();
        });
        const QLatin1StringView lead =
                hasText ? kLateInstructionsLead : kLateInstructionsLeadNoText;
        content.append(QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                    { QStringLiteral("text"), lead + m_lateInstructions } });
        result.insert(QStringLiteral("content"), content);
        m.insert(QStringLiteral("result"), result);
        m_givenInstructions = std::exchange(m_lateInstructions, { });
        return m;
    }

    /// @brief @p line, a response or a batch of them from the application, with the
    ///        instructions the client missed added to the first tools/call answer.
    QByteArray withLateInstructions(const QByteArray &line)
    {
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            return jsonLine(withLateInstructions(doc.object())).chopped(1);
        QJsonArray out;
        for (const auto &v : doc.array())
            out.append(withLateInstructions(v.toObject()));
        return QJsonDocument(out).toJson(QJsonDocument::Compact);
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

    /// @brief The error for a call that the application's end cut off: that it crashed and where,
    ///        if its record says so (design 0153). @p reconnects as with --reconnect.
    QString cutOffWhy(bool reconnects) const
    {
        const CrashReport::CutOff found = m_up->cutOff();
        if (!reconnects) {
            return found.text.isEmpty()
                    ? QStringLiteral("The application closed the connection before answering "
                                     "(it exited or crashed).")
                    : found.text;
        }
        // The same call again would crash it again.
        if (found.crashed)
            return found.text + QStringLiteral(" sonde-bridge reconnects when it is back.");
        return (found.text.isEmpty()
                        ? QStringLiteral("The application closed the connection before answering "
                                         "(it exited, crashed or is restarting).")
                        : found.text)
                + QStringLiteral(" sonde-bridge reconnects when it is back; send the request "
                                 "again then.");
    }

    /// @brief The server closed the connection: exit, or (with --reconnect) answer what was
    ///        left unanswered and start waiting for the application to come back.
    void onDisconnected()
    {
        if (!m_policy.reconnect || m_stdinClosed) {
            // What the application never answered, and what never reached it, the client hears
            // about; and the exit status says it, as when the bridge gives up waiting.
            QHash<QString, QJsonValue> unanswered = m_outstanding;
            unanswered.insert(messageIds(std::exchange(m_pending, { }), true));
            m_outstanding.clear();
            if (unanswered.isEmpty()) {
                (void)std::fprintf(stderr, "sonde-bridge: server closed the connection\n");
            } else {
                (void)std::fprintf(stderr,
                                   "sonde-bridge: server closed the connection with %lld "
                                   "request(s) unanswered\n",
                                   static_cast<long long>(unanswered.size()));
            }
            const QString why = unanswered.isEmpty() ? QString() : cutOffWhy(false);
            for (auto it = unanswered.cbegin(); it != unanswered.cend(); ++it)
                toClient(notConnectedError(it.value(), why, m_clientModern));
            exitOnceExtensionAnswered(
                    unanswered.isEmpty() ? 0 : 1); // its answers don't need the application
            return;
        }
        (void)std::fprintf(
                stderr,
                "sonde-bridge: server closed the connection; waiting for it to come back\n");
        m_discoverTimer.stop();
        m_silentWhy.clear();
        m_noteCalls.clear();
        m_buffer.clear();
        m_ownIds.clear();
        m_toolLists.clear();
        m_resentListens.clear();
        m_resentStreams.clear();
        beatStreams();
        m_appModern = false;
        if (std::exchange(m_probing, false) && !m_pending.isEmpty()) {
            // Never sent: held for the next connection, like what comes while it's away.
            const QHash<QString, QJsonValue> ids = messageIds(m_pending, true);
            for (auto it = ids.cbegin(); it != ids.cend(); ++it)
                m_outstanding.remove(it.key());
            m_held.append({ std::exchange(m_pending, { }), ids,
                            QDeadlineTimer(qint64{ m_policy.holdSeconds } * 1000), false });
        }
        if (m_extension)
            m_extension->disconnected();
        const QString why = m_outstanding.isEmpty() ? QString() : cutOffWhy(true);
        for (auto it = m_outstanding.cbegin(); it != m_outstanding.cend(); ++it)
            toClient(notConnectedError(it.value(), why, m_clientModern));
        m_outstanding.clear();
        m_holdCheck.start();
        m_announcedWait = false;
        m_retry.start();
    }

    /// @brief The connection opened but server/discover hasn't been answered in time: the
    ///        process holding the socket doesn't answer (design 0105). What waits for it,
    ///        held across a restart or sent since, is answered with who it is; the
    ///        connection stays, in case it answers later.
    void onDiscoverSilent()
    {
        if (!m_probing || !m_up->isOpen())
            return;
        m_silentWhy = m_up->silentWhy(kDiscoverTimeoutMs / 1000);
        (void)std::fprintf(stderr, "sonde-bridge: %s\n", qPrintable(m_silentWhy));
        if (answersForSilentApplication()) {
            // As for an application that isn't running yet (design 0129): the client gets a
            // server with no tools, and the tools once the application answers.
            (void)std::fprintf(stderr,
                               "sonde-bridge: answering the client until the application "
                               "answers\n");
            m_answeredEarly = true;
            m_reconnected = true; // its answer replays the handshake, as after a restart
            answerLocally(std::exchange(m_pending, { }));
            errorHeld();
            return;
        }
        QByteArray notifications;
        for (const QByteArray &line : std::exchange(m_pending, { }).split('\n')) {
            const QHash<QString, QJsonValue> ids = messageIds(line, true);
            if (ids.isEmpty()) {
                if (!line.isEmpty())
                    notifications += line + '\n'; // for the application, if it answers
                continue;
            }
            for (auto it = ids.cbegin(); it != ids.cend(); ++it) {
                m_outstanding.remove(it.key());
                toClient(notConnectedError(it.value(), m_silentWhy, m_clientModern));
            }
        }
        m_pending = std::move(notifications);
        errorHeld();
    }

    /// @brief Answers every held request with why the application is silent (design 0105).
    void errorHeld()
    {
        for (const Held &h : std::exchange(m_held, { })) {
            for (auto it = h.ids.cbegin(); it != h.ids.cend(); ++it) {
                m_outstanding.remove(it.key());
                toClient(notConnectedError(it.value(), m_silentWhy, m_clientModern));
            }
        }
    }

    /// @brief Whether a silent application is answered for as one that isn't running yet
    ///        (design 0129): only by a bridge that waits, that would answer the client itself
    ///        by then (not the one inside `sonde bridge --docker`, whose relay wants the
    ///        error), and only while the application has never answered this client.
    bool answersForSilentApplication() const
    {
        return m_policy.retry && !m_appAnswered
                && qint64{ m_policy.answerAfterSeconds } * 1000 <= kDiscoverTimeoutMs;
    }

    /// @brief @p line, with @p ids, while server/discover is unanswered: it waits until the
    ///        application's era is known (design 0073); once the holder has been silent too
    ///        long, its requests are answered at once with why (design 0105).
    void waitForDiscover(const QByteArray &line, const QHash<QString, QJsonValue> &ids)
    {
        if (m_answeredEarly) {
            answerLocally(line); // the application is silent (design 0129)
            return;
        }
        if (m_silentWhy.isEmpty() || ids.isEmpty()) {
            m_pending += line;
            return;
        }
        for (auto it = ids.cbegin(); it != ids.cend(); ++it) {
            m_outstanding.remove(it.key());
            toClient(notConnectedError(it.value(), m_silentWhy, m_clientModern));
        }
    }

    /// @brief The error for a request held longer than the hold time: why, if the bridge
    ///        knows (design 0105).
    QString heldTooLong() const
    {
        if (!m_silentWhy.isEmpty())
            return m_silentWhy;
        if (!m_waitWhy.isEmpty())
            return m_waitWhy + QStringLiteral(" Waited %1 s.").arg(m_policy.holdSeconds);
        const QString ended = m_up->endedNote();
        const QString why = ended.isEmpty()
                ? QStringLiteral("The application is not running (it may be restarting or "
                                 "have crashed); waited %1 s for it. "
                                 "Try again once it is back.")
                          .arg(m_policy.holdSeconds)
                : ended
                        + QStringLiteral(" The bridge waited %1 s for it to start again; try "
                                         "again once it is back.")
                                  .arg(m_policy.holdSeconds);
        const QString refusal = m_up->refusalNote();
        return refusal.isEmpty() ? why : why + u' ' + refusal;
    }

    /// @brief The error for a call before the application has first connected.
    QString notRunningYet() const
    {
        if (!m_silentWhy.isEmpty())
            return m_silentWhy;
        if (!m_waitWhy.isEmpty())
            return m_waitWhy;
        const QString ended = m_up->endedNote();
        const QString why = ended.isEmpty()
                ? QStringLiteral("The application isn't running yet; start it, and its "
                                 "tools appear in this server's list.")
                : ended
                        + QStringLiteral(" Start it again, and its tools appear in this "
                                         "server's list.");
        const QString refusal = m_up->refusalNote();
        return refusal.isEmpty() ? why : why + u' ' + refusal;
    }

    /// @brief Before @p line goes to the application: if it holds a calls tools and the copy
    ///        connected holds a name a newer copy couldn't listen on, the note goes with the
    ///        first answer that can carry it (design 0105). One stat of a file per line.
    void noteStaleCopy(const QByteArray &line)
    {
        bool calls = false;
        for (const QJsonObject &m : messagesIn(line)) {
            if (isToolCall(m)) {
                calls = true;
                m_noteCalls.insert(idKey(m.value(QStringLiteral("id"))));
            }
        }
        if (calls && m_staleNote.isEmpty())
            m_staleNote = m_up->staleNote();
        if (m_staleNote.isEmpty())
            m_noteCalls.clear();
    }

    /// @brief @p m, the application's answer to a tools/call, with the stale-copy note at the
    ///        front of what the model reads first: `$message` for a structured result, whose
    ///        one text block is that structure as JSON, else a text block of its own.
    QJsonObject withStaleNote(QJsonObject m)
    {
        if (!m_noteCalls.remove(idKey(m.value(QStringLiteral("id")))) || m_staleNote.isEmpty())
            return m;
        QJsonObject result = m.value(QStringLiteral("result")).toObject();
        if (result.isEmpty())
            return m; // a JSON-RPC error: the next call carries it
        const QString note = std::exchange(m_staleNote, { });
        m_noteCalls.clear();
        QJsonArray content = result.value(QStringLiteral("content")).toArray();
        if (result.contains(QStringLiteral("structuredContent"))) {
            QJsonObject structured = result.value(QStringLiteral("structuredContent")).toObject();
            const QString message = structured.value(QStringLiteral("$message")).toString();
            structured.insert(QStringLiteral("$message"),
                              message.isEmpty() ? note : note + QStringLiteral("\n\n") + message);
            result.insert(QStringLiteral("structuredContent"), structured);
            for (qsizetype i = 0; i < content.size(); ++i) {
                QJsonObject block = content.at(i).toObject();
                if (block.value(QStringLiteral("type")).toString() == QLatin1String("text")) {
                    block.insert(QStringLiteral("text"), messageFirst(structured));
                    content.replace(i, block);
                }
            }
        } else {
            content.prepend(QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                         { QStringLiteral("text"), note } });
        }
        result.insert(QStringLiteral("content"), content);
        m.insert(QStringLiteral("result"), result);
        return m;
    }

    /// @brief @p line, a response or a batch, with the stale-copy note added (see above).
    QByteArray withStaleNote(const QByteArray &line)
    {
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            return jsonLine(withStaleNote(doc.object())).chopped(1);
        QJsonArray out;
        for (const auto &v : doc.array())
            out.append(withStaleNote(v.toObject()));
        return QJsonDocument(out).toJson(QJsonDocument::Compact);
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
                m_toolCalls.remove(it.key());
                toClient(notConnectedError(it.value(),
                                           h.beforeFirst ? notRunningYet() : heldTooLong(),
                                           m_clientModern));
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
        const QString waitWhy = failure.forAgent ? failure.message : QString();
        const bool newWhy = !waitWhy.isEmpty() && waitWhy != std::exchange(m_waitWhy, waitWhy);
        if (retry && failure.transient && !timedOut) {
            if (!m_announcedWait || newWhy) {
                (void)std::fprintf(stderr, "sonde-bridge: waiting for %s (%s)\n",
                                   qPrintable(m_up->name()), qPrintable(failure.message));
                m_announcedWait = true;
            }
            m_retry.start();
            return;
        }
        QString why = failure.accessDenied
                ? QStringLiteral("permission denied for %1: the bridge must run as the same "
                                 "user as the application (or as root)")
                          .arg(m_up->name())
                : QStringLiteral("cannot connect to %1: %2").arg(m_up->name(), failure.message);
        // What became of the copy that listened there (design 0139).
        if (const QString ended = m_up->endedNote(); !ended.isEmpty())
            why += QStringLiteral(". ") + ended;
        (void)std::fprintf(stderr, "sonde-bridge: %s\n", qPrintable(why));
        // The client hears why, not only that the server went away. A waiting bridge can fail
        // before the client has asked anything (a slow client, or an old sonde-bridge in a
        // container, which fails at once): it waits for the first request to answer it.
        if (m_policy.retry && !m_clientSpoke && !m_stdinClosed) {
            m_failedWhy = std::move(why);
            QTimer::singleShot(kFirstRequestWaitMs, this, [] { QCoreApplication::exit(1); });
            return;
        }
        for (auto it = m_outstanding.cbegin(); it != m_outstanding.cend(); ++it)
            toClient(notConnectedError(it.value(), why, m_clientModern));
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
            if (ids.size() == 1 && ids.begin().key() == m_probeKey && m_ownIds.remove(m_probeKey)) {
                toClient(std::exchange(out, { })); // what came before goes first
                onProbed(QJsonDocument::fromJson(line).object());
                continue;
            }
            if (isListenNoise(line) || isStreamNoise(line))
                continue;
            if (ids.size() == 1 && m_ownIds.remove(ids.begin().key())) {
                if (ids.begin().key() == m_handshake.initializeKey()) {
                    checkVersion(line);
                    noteInstructions(line);
                }
                continue; // the answer to a replayed request: the client never asked
            }
            for (auto it = ids.cbegin(); it != ids.cend(); ++it)
                m_outstanding.remove(it.key());
            const bool listed = std::any_of(ids.keyBegin(), ids.keyEnd(), [this](const QString &k) {
                return m_toolLists.contains(k);
            });
            const QByteArray relayed = listed ? withAddedTools(line) : line;
            const bool called = std::any_of(ids.keyBegin(), ids.keyEnd(), [this](const QString &k) {
                return m_toolCalls.contains(k);
            });
            const QByteArray instructed = called ? withLateInstructions(relayed) : relayed;
            const bool noted = std::any_of(ids.keyBegin(), ids.keyEnd(), [this](const QString &k) {
                return m_noteCalls.contains(k);
            });
            out += (noted ? withStaleNote(instructed) : instructed) + '\n';
        }
        toClient(out);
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
        if (m_stdinClosed && delivered && m_outstanding.isEmpty() && m_extensionCalls.isEmpty())
            QCoreApplication::exit(0);
    }

    /// @brief A line from stdin held while the application is away (--reconnect).
    struct Held
    {
        QByteArray line; ///< The line, newline included.
        QHash<QString, QJsonValue> ids; ///< Its requests' ids.
        QDeadlineTimer deadline; ///< When to give up on it.
        bool beforeFirst = false; ///< Sent before the application first connected (0121).
    };

    std::unique_ptr<Upstream> m_up; ///< What the bridge talks to.
    RetryPolicy m_policy; ///< Whether and how long to retry.
    QByteArray m_pending; ///< Stdin data received before the first connection.
    QList<Held> m_held; ///< Stdin lines received while reconnecting.
    QByteArray m_buffer; ///< Socket data not yet ending in a newline.
    QHash<QString, QJsonValue> m_outstanding; ///< Forwarded requests not yet answered, by idKey().
    QSet<QString> m_ownIds; ///< Ids of replayed requests whose answers are swallowed.
    Handshake m_handshake; ///< The client's session setup, for replaying.
    Extension *m_extension = nullptr; ///< What the relay adds (design 0071), or null.
    QSet<QString> m_toolLists; ///< With an extension: the client's tools/list requests not
    ///< yet answered, by idKey(), whose answers get its tools.
    QSet<QString> m_extensionCalls; ///< Calls the extension took and hasn't answered, by idKey().
    QHash<QString, std::shared_ptr<Join>> m_joins; ///< Requests of a batch sent on to the
    ///< application whose answers wait for the extension's, by idKey().
    bool m_exitAfterExtension = false; ///< Whether to exit once the extension has answered.
    int m_exitStatus = 0; ///< The status to exit with then.
    bool m_everConnected = false; ///< Whether the first connection succeeded.
    bool m_stdinClosed = false; ///< Whether stdin reached end of file.
    bool m_clientSpoke = false; ///< Whether a line came from the client.
    QString m_failedWhy; ///< Why the bridge failed, while it waits for the client's first
    ///< request to answer it with that.
    bool m_announcedWait = false; ///< Whether "waiting for ..." was printed.
    bool m_appAnswered = false; ///< Whether the application has answered this client (0129).
    bool m_answeredEarly = false; ///< Whether the bridge answers the client itself, until the
    ///< application connects (design 0038), or answers once it is silent (0129).
    QString m_answeredVersion; ///< The protocol version the bridge gave the client, until the
    ///< application's answer to the replayed initialize is checked.
    bool m_reconnected = false; ///< Whether this connection replays the client's setup.
    bool m_clientMissedInstructions = false; ///< Whether the bridge answered the client's
    ///< initialize itself, so the client has only the waiting instructions (design 0096).
    QString m_lateInstructions; ///< The application's instructions, to add to the next
    ///< tools/call answer; empty when there is nothing to give.
    QString m_givenInstructions; ///< The instructions last given that way.
    QSet<QString> m_toolCalls; ///< While the client lacks the application's instructions:
    ///< its tools/call requests not yet answered, by idKey().
    bool m_probing = false; ///< Whether the bridge's server/discover is unanswered: the
    ///< client's lines wait for it.
    QString m_probeKey; ///< idKey() of the bridge's last server/discover.
    int m_probeCount = 0; ///< Counter for its ids.
    bool m_appModern = false; ///< Whether the application speaks 2026-07-28 (this connection).
    QJsonObject m_appServerInfo; ///< The application's name and version, for the answers
    ///< the bridge makes in its name.
    bool m_clientModern = false; ///< Whether the client's last request was 2026-07-28.
    QHash<QString, QJsonObject> m_listens; ///< The client's open subscriptions/listen
    ///< requests, by idKey().
    QSet<QString> m_resentListens; ///< Listens re-sent on this connection whose
    ///< acknowledgement hasn't come yet, by idKey().

    /// @brief One of the client's open events/stream requests (design 0075).
    struct Stream
    {
        QJsonObject request; ///< The request as the client sent it.
        QString cursor; ///< The last cursor relayed to the client; empty if none yet.
        int heartbeatMs = 30000; ///< The interval the application granted.
        std::shared_ptr<QTimer> beat; ///< The bridge's own heartbeat while it is away.
    };
    QHash<QString, Stream> m_streams; ///< The client's open streams, by idKey().
    QSet<QString> m_resentStreams; ///< Streams re-sent on this connection whose `active`
    ///< hasn't come yet, by idKey().
    QTimer m_answerTimer; ///< Fires when the client has waited long enough for initialize.
    QTimer m_retry; ///< Delays connection retries.
    QTimer m_holdCheck; ///< Expires held lines while reconnecting.
    QElapsedTimer m_waited; ///< Time spent trying to connect.
    QTimer m_discoverTimer; ///< Fires when the connection hasn't answered server/discover.
    QString m_silentWhy; ///< Why a connection that opened doesn't answer, once it has been
    ///< silent too long (design 0105); empty otherwise.
    QString m_waitWhy; ///< Why the last attempt to reach the application failed, as a whole
    ///< sentence for the client, if the upstream gave one (design 0105).
    QString m_staleNote; ///< A note for the client that the copy it reaches holds a name a
    ///< newer copy couldn't listen on, until a result can carry it (design 0105).
    QSet<QString> m_noteCalls; ///< The tools/call requests the note may go with, by idKey().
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
          QStringLiteral("While waiting: how long to hold requests until the application is "
                         "there (default %1; before it first comes, until --wait-timeout gives "
                         "up, if that is given).")
                  .arg(kDefaultHoldSeconds) },
        { QStringLiteral("profile"), QStringLiteral("profile"),
          QStringLiteral("monitor or observe: list only that profile's tools, and refuse the "
                         "others without asking the application. The application's own "
                         "profile is the limit; this narrows it for the agent's sake.") },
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

namespace {

/// @brief The profiles, lowest first (design 0081).
const QStringList &profileNames()
{
    static const QStringList names{ QStringLiteral("monitor"), QStringLiteral("observe"),
                                    QStringLiteral("full") };
    return names;
}

/// @brief Lists only the tools of a profile, and refuses the others itself (design 0081);
///        what another extension (sonde-viewer's) adds is listed whatever the profile.
class ProfileFilter : public Extension
{
public:
    /// @brief Narrows to the profile at @p rank in profileNames(), around @p inner (or null).
    ProfileFilter(qsizetype rank, Extension *inner) : m_rank(rank), m_inner(inner) { }

    QJsonArray toolsToKeep(const QJsonArray &tools) override
    {
        QJsonArray kept;
        for (const auto &t : tools) {
            QJsonObject tool = t.toObject();
            const QString name = tool.value(QStringLiteral("name")).toString();
            QJsonObject meta = tool.value(QStringLiteral("_meta")).toObject();
            // The application says, when asked; an older one doesn't, and the rule it would
            // apply is the guess: read-only tools observe, the rest act.
            qsizetype rank =
                    profileNames().indexOf(meta.take(QStringLiteral("sonde/profile")).toString());
            if (rank < 0) {
                rank = tool.value(QStringLiteral("annotations"))
                                .toObject()
                                .value(QStringLiteral("readOnlyHint"))
                                .toBool()
                        ? 1
                        : 2;
            }
            m_ranks.insert(name, rank);
            m_listed = true;
            if (rank > m_rank)
                continue;
            if (meta.isEmpty()) {
                tool.remove(QStringLiteral("_meta"));
            } else {
                tool.insert(QStringLiteral("_meta"), meta);
            }
            kept.append(tool);
        }
        return m_inner ? m_inner->toolsToKeep(kept) : kept;
    }
    QJsonArray toolsToAdd(const QJsonArray &tools) override
    {
        return m_inner ? m_inner->toolsToAdd(tools) : QJsonArray();
    }
    bool wantsToolProfiles() const override { return true; }
    bool call(const QJsonObject &params,
              std::function<void(const QJsonObject &result)> answer) override
    {
        const QString name = params.value(QStringLiteral("name")).toString();
        const QString purpose =
                m_rank == 0 ? QStringLiteral("monitoring") : QStringLiteral("observing");
        const auto refuse = [&answer](const QString &text) {
            answer({ { QStringLiteral("content"),
                       QJsonArray{ QJsonObject{ { QStringLiteral("type"), QStringLiteral("text") },
                                                { QStringLiteral("text"), text } } } },
                     { QStringLiteral("isError"), true } });
            return true;
        };
        const auto rank = m_ranks.constFind(name);
        if (rank == m_ranks.cend()) {
            if (m_inner && m_inner->call(params, answer))
                return true; // the inner extension's own tool, there whatever the profile
            // Not listed by the application: unknown to it, which refuses as it always
            // does; or not listed yet, and the profile of a tool isn't known until it is.
            if (m_listed)
                return false;
            return refuse(QStringLiteral("%1 can't be called yet: this endpoint is for %2, and "
                                         "knows which tools that allows once they are listed. "
                                         "Ask for tools/list first.")
                                  .arg(name, purpose));
        }
        if (*rank > m_rank) {
            return refuse(QStringLiteral("%1 isn't available: this endpoint is for %2.")
                                  .arg(name, purpose));
        }
        return m_inner && m_inner->call(params, std::move(answer));
    }
    void connected() override
    {
        if (m_inner)
            m_inner->connected();
    }
    void disconnected() override
    {
        if (m_inner)
            m_inner->disconnected();
    }

private:
    qsizetype m_rank; ///< The profile's place in profileNames().
    Extension *m_inner; ///< The extension it narrows, or null.
    QHash<QString, qsizetype> m_ranks; ///< Each listed tool's profile, by name.
    bool m_listed = false; ///< Whether the application has listed its tools yet.
};

} // namespace

bool isProfileName(const QString &name)
{
    return profileNames().contains(name);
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

std::unique_ptr<Upstream> Extension::newUpstream() const
{
    return m_factory ? m_factory() : nullptr;
}

namespace {

/// @brief @p extension, narrowed to @p policy's profile if it has one; @p filter keeps the
///        narrowing alive.
Extension *narrowed(const RetryPolicy &policy, Extension *extension,
                    std::unique_ptr<ProfileFilter> &filter)
{
    const qsizetype rank = profileNames().indexOf(policy.profile);
    if (rank < 0 || rank == profileNames().size() - 1)
        return extension; // none, or full: nothing to narrow
    filter = std::make_unique<ProfileFilter>(rank, extension);
    return filter.get();
}

} // namespace

int run(const QString &name, const RetryPolicy &policy, Extension *extension)
{
    if (extension)
        extension->setUpstreamFactory([name] { return std::make_unique<LocalUpstream>(name); });
    std::unique_ptr<ProfileFilter> filter;
    Bridge bridge(std::make_unique<LocalUpstream>(name), policy,
                  narrowed(policy, extension, filter));
    return runBridge(bridge);
}

int run(FindCommand find, const RetryPolicy &policy, Extension *extension)
{
    if (extension)
        extension->setUpstreamFactory([find] { return std::make_unique<ProcessUpstream>(find); });
    std::unique_ptr<ProfileFilter> filter;
    Bridge bridge(std::make_unique<ProcessUpstream>(std::move(find)), policy,
                  narrowed(policy, extension, filter));
    return runBridge(bridge);
}

} // namespace Sonde::Bridge
